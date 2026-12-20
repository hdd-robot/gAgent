/*
 * main.cpp - Point d'entrée du daemon gAgent Platform
 *
 * Le binaire détecte son rôle via son nom (ou via un symlink) :
 *
 *   agentplatform  ->  AMS + DF  (registre des agents et services)
 *   agentmanager   ->  gestionnaire de plateforme
 *   agentmonitor   ->  affichage des logs UDP des agents
 *   agentfipa      ->  rôle interne : agents d'accueil df et ams, lancé par
 *                      agentplatform --fipa
 *
 * Modes agentplatform :
 *   ./agentplatform                           - local pur (sockets Unix)
 *   ./agentplatform --master --ip 192.168.1.10 - master du cluster
 *   ./agentplatform --slave 192.168.1.10:40011 [--ip override]
 */

#include "common/Args.hpp"
#include "ams/AMS.hpp"
#include "df/DF.hpp"
#include "common/process.hpp"
#include "common/socket_utils.hpp"
#include <map>
#include <optional>
#include <set>
#include <vector>
#include "monitor/Monitor.hpp"
#include "manager/Manager.hpp"
#include "SlaveRegistry.hpp"

#include <gagent/fipa/Agents.hpp>
#include <gagent/fipa/Directory.hpp>
#include <gagent/platform/AMSClient.hpp>
#include <gagent/platform/PlatformConfig.hpp>

#include <libconfig.h++>
#include <iostream>
#include <fstream>
#include <sstream>
#include <thread>
#include <csignal>
#include <cstring>
#include <atomic>

#include <sys/socket.h>
#include <sys/un.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/wait.h>

// -- Détection automatique d'IP ------------------------------------------------

#include <ifaddrs.h>
#include <net/if.h>

// Vrai si un serveur répond sur le socket Unix <path>.
static bool unix_socket_live(const std::string& path)
{
    struct sockaddr_un addr{};
    if (path.size() >= sizeof(addr.sun_path)) return false;
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, path.c_str(), path.size() + 1);
    int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;
    bool live = ::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0;
    ::close(fd);
    return live;
}

static std::string detect_local_ip()
{
    struct ifaddrs* ifa = nullptr;
    ::getifaddrs(&ifa);
    std::string result;
    for (auto* p = ifa; p; p = p->ifa_next) {
        if (!p->ifa_addr) continue;
        if (p->ifa_addr->sa_family != AF_INET) continue;
        if (p->ifa_flags & IFF_LOOPBACK) continue;
        char buf[INET_ADDRSTRLEN];
        auto* sin = reinterpret_cast<struct sockaddr_in*>(p->ifa_addr);
        ::inet_ntop(AF_INET, &sin->sin_addr, buf, sizeof(buf));
        result = buf;
        break;
    }
    if (ifa) ::freeifaddrs(ifa);
    return result.empty() ? "127.0.0.1" : result;
}

// -- Écriture du fichier de configuration -------------------------------------

// Taille maximale de la file des messages non réclamés des agents (clé
// unclaimed_limit de config.cfg), recopiée dans la configuration générée.
static int g_unclaimed_limit = 1000;

static void write_config(const std::string& master_ip, int master_port,
                          const std::string& slave_ip,  int control_port,
                          int base_port)
{
    const std::string cfg = gagent::platform::PlatformConfig::config_path();
    std::ofstream f(cfg);
    if (!f) { std::cerr << "[platform] impossible d'écrire " << cfg << "\n"; return; }
    if (!master_ip.empty()) f << "master_ip="    << master_ip    << "\n";
    f << "master_port=" << master_port << "\n";
    if (!slave_ip.empty())  f << "slave_ip="     << slave_ip     << "\n";
    f << "control_port=" << control_port << "\n";
    f << "base_port="    << base_port    << "\n";
    f << "unclaimed_limit=" << g_unclaimed_limit << "\n";
    std::cout << "[platform] configuration écrite dans " << cfg << "\n";
}

// -- Adresse d'écoute ---------------------------------------------------------

// L'adresse sur laquelle écouter : celle de --ip si elle est à cette machine.
// Sinon (adresse publique derrière un NAT, hôte d'un conteneur), ou sans
// --ip : chaîne vide, toutes les interfaces.
static std::string listen_address(const std::string& ip)
{
    if (ip.empty() || gagent::platform::is_local_ipv4(ip)) return ip;
    std::cerr << "[Platform] ATTENTION : --ip " << ip << " n'est pas une adresse de cette"
              << " machine ; les serveurs écoutent sur toutes les interfaces\n";
    return "";
}

// -- Connexion TCP simple vers l'AMS master ------------------------------------

// Adresse donnée par --ip : les connexions de la plateforme vers le master en
// partent, pour que le master voie cette machine sous l'adresse où elle écoute.
static std::string g_source_ip;

static void bind_source(int fd)
{
    if (g_source_ip.empty()) return;
    struct sockaddr_in src{};
    src.sin_family = AF_INET;
    if (gagent::platform::set_ipv4(src, g_source_ip))
        ::bind(fd, reinterpret_cast<struct sockaddr*>(&src), sizeof(src));
}

static std::string readline_fd(int fd)
{
    std::string line;
    char c;
    while (::read(fd, &c, 1) == 1) {
        if (c == '\n') break;
        line += c;
    }
    return line;
}

static std::string tcp_request(const std::string& ip, int port,
                                const std::string& cmd)
{
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return "";

    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port   = htons(static_cast<uint16_t>(port));
    ::inet_pton(AF_INET, ip.c_str(), &addr.sin_addr);

    struct timeval tv { 3, 0 };
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    bind_source(fd);

    if (::connect(fd, reinterpret_cast<struct sockaddr*>(&addr),
                  sizeof(addr)) < 0) {
        ::close(fd);
        return "";
    }
    // Commande pas partie : réponse vide, comme un esclave qui ne répond pas.
    if (!gagent::platform::write_str(fd, cmd + "\n")) { ::close(fd); return ""; }

    std::string resp = readline_fd(fd);
    ::close(fd);
    return resp;
}

// -- Agents de cette machine dans l'AMS du master --------------------------------

struct ClusterAgent {
    std::string        name;
    int                pid = 0;
    unsigned long long start = 0;   // date de démarrage notée à l'inscription ; 0 : inconnue
};

// Les agents que l'AMS du master a inscrits depuis <my_ip> ; rien (nullopt)
// si le master ne répond pas.
static std::optional<std::vector<ClusterAgent>> list_cluster_agents(
    const std::string& master_ip, int master_port, const std::string& my_ip)
{
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return std::nullopt;
    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port   = htons(static_cast<uint16_t>(master_port));
    ::inet_pton(AF_INET, master_ip.c_str(), &addr.sin_addr);
    struct timeval tv { 3, 0 };
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    bind_source(fd);
    std::string reply;
    if (::connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) == 0 &&
        ::write(fd, "LIST\n", 5) == 5) {
        char buf[4096];
        for (ssize_t n; (n = ::read(fd, buf, sizeof(buf))) > 0; )
            reply.append(buf, static_cast<std::size_t>(n));
    }
    ::close(fd);
    if (reply.compare(0, 2, "OK") != 0) return std::nullopt;

    std::vector<ClusterAgent> agents;
    std::istringstream lines(reply);
    std::string line;
    std::getline(lines, line);
    while (std::getline(lines, line)) {
        std::istringstream ls(line);
        std::string address, state, ip;
        ClusterAgent a;
        ls >> a.name >> a.pid >> address >> state >> ip;
        if (ip != my_ip || a.pid <= 0) continue;
        if (!(ls >> a.start)) a.start = 0;   // AMS d'une version précédente
        agents.push_back(a);
    }
    return agents;
}

// -- Serveur de contrôle esclave -----------------------------------------------

// Où le serveur de contrôle vérifie les pid qu'on lui donne : l'AMS du master,
// pour les agents inscrits depuis cette machine.
struct ControlContext {
    std::string master_ip;
    int         master_port = 0;
    std::string my_ip;
};

// KILL | SUSPEND | WAKE <pid>. Le signal ne part que vers un agent que l'AMS
// du master a inscrit depuis cette machine, et si /proc confirme que le pid
// est encore celui de ce processus (fipa::sendAgentSignal). Sinon : ERROR
// <raison>, et un agent dont le pid n'est pas confirmé est retiré de l'AMS et
// du DF du master.
static void handle_control(int client_fd, const ControlContext& ctx)
{
    using gagent::fipa::SignalTarget;
    std::string line = gagent::platform::read_command(client_fd);
    std::istringstream ss(line);
    std::string cmd;
    int pid = 0;
    ss >> cmd >> pid;

    int sig = 0;
    if      (cmd == "KILL")    sig = SIG_AGENT_DELETE;
    else if (cmd == "SUSPEND") sig = SIG_AGENT_SUSPEND;
    else if (cmd == "WAKE")    sig = SIG_AGENT_WAKE;

    std::string reply = "ERROR\n";
    if (sig && pid > 0) {
        const auto agents = list_cluster_agents(ctx.master_ip, ctx.master_port, ctx.my_ip);
        const ClusterAgent* found = nullptr;
        if (agents)
            for (const auto& a : *agents)
                if (a.pid == pid) { found = &a; break; }
        if (!agents) {
            reply = "ERROR ams-unreachable\n";
        } else if (!found) {
            reply = "ERROR not-registered\n";
        } else {
            gagent::platform::AgentInfo agent;
            agent.name  = found->name;
            agent.pid   = found->pid;
            agent.start = found->start;
            const gagent::fipa::SignalOutcome out = gagent::fipa::sendAgentSignal(agent, sig);
            if (out.sent) {
                reply = "OK\n";
            } else if (out.withheld()) {
                // Même retrait que PlatformAmsDirectory::setState, chez le master.
                const std::string why = gagent::fipa::toString(out.target);
                tcp_request(ctx.master_ip, ctx.master_port,
                            "DEREGISTER " + agent.name + " failed " + why);
                tcp_request(ctx.master_ip, ctx.master_port + 1, "DEREGISTER " + agent.name);
                reply = "ERROR " + why + "\n";
            } else if (out.target == SignalTarget::NotListening) {
                reply = "ERROR not-listening\n";
            } else {
                reply = "ERROR signal-failed\n";
            }
        }
    }
    ::send(client_fd, reply.c_str(), reply.size(), MSG_NOSIGNAL);
    ::close(client_fd);
}

// ip vide : toutes les interfaces ; sinon cette adresse seulement.
static void run_control_server(int port, std::atomic<bool>& running, const ControlContext& ctx,
                               const std::string& ip = "")
{
    int server_fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd < 0) {
        std::cerr << "[control] impossible de créer le socket\n";
        return;
    }
    int opt = 1;
    ::setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr{};
    addr.sin_family      = AF_INET;
    addr.sin_port        = htons(static_cast<uint16_t>(port));
    if (!gagent::platform::set_ipv4(addr, ip)) {
        std::cerr << "[control] adresse d'écoute invalide : " << ip << "\n";
        ::close(server_fd);
        return;
    }

    if (!gagent::platform::bind_or_any(server_fd, addr, ip, "[control]")) {
        std::cerr << "[control] bind échoué sur " << (ip.empty() ? "*" : ip) << ":" << port << "\n";
        ::close(server_fd);
        return;
    }
    ::listen(server_fd, 16);
    std::cout << "[control] serveur prêt sur " << (ip.empty() ? "*" : ip) << ":" << port << "\n";

    while (running) {
        int client_fd = ::accept(server_fd, nullptr, nullptr);
        if (client_fd < 0) continue;
        std::thread([client_fd, ctx]() { handle_control(client_fd, ctx); }).detach();
    }
    ::close(server_fd);
}

// -- Morts d'agents dans un cluster --------------------------------------------

// Seule la plateforme d'une machine voit ses processus : elle annonce au master
// (AMS et DF) la mort des agents enregistrés depuis <my_ip>.
static void watch_cluster_agents(const std::string& master_ip, int master_port,
                                 const std::string& my_ip)
{
    std::map<int, unsigned long long> seen;   // pid -> date de démarrage
    for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));

        const auto agents = list_cluster_agents(master_ip, master_port, my_ip);
        if (!agents) continue;

        std::map<int, unsigned long long> current;
        std::set<int> dead;
        for (const auto& a : *agents) {
            const int pid = a.pid;
            auto it = seen.find(pid);
            const unsigned long long start = it != seen.end()
                ? it->second : gagent::platform::read_process(pid).start;
            if (gagent::platform::process_dead(pid, start)) dead.insert(pid);
            else                                            current[pid] = start;
        }
        seen.swap(current);
        for (int pid : dead) {
            const std::string cmd = "DEAD " + my_ip + " " + std::to_string(pid);
            tcp_request(master_ip, master_port + 1, cmd);   // DF d'abord
            tcp_request(master_ip, master_port, cmd);
        }
    }
}

// -- Agents d'accueil FIPA (--fipa) -----------------------------------------------
//
// agentplatform se relance lui-même sous le nom "agentfipa" : ce processus
// lance les agents df et ams comme n'importe quel lanceur d'agents
// (Agent::init, un processus par agent). Ils s'inscrivent à l'AMS comme les
// autres agents, donc les messages adressés à "df" et "ams" leur arrivent
// par le routage ordinaire. Un programme séparé plutôt qu'un thread : rien
// des agents ne tourne dans le processus de l'AMS et du DF.

// Lance le processus agentfipa ; -1 en cas d'échec. Entre fork et exec, rien
// que des appels permis dans un processus multi-thread.
static pid_t start_fipa_agents()
{
    static char name[] = "agentfipa";
    char* const argv[] = {name, nullptr};
    const pid_t parent = ::getpid();
    const pid_t p = ::fork();
    if (p != 0) return p;
    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, nullptr);
    // Arrêté avec la plateforme, même si elle est tuée.
    ::prctl(PR_SET_PDEATHSIG, SIGTERM);
    if (::getppid() != parent) ::_exit(0);
    ::execv("/proc/self/exe", argv);
    ::_exit(127);
}

static void stop_fipa_agents(pid_t p)
{
    if (p <= 0) return;
    ::kill(p, SIGTERM);
    for (int i = 0; i < 100; ++i) {   // 5 s au plus
        if (::waitpid(p, nullptr, WNOHANG) != 0) return;
        ::usleep(50 * 1000);
    }
    ::kill(p, SIGKILL);
    ::waitpid(p, nullptr, 0);
}

// SIGINT ou SIGTERM reçu pendant le lancement des agents d'accueil.
static volatile sig_atomic_t g_fipa_stop = 0;

// Le rôle agentfipa.
static int run_fipa_agents()
{
    // L'AMS doit répondre : sans lui, les agents démarreraient en mode dégradé.
    gagent::platform::AMSClient ams;
    bool ready = false;
    for (int i = 0; i < 100 && !ready; ++i) {
        ready = ams.registerAgent("fipa-probe", -1, "-");
        if (ready) ams.deregisterAgent("fipa-probe");
        else       ::usleep(50 * 1000);
    }
    if (!ready) {
        std::cerr << "[fipa] AMS injoignable : agents df et ams non lancés\n";
        return 1;
    }

    // SIGTERM et SIGINT sont attendus ici ; bloqués après les fork, pour que
    // les agents gardent leur propre arrêt. Pendant les fork, un signal est
    // noté au lieu de tuer ce processus : les agents déjà lancés resteraient
    // sans personne pour les arrêter.
    struct sigaction noted{};
    noted.sa_handler = [](int) { g_fipa_stop = 1; };
    sigemptyset(&noted.sa_mask);
    sigaction(SIGINT,  &noted, nullptr);
    sigaction(SIGTERM, &noted, nullptr);

    gagent::fipa::DfAgent  df;
    gagent::fipa::AmsAgent ams_agent;
    ams_agent.init();
    df.init();

    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGTERM);
    sigprocmask(SIG_BLOCK, &mask, nullptr);
    std::cout << "[fipa] agents ams (pid " << ams_agent.chldpid << ") et df (pid "
              << df.chldpid << ") lancés\n" << std::flush;
    // Un signal reçu avant le blocage est noté ; reçu après, il attend sigwait().
    int sig = 0;
    if (!g_fipa_stop) sigwait(&mask, &sig);

    const pid_t agents[] = {df.chldpid, ams_agent.chldpid};
    for (pid_t p : agents) ::kill(p, SIGTERM);
    for (pid_t p : agents) {
        bool gone = false;
        for (int i = 0; i < 60 && !gone; ++i) {   // 3 s au plus
            gone = ::waitpid(p, nullptr, WNOHANG) != 0;
            if (!gone) ::usleep(50 * 1000);
        }
        if (!gone) { ::kill(p, SIGKILL); ::waitpid(p, nullptr, 0); }
    }
    return 0;
}

// -- Chargement de la config libconfig (pour les anciens paramètres réseau) ----

static void load_config(const std::string& path, Args& args)
{
    libconfig::Config cfg;
    try {
        cfg.readFile(path.c_str());
        if (cfg.exists("plt_address")) args.setIpAdrPlt(cfg.lookup("plt_address").c_str());
        if (cfg.exists("plt_port"))    args.setPortPlt (cfg.lookup("plt_port").c_str());
        if (cfg.exists("mng_address")) args.setIpAdrMng(cfg.lookup("mng_address").c_str());
        if (cfg.exists("mng_port"))    args.setPortMng (cfg.lookup("mng_port").c_str());
        if (cfg.exists("mon_address")) args.setIpAdrMon(cfg.lookup("mon_address").c_str());
        if (cfg.exists("mon_port"))    args.setPortMon (cfg.lookup("mon_port").c_str());
        if (cfg.exists("unclaimed_limit")) {
            int n = 0;
            if (cfg.lookupValue("unclaimed_limit", n) && n > 0) g_unclaimed_limit = n;
            else std::cerr << "[platform] unclaimed_limit invalide dans " << path
                           << " : " << g_unclaimed_limit << " gardé\n";
        }
    } catch (...) {}
}

// -- main ----------------------------------------------------------------------

int main(int argc, char* argv[])
{
    Args args;
    load_config("config.cfg", args);

    int mode = Args::getAppName(argc, argv);

    switch (mode) {

    /* ---------------------------------------------------------------- */
    case Args::AGENT_PLATFORM: {
        if (Args::argsUsageAgentPlatform(argc, argv, &args) != 0) return 1;

        // Une plateforme sert déjà cette instance : ne pas lui prendre ses
        // sockets (elles seraient effacées à l'arrêt de l'une des deux).
        for (const std::string& p : {gagent::platform::PlatformConfig::ams_socket_path(),
                                     gagent::platform::PlatformConfig::df_socket_path()}) {
            if (unix_socket_live(p)) {
                std::cerr << "[Platform] " << p << " : une plateforme tourne déjà"
                             " (GAGENT_INSTANCE pour en lancer une autre)\n";
                return 1;
            }
        }

        // Un client parti avant la réponse ne doit pas arrêter la plateforme :
        // l'écriture échoue (EPIPE) au lieu de lever SIGPIPE.
        std::signal(SIGPIPE, SIG_IGN);

        // Bloquer SIGINT/SIGTERM avant de créer les threads
        sigset_t mask;
        sigemptyset(&mask);
        sigaddset(&mask, SIGINT);
        sigaddset(&mask, SIGTERM);
        sigprocmask(SIG_BLOCK, &mask, nullptr);

        gagent::platform::AMS            ams;
        gagent::platform::DF             df;
        gagent::platform::SlaveRegistry  registry;  // utilisé en mode master
        std::string                      effective_slave_ip; // utilisé au nettoyage slave

        ams.onSlaveGone([&df](const std::string& ip) { df.deregisterSlave(ip); });
        ams.startMonitor();
        df.startMonitor();

        // Toujours démarrer les sockets Unix locaux
        std::thread([&ams]() {
            ams.serve(gagent::platform::PlatformConfig::ams_socket_path());
        }).detach();

        std::thread([&df]() {
            df.serve(gagent::platform::PlatformConfig::df_socket_path());
        }).detach();

        // -- Mode MASTER ----------------------------------------------
        if (args.isMaster()) {
            std::string local_ip = args.localIP().empty()
                                 ? detect_local_ip()
                                 : args.localIP();
            int ams_port = std::stoi(args.getPortPlt());
            int df_port  = ams_port + 1;

            ams.setSlaveRegistry(&registry);

            // Avec --ip, l'AMS et le DF n'écoutent que sur cette adresse ;
            // sans, sur toutes les interfaces, comme avant.
            const std::string listen_ip = listen_address(args.localIP());
            g_source_ip = listen_ip;

            std::thread([&ams, ams_port, listen_ip]() {
                ams.serve_tcp(ams_port, listen_ip);
            }).detach();

            std::thread([&df, df_port, listen_ip]() {
                df.serve_tcp(df_port, listen_ip);
            }).detach();

            registry.startWatchdog(ams, df);
            std::thread(watch_cluster_agents, listen_ip.empty() ? std::string("127.0.0.1") : listen_ip,
                        ams_port, local_ip).detach();

            // Écrire la config : slave_ip = local_ip (les agents locaux
            // sur le master peuvent aussi utiliser TCP)
            write_config(/*master_ip=*/"", ams_port,
                         /*slave_ip=*/local_ip,
                         args.controlPort(), args.basePort());

            std::cout << "[Platform] master démarré - IP=" << local_ip
                      << " AMS TCP:" << ams_port
                      << " DF TCP:" << df_port << "\n";
        }

        // -- Mode SLAVE ----------------------------------------------
        else if (args.isSlave()) {
            // Parser l'adresse master "ip:port"
            std::string slave_str = args.slaveAddr();
            auto colon = slave_str.rfind(':');
            if (colon == std::string::npos) {
                std::cerr << "[slave] format invalide, attendu ip:port\n";
                return 1;
            }
            std::string master_ip   = slave_str.substr(0, colon);
            int         master_port = std::stoi(slave_str.substr(colon + 1));

            // Détecter/choisir l'IP de cette machine
            std::string slave_ip = args.localIP().empty()
                                 ? detect_local_ip()
                                 : args.localIP();

            // Avec --ip : les connexions vers le master partent de cette
            // adresse, et le serveur de contrôle n'écoute que sur elle.
            const std::string listen_ip = listen_address(args.localIP());
            g_source_ip = listen_ip;

            // Enregistrer auprès du master (REGISTER_SLAVE)
            std::string resp = tcp_request(master_ip, master_port,
                "REGISTER_SLAVE " + std::to_string(args.controlPort()));
            if (resp.empty() || resp.substr(0, 2) != "OK") {
                std::cerr << "[slave] impossible de joindre le master "
                          << master_ip << ":" << master_port << "\n";
                return 1;
            }
            // Le master peut corriger l'IP (via getpeername) si pas de --ip
            if (args.localIP().empty() && resp.size() > 3) {
                std::string detected = resp.substr(3);
                // Trim whitespace
                while (!detected.empty() && (detected.back() == '\n'
                        || detected.back() == '\r' || detected.back() == ' '))
                    detected.pop_back();
                if (!detected.empty()) slave_ip = detected;
            }

            effective_slave_ip = slave_ip;
            std::cout << "[Platform] esclave démarré - IP=" << slave_ip
                      << " master=" << master_ip << ":" << master_port << "\n";

            // Écrire le fichier de configuration pour les agents
            write_config(master_ip, master_port, slave_ip,
                         args.controlPort(), args.basePort());

            // Thread de heartbeat
            std::thread([master_ip, master_port, slave_ip]() {
                while (true) {
                    std::this_thread::sleep_for(std::chrono::seconds(5));
                    tcp_request(master_ip, master_port,
                                "HEARTBEAT " + slave_ip);
                }
            }).detach();

            std::thread(watch_cluster_agents, master_ip, master_port, slave_ip).detach();

            // Serveur de contrôle (KILL / SUSPEND / WAKE)
            int ctrl_port = args.controlPort();
            const ControlContext control{master_ip, master_port, slave_ip};
            std::thread([ctrl_port, listen_ip, control]() {
                std::atomic<bool> running{true};
                run_control_server(ctrl_port, running, control, listen_ip);
            }).detach();
        }

        // -- Mode LOCAL -----------------------------------------------
        else {
            std::cout << "[Platform] mode local (Unix sockets uniquement)\n";
        }

        // Agents d'accueil FIPA : une fois les serveurs et la configuration en
        // place. Un esclave n'en lance pas : ceux du master servent le cluster.
        pid_t fipa_agents = -1;
        if (args.fipa() && !args.isSlave()) {
            fipa_agents = start_fipa_agents();
            if (fipa_agents < 0) std::cerr << "[Platform] agents df et ams non lancés\n";
            else std::cout << "[Platform] agents d'accueil FIPA df et ams (--fipa)\n";
        } else if (args.fipa()) {
            std::cout << "[Platform] --fipa ignoré sur un esclave : df et ams sont sur le master\n";
        }

        std::thread([&ams, &df]() {
            std::string line;
            while (std::getline(std::cin, line)) {
                if (line == "dump") { ams.dump(); df.dump(); }
                if (line == "quit") { std::raise(SIGTERM); break; }
            }
        }).detach();

        std::cout << "[Platform] en attente (Ctrl+C pour arrêter)...\n";
        int sig = 0;
        sigwait(&mask, &sig);

        // Les agents d'accueil d'abord : ils se désinscrivent tant que l'AMS répond.
        stop_fipa_agents(fipa_agents);

        // Nettoyage sur esclave
        if (args.isSlave() && !effective_slave_ip.empty()) {
            auto colon = args.slaveAddr().rfind(':');
            std::string master_ip   = args.slaveAddr().substr(0, colon);
            int         master_port = std::stoi(args.slaveAddr().substr(colon + 1));
            tcp_request(master_ip, master_port,
                        "DEREGISTER_SLAVE " + effective_slave_ip);
            ::unlink(gagent::platform::PlatformConfig::config_path().c_str());
        }

        // Sockets Unix de cette instance : rien ne doit rester après l'arrêt
        ::unlink(gagent::platform::PlatformConfig::ams_socket_path().c_str());
        ::unlink(gagent::platform::PlatformConfig::df_socket_path().c_str());

        std::cout << "[Platform] arrêt (signal " << sig << ")\n";
        _exit(0);
    }

    /* ---------------------------------------------------------------- */
    case Args::AGENT_FIPA:
        return run_fipa_agents();

    /* ---------------------------------------------------------------- */
    case Args::AGENT_MANAGER: {
        gagent::platform::Manager mgr;
        return mgr.run(argc, argv);
    }

    /* ---------------------------------------------------------------- */
    case Args::AGENT_MONITOR: {
        if (Args::argsUsageAgentMonitor(argc, argv, &args) != 0) return 1;
        gagent::platform::Monitor monitor(
            args.getIpAdrMon(),
            std::stoi(args.getPortMon()));
        monitor.run();
        break;
    }

    default:
        std::cerr << "Usage : agentplatform | agentmanager | agentmonitor\n";
        return 1;
    }

    return 0;
}
