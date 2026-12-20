/*
 * test_robustness.cpp - Serveur de migration, signaux et noms en double
 *
 * Cinq défauts, chacun reproduit ici avec de vrais processus :
 *
 *   A. un client muet, ou une ligne sans fin, bloque le serveur de
 *      migration : les ARRIVE suivants ne sont jamais servis ;
 *   B. une réponse écrite à un client qui a coupé lève SIGPIPE, qui
 *      tue le processus du serveur ;
 *   C. les agents créés par ARRIVE héritent du socket d'écoute du
 *      serveur : le port reste pris après la fin du serveur ;
 *   D. un SIGTERM à un seul agent arrête tout le groupe (lanceur et
 *      autres agents), sans takeDown() ; Ctrl+C (SIGINT au groupe) et
 *      SIGTERM au lanceur doivent arrêter chaque agent par takeDown() ;
 *   E. deux agents vivants du même nom : le second prend la file du
 *      premier et lui vole ses messages.
 *
 * Chaque scénario vit dans son propre groupe de processus, tué à la fin
 * quoi qu'il arrive. Aucune plateforme n'est nécessaire ; si elle tourne,
 * le scénario E passe par l'AMS (refus du nom) au lieu du mode local.
 */

#include <gagent/core/Agent.hpp>
#include <gagent/core/AgentCore.hpp>
#include <gagent/core/AgentFactory.hpp>
#include <gagent/core/Behaviour.hpp>
#include <gagent/messaging/AclMQ.hpp>
#include <gagent/platform/AMSClient.hpp>

#include <random>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fstream>
#include <functional>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

/**
 * Un port TCP libre. Il est pris sous la plage où le système choisit les
 * ports des connexions sortantes (32768 et plus, sous Linux) : un port de
 * cette plage peut être pris, entre la vérification et l'ouverture, par la
 * connexion d'un autre test lancé en même temps (ctest -j). Le numéro est
 * tiré au hasard, pour que deux tests ne choisissent pas le même.
 */
static int free_port()
{
    static std::mt19937 rng{std::random_device{}()};
    for (int attempt = 0; attempt < 200; ++attempt) {
        const int port = std::uniform_int_distribution<int>(10000, 31999)(rng);
        int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd < 0) return 0;
        sockaddr_in addr{};
        addr.sin_family      = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
        addr.sin_port        = htons(static_cast<uint16_t>(port));
        const bool ok = ::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0;
        ::close(fd);
        if (ok) return port;
    }
    return 0;
}

using namespace gagent;
using namespace gagent::messaging;

// -- Résultats ----------------------------------------------------------------

static int passed = 0;
static int failed = 0;

#define CHECK(cond, label) \
    do { \
        if (cond) { std::cout << "  [OK]   " << label << "\n"; ++passed; } \
        else      { std::cout << "  [FAIL] " << label << "\n"; ++failed; } \
    } while (0)

// -- Fichiers témoins ----------------------------------------------------------
// Les agents écrivent dans g_dir : <nom>.pid au setup(), <nom>.down au
// takeDown(), <nom>.<pid>.recv une ligne par message reçu.

static std::string g_dir;

static void write_file(const std::string& path, const std::string& text, bool append = false)
{
    std::ofstream f(path, append ? std::ios::app : std::ios::trunc);
    f << text;
}

static std::string read_file(const std::string& path)
{
    std::ifstream f(path);
    if (!f) return "";
    return std::string(std::istreambuf_iterator<char>(f), {});
}

static bool file_exists(const std::string& path)
{
    struct stat st;
    return ::stat(path.c_str(), &st) == 0;
}

static int count_lines(const std::string& path)
{
    std::string s = read_file(path);
    int n = 0;
    for (char c : s) if (c == '\n') ++n;
    return n;
}

/** Fichiers de g_dir dont le nom commence par <prefix>. */
static std::vector<std::string> files_with_prefix(const std::string& prefix)
{
    std::vector<std::string> out;
    DIR* d = ::opendir(g_dir.c_str());
    if (!d) return out;
    while (auto* e = ::readdir(d)) {
        std::string n = e->d_name;
        if (n.rfind(prefix, 0) == 0) out.push_back(n);
    }
    ::closedir(d);
    return out;
}

// -- Attentes ------------------------------------------------------------------

static bool wait_for(const std::function<bool()>& cond, int timeout_ms)
{
    auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < end) {
        if (cond()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return cond();
}

/** Vrai si <pid> existe et n'est pas un zombie. */
static bool alive(pid_t pid)
{
    if (pid <= 0) return false;
    std::string stat = read_file("/proc/" + std::to_string(pid) + "/stat");
    if (stat.empty()) return false;
    auto rp = stat.rfind(')');
    return rp != std::string::npos && rp + 2 < stat.size() && stat[rp + 2] != 'Z';
}

/** Vrai s'il reste un processus vivant dans le groupe <pgid>. */
static bool group_alive(pid_t pgid)
{
    DIR* d = ::opendir("/proc");
    if (!d) return false;
    bool found = false;
    while (auto* e = ::readdir(d)) {
        pid_t p = std::atoi(e->d_name);
        if (p <= 0) continue;
        std::string stat = read_file("/proc/" + std::to_string(p) + "/stat");
        auto rp = stat.rfind(')');
        if (rp == std::string::npos) continue;
        char state = 0; int ppid = 0, pg = 0;
        if (std::sscanf(stat.c_str() + rp + 2, "%c %d %d", &state, &ppid, &pg) != 3) continue;
        if (pg == pgid && state != 'Z') { found = true; break; }
    }
    ::closedir(d);
    return found;
}

/** Attend la fin d'un fils direct ; rend son statut, ou -1 s'il vit encore. */
static int wait_child(pid_t pid, int timeout_ms)
{
    int status = 0;
    bool done = wait_for([&] { return ::waitpid(pid, &status, WNOHANG) == pid; }, timeout_ms);
    return done ? status : -1;
}

static int read_pid(const std::string& name)
{
    return std::atoi(read_file(g_dir + "/" + name + ".pid").c_str());
}

// -- Agent témoin --------------------------------------------------------------

class EchoBehaviour : public CyclicBehaviour {
public:
    explicit EchoBehaviour(Agent* ag) : CyclicBehaviour(ag) {}
    void action() override {
        if (auto m = receiveUnclaimed()) {
            write_file(g_dir + "/" + this_agent->getAgentId().getAgentName() + "."
                           + std::to_string(::getpid()) + ".recv",
                       m->getContent() + "\n", true);
            return;
        }
        block(std::chrono::milliseconds(100));
    }
};

class EchoAgent : public Agent {
public:
    void setup() override {
        write_file(g_dir + "/" + name() + ".pid", std::to_string(::getpid()));
        addBehaviour(new EchoBehaviour(this));
    }
    void takeDown() override {
        write_file(g_dir + "/" + name() + ".down", std::to_string(::getpid()));
    }
    std::string agentTypeName() const override { return "Echo"; }
private:
    std::string name() { return getAgentId().getAgentName(); }
};

// -- Serveur de migration ------------------------------------------------------

/** Lance un serveur de migration dans un nouveau groupe ; rend son pid. */
static pid_t start_server(int port)
{
    pid_t pid = ::fork();
    if (pid == 0) {
        ::setpgid(0, 0);
        AgentFactory::instance().registerType("Echo", [] { return new EchoAgent(); });
        AgentFactory::instance().startMigrationServer(port);
        _exit(3);   // le serveur ne doit pas rendre la main
    }
    ::setpgid(pid, pid);
    return pid;
}

static int connect_to(int port, int timeout_ms = 3000)
{
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct timeval tv { timeout_ms / 1000, (timeout_ms % 1000) * 1000 };
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port   = htons(static_cast<uint16_t>(port));
    ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

static bool wait_server(int port)
{
    return wait_for([&] {
        int fd = connect_to(port);
        if (fd < 0) return false;
        ::close(fd);
        return true;
    }, 3000);
}

/** Envoie <line> et rend la réponse (vide si rien dans le délai). */
static std::string request(int port, const std::string& line, int timeout_ms)
{
    int fd = connect_to(port, timeout_ms);
    if (fd < 0) return "";
    ::send(fd, line.data(), line.size(), MSG_NOSIGNAL);
    char buf[256] = {};
    ssize_t n = ::recv(fd, buf, sizeof(buf) - 1, 0);
    ::close(fd);
    return n > 0 ? std::string(buf, static_cast<size_t>(n)) : "";
}

static void kill_group(pid_t pgid)
{
    ::kill(-pgid, SIGKILL);
    wait_for([&] { return !group_alive(pgid); }, 3000);
    while (::waitpid(-1, nullptr, WNOHANG) > 0) {}
}

static void unlink_queue(const std::string& name)
{
    ::unlink(("/tmp/acl_" + name).c_str());
}

// -- A. Client muet et ligne sans fin ------------------------------------------

static void scenario_mute_client(int port)
{
    std::cout << "\n-- A. serveur de migration : client muet, ligne sans fin\n";
    pid_t srv = start_server(port);
    if (!wait_server(port)) { CHECK(false, "le serveur démarre"); kill_group(srv); return; }

    int mute = connect_to(port);   // se connecte, n'envoie rien
    std::string r = request(port, "ARRIVE Nope x -\n", 8000);
    CHECK(r.rfind("ERR", 0) == 0,
          "un client muet ne bloque pas les autres (réponse : \"" + r.substr(0, r.find('\n')) + "\")");
    if (mute >= 0) ::close(mute);

    // Ligne de 1 Mo sans fin de ligne : le serveur doit couper.
    int big = connect_to(port, 8000);
    bool cut = false;
    if (big >= 0) {
        std::string junk(1 << 20, 'x');
        size_t sent = 0;
        while (sent < junk.size()) {
            ssize_t n = ::send(big, junk.data() + sent, junk.size() - sent, MSG_NOSIGNAL);
            if (n <= 0) break;     // le serveur a coupé, ou ne lit plus
            sent += static_cast<size_t>(n);
        }
        char buf[64];
        ssize_t n = ::recv(big, buf, sizeof(buf), 0);
        cut = n >= 0 || (errno != EAGAIN && errno != EWOULDBLOCK);   // réponse ou fermeture
        ::close(big);
    }
    CHECK(cut, "une ligne sans fin est coupée par le serveur");

    r = request(port, "ARRIVE Nope x -\n", 8000);
    CHECK(r.rfind("ERR", 0) == 0, "le serveur répond encore après une ligne trop longue");

    kill_group(srv);
}

// -- B. SIGPIPE ------------------------------------------------------------------

static void scenario_sigpipe(int port)
{
    std::cout << "\n-- B. serveur de migration : client qui coupe avant la réponse\n";
    pid_t srv = start_server(port);
    if (!wait_server(port)) { CHECK(false, "le serveur démarre"); kill_group(srv); return; }

    for (int i = 0; i < 30 && alive(srv); ++i) {
        int fd = connect_to(port);
        if (fd < 0) continue;
        // Rien n'est envoyé : le serveur attend sa ligne, reçoit le RST
        // (ECONNRESET), puis écrit « ERR bad format » sur un socket mort.
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        struct linger lg { 1, 0 };   // fermeture par RST
        ::setsockopt(fd, SOL_SOCKET, SO_LINGER, &lg, sizeof(lg));
        ::close(fd);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    int status = 0;
    bool dead = ::waitpid(srv, &status, WNOHANG) == srv;
    CHECK(!dead, std::string("le serveur survit aux clients qui coupent")
                     + (dead && WIFSIGNALED(status)
                            ? std::string(" (tué par ") + strsignal(WTERMSIG(status)) + ")" : ""));
    if (!dead) {
        std::string r = request(port, "ARRIVE Nope x -\n", 8000);
        CHECK(r.rfind("ERR", 0) == 0, "le serveur répond encore ensuite");
    }
    kill_group(srv);
}

// -- C. Socket d'écoute hérité ---------------------------------------------------

static void scenario_inherited_socket(int port, const std::string& P)
{
    std::cout << "\n-- C. serveur de migration : socket d'écoute hérité par les agents\n";
    const std::string name = P + "heir";
    unlink_queue(name);
    pid_t srv = start_server(port);
    if (!wait_server(port)) { CHECK(false, "le serveur démarre"); kill_group(srv); return; }

    std::string r = request(port, "ARRIVE Echo " + name + " -\n", 3000);
    CHECK(r.rfind("OK", 0) == 0, "ARRIVE Echo crée l'agent");
    bool up = wait_for([&] { return read_pid(name) > 0; }, 5000);
    CHECK(up, "l'agent créé par ARRIVE démarre");

    ::kill(srv, SIGKILL);              // le serveur seul, pas l'agent
    wait_child(srv, 3000);

    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr{};
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port        = htons(static_cast<uint16_t>(port));
    bool bound = ::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0
              && ::listen(fd, 1) == 0;
    int err = errno;
    ::close(fd);
    CHECK(bound, std::string("le port est libre après la fin du serveur, agent vivant")
                     + (bound ? "" : std::string(" (") + std::strerror(err) + ")"));

    kill_group(srv);
    unlink_queue(name);
}

// -- D. Signaux -------------------------------------------------------------------

/** Lanceur : initAgentSystem(), agents <names>, syncAgentSystem(). */
static pid_t start_launcher(const std::vector<std::string>& names)
{
    pid_t pid = ::fork();
    if (pid == 0) {
        ::setpgid(0, 0);
        AgentCore::initAgentSystem();
        std::vector<EchoAgent*> agents;
        for (auto& n : names) {
            auto* a = new EchoAgent();
            a->setAgentName(n);
            a->init();
            agents.push_back(a);
        }
        AgentCore::syncAgentSystem();
        _exit(0);
    }
    ::setpgid(pid, pid);
    return pid;
}

static bool agents_up(const std::vector<std::string>& names)
{
    return wait_for([&] {
        for (auto& n : names) if (read_pid(n) <= 0) return false;
        return true;
    }, 5000);
}

static void scenario_signals(const std::string& P)
{
    std::cout << "\n-- D. signaux : un agent seul, Ctrl+C, SIGTERM au lanceur\n";

    // D1. SIGTERM à un seul agent.
    {
        const std::string a = P + "sig-a", b = P + "sig-b";
        unlink_queue(a); unlink_queue(b);
        pid_t l = start_launcher({a, b});
        bool up = agents_up({a, b});
        CHECK(up, "D1 : deux agents démarrent");
        if (up) {
            pid_t pa = read_pid(a), pb = read_pid(b);
            ::kill(pa, SIGTERM);
            bool a_gone = wait_for([&] { return !alive(pa); }, 3000);
            std::this_thread::sleep_for(std::chrono::milliseconds(1500));   // laisser la cascade se faire
            CHECK(a_gone,                         "D1 : l'agent visé s'arrête");
            CHECK(file_exists(g_dir + "/" + a + ".down"), "D1 : l'agent visé passe par takeDown()");
            CHECK(alive(pb),                      "D1 : l'autre agent continue");
            CHECK(alive(l),                       "D1 : le lanceur continue");
        }
        kill_group(l);
        unlink_queue(a); unlink_queue(b);
    }

    // D2. Ctrl+C : SIGINT à tout le groupe.
    {
        const std::string a = P + "int-a", b = P + "int-b";
        unlink_queue(a); unlink_queue(b);
        pid_t l = start_launcher({a, b});
        bool up = agents_up({a, b});
        CHECK(up, "D2 : deux agents démarrent");
        if (up) {
            ::kill(-l, SIGINT);
            int status = wait_child(l, 6000);
            CHECK(status != -1 && WIFEXITED(status),
                  "D2 : le lanceur se termine normalement (pas de SIGKILL)");
            CHECK(file_exists(g_dir + "/" + a + ".down") && file_exists(g_dir + "/" + b + ".down"),
                  "D2 : chaque agent passe par takeDown()");
            CHECK(wait_for([&] { return !group_alive(l); }, 3000), "D2 : aucun processus ne reste");
            CHECK(!file_exists("/tmp/acl_" + a) && !file_exists("/tmp/acl_" + b),
                  "D2 : les files /tmp/acl_<nom> sont retirées");
        }
        kill_group(l);
        unlink_queue(a); unlink_queue(b);
    }

    // D3. SIGTERM au lanceur seul (kill <pid>).
    {
        const std::string a = P + "term-a", b = P + "term-b";
        unlink_queue(a); unlink_queue(b);
        pid_t l = start_launcher({a, b});
        bool up = agents_up({a, b});
        CHECK(up, "D3 : deux agents démarrent");
        if (up) {
            ::kill(l, SIGTERM);
            int status = wait_child(l, 6000);
            CHECK(status != -1 && WIFEXITED(status),
                  "D3 : le lanceur se termine normalement (pas de SIGKILL)");
            CHECK(file_exists(g_dir + "/" + a + ".down") && file_exists(g_dir + "/" + b + ".down"),
                  "D3 : chaque agent passe par takeDown()");
            CHECK(wait_for([&] { return !group_alive(l); }, 3000), "D3 : aucun processus ne reste");
        }
        kill_group(l);
        unlink_queue(a); unlink_queue(b);
    }
}

// -- E. Deux agents du même nom ----------------------------------------------------

static bool platform_running()
{
    gagent::platform::AMSClient ams;
    const std::string probe = "__robustness_probe_" + std::to_string(::getpid());
    bool ok = ams.registerAgent(probe, ::getpid(), "/" + probe);
    if (ok) ams.deregisterAgent(probe);
    return ok;
}

static void scenario_duplicate(const std::string& P)
{
    const bool platform = platform_running();
    std::cout << "\n-- E. deux agents du même nom ("
              << (platform ? "plateforme présente" : "sans plateforme") << ")\n";
    const std::string name = P + "dup";
    unlink_queue(name);

    pid_t l1 = start_launcher({name});
    bool up = agents_up({name});
    CHECK(up, "le premier agent démarre");
    if (!up) { kill_group(l1); return; }
    pid_t first = read_pid(name);

    // Le premier agent ouvre sa file à son premier receive() : un message
    // reçu prouve qu'il écoute avant que le second n'arrive.
    const std::string first_recv = g_dir + "/" + name + "." + std::to_string(first) + ".recv";
    // Chaque envoi part d'un processus neuf, donc d'une connexion neuve,
    // comme un vrai client : une connexion ZeroMQ déjà établie resterait
    // attachée au socket du premier agent.
    auto send_batch = [&](const std::vector<std::string>& contents) {
        pid_t c = ::fork();
        if (c == 0) {
            for (auto& content : contents) {
                ACLMessage m(ACLMessage::Performative::INFORM);
                m.setSender(AgentIdentifier{P + "tester"});
                m.addReceiver(AgentIdentifier{name});
                m.setContent(content);
                acl_send(name, m);
            }
            acl_flush();
            _exit(0);
        }
        wait_child(c, 10000);
    };
    send_batch({"hello"});
    CHECK(wait_for([&] { return count_lines(first_recv) >= 1; }, 5000),
          "le premier agent reçoit ses messages");

    pid_t l2 = start_launcher({name});
    std::this_thread::sleep_for(std::chrono::milliseconds(2000));
    pid_t now = read_pid(name);
    CHECK(now == first, "le second agent du même nom ne démarre pas (setup() non appelé)");

    const int N = 20;
    std::vector<std::string> batch;
    for (int i = 0; i < N; ++i) batch.push_back("m" + std::to_string(i));
    send_batch(batch);
    wait_for([&] { return count_lines(first_recv) >= N + 1; }, 5000);
    int got = count_lines(first_recv) - 1;
    CHECK(got == N, "le premier agent reçoit tous les messages suivants ("
                        + std::to_string(got) + "/" + std::to_string(N) + ")");
    CHECK(alive(first), "le premier agent vit toujours");

    kill_group(l2);
    kill_group(l1);
    unlink_queue(name);
    if (platform) {
        gagent::platform::AMSClient ams;
        ams.deregisterAgent(name);
    }
}

// -- Main -----------------------------------------------------------------------------

int main(int argc, char** argv)
{
    // Un argument : ne lancer que les scénarios cités (ex. « AE »).
    const std::string only = argc > 1 ? argv[1] : "ABCDE";
    auto want = [&](char c) { return only.find(c) != std::string::npos; };
    std::cout.setf(std::ios::unitbuf);   // rien en tampon au moment des fork()

    char tmpl[] = "/tmp/gagent-robustness-XXXXXX";
    if (!::mkdtemp(tmpl)) { std::perror("mkdtemp"); return 1; }
    g_dir = tmpl;

    const std::string P = "rb" + std::to_string(::getpid()) + "-";
    if (want('A')) scenario_mute_client(free_port());
    if (want('B')) scenario_sigpipe(free_port());
    if (want('C')) scenario_inherited_socket(free_port(), P);
    if (want('D')) scenario_signals(P);
    if (want('E')) scenario_duplicate(P);

    if (!std::getenv("KEEP")) {
        std::string cmd = "rm -rf '" + g_dir + "'";
        if (std::system(cmd.c_str()) != 0) std::cerr << "rm " << g_dir << " a échoué\n";
    } else std::cout << "fichiers témoins gardés dans " << g_dir << "\n";

    std::cout << "\n" << passed << " OK, " << failed << " FAIL\n";
    return failed == 0 ? 0 : 1;
}
