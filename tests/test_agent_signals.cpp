/*
 * test_agent_signals.cpp - Aucun signal sans confirmation du pid
 *
 * agentmanager suspend / wake / kill et le serveur de contrôle d'un esclave
 * ne signalent un agent que si /proc confirme que son pid est encore celui
 * du processus inscrit. Le test lance un master et un esclave sur cette
 * machine (instances privées), inscrit des processus à lui avec la date de
 * démarrage qu'il choisit, et regarde ce qui leur arrive :
 *   1. agentmanager, agent de sa machine
 *   2. serveur de contrôle de l'esclave, commandes directes
 *   3. agentmanager, agent d'un esclave
 * Pour chacun : pid confirmé -> signal ; pid repris -> rien, agent retiré de
 * l'AMS et du DF ; date de démarrage inconnue -> rien, agent retiré.
 */

#include <gagent/core/Agent.hpp>   // SIG_AGENT_*

#include "../platform/common/process.hpp"

#include <arpa/inet.h>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <fstream>
#include <functional>
#include <iostream>
#include <netinet/in.h>
#include <sstream>
#include <string>
#include <sys/socket.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

using Steady = std::chrono::steady_clock;

static int g_ok = 0, g_fail = 0;
static void check(bool cond, const std::string& label)
{
    std::cout << "  [" << (cond ? "OK  " : "FAIL") << "] " << label << std::endl;
    cond ? g_ok++ : g_fail++;
}
static bool wait_for(const std::function<bool()>& f, int timeout_ms = 5000)
{
    const auto end = Steady::now() + std::chrono::milliseconds(timeout_ms);
    while (!f()) {
        if (Steady::now() > end) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return true;
}

// -- Processus -------------------------------------------------------------------

static pid_t start_platform(const std::string& instance, std::vector<std::string> args,
                            const std::string& log = "")
{
    std::cout.flush();
    const pid_t p = ::fork();
    if (p != 0) return p;
    ::setenv("GAGENT_INSTANCE", instance.c_str(), 1);
    if (!log.empty()) ::setenv("GAGENT_LOG", log.c_str(), 1);
    if (!std::freopen("/dev/null", "r", stdin) || !std::freopen("/dev/null", "w", stdout)) ::_exit(126);
    std::vector<char*> argv{const_cast<char*>("agentplatform")};
    for (auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    ::execv(GAGENT_PLATFORM_BIN, argv.data());
    ::_exit(127);
}
static void stop_process(pid_t p, int sig = SIGTERM)
{
    if (p <= 0) return;
    ::kill(p, sig);
    if (!wait_for([&] { return ::waitpid(p, nullptr, WNOHANG) != 0; }, 3000)) {
        ::kill(p, SIGKILL);
        ::waitpid(p, nullptr, 0);
    }
}

/** Ce que rend une commande agentmanager. */
struct Run {
    int         code = -1;
    std::string text;   // sorties standard et d'erreur
};
static Run manager(const std::string& instance, const std::string& log,
                   const std::string& command, const std::string& name)
{
    std::cout.flush();
    int out[2];
    if (::pipe(out) != 0) return {};
    const pid_t p = ::fork();
    if (p == 0) {
        ::setenv("GAGENT_INSTANCE", instance.c_str(), 1);
        ::setenv("GAGENT_LOG", log.c_str(), 1);
        ::dup2(out[1], 1);
        ::dup2(out[1], 2);
        ::close(out[0]);
        ::close(out[1]);
        ::execl(GAGENT_PLATFORM_BIN, "agentmanager", command.c_str(), name.c_str(),
                static_cast<char*>(nullptr));
        ::_exit(127);
    }
    ::close(out[1]);
    Run r;
    char buf[1024];
    for (ssize_t n; (n = ::read(out[0], buf, sizeof(buf))) > 0; ) r.text.append(buf, std::size_t(n));
    ::close(out[0]);
    int status = 0;
    ::waitpid(p, &status, 0);
    if (WIFEXITED(status)) r.code = WEXITSTATUS(status);
    return r;
}

/**
 * Un processus du test inscrit comme agent. `listens` : il attend les signaux
 * d'état comme un agent gAgent, et écrit ce qu'il reçoit ('s' suspendu, 'w'
 * réveillé) ; SIG_AGENT_DELETE le fait finir avec le code 42. Sinon il
 * n'attend aucun signal, comme un programme qui n'est pas un agent gAgent.
 */
struct Proc {
    pid_t pid = -1;
    int   fd  = -1;       // ce que le processus a reçu
    std::string got;

    static int& out() { static int fd = -1; return fd; }
    static void on_signal(int sig)
    {
        if (sig == SIG_AGENT_DELETE) ::_exit(42);
        const char c = sig == SIG_AGENT_SUSPEND ? 's' : 'w';
        if (::write(out(), &c, 1) != 1) ::_exit(3);
    }
    explicit Proc(bool listens = true)
    {
        int p[2];
        if (::pipe(p) != 0) return;
        std::cout.flush();
        pid = ::fork();
        if (pid == 0) {
            ::close(p[0]);
            out() = p[1];
            if (listens) {
                struct sigaction sa{};
                sa.sa_handler = on_signal;
                sigemptyset(&sa.sa_mask);
                for (int s : {SIG_AGENT_DELETE, SIG_AGENT_SUSPEND, SIG_AGENT_WAKE})
                    sigaction(s, &sa, nullptr);
            }
            const char ready = 'r';
            if (::write(p[1], &ready, 1) != 1) ::_exit(3);
            ::alarm(60);   // meurt avec le test
            for (;;) ::pause();
        }
        ::close(p[1]);
        fd = p[0];
        char c = 0;
        if (::read(fd, &c, 1) != 1) pid = -1;   // prêt : signaux installés
        ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
    }
    ~Proc()
    {
        if (pid > 0) { ::kill(pid, SIGKILL); ::waitpid(pid, nullptr, 0); }
        if (fd >= 0) ::close(fd);
    }
    Proc(const Proc&) = delete;
    Proc& operator=(const Proc&) = delete;

    unsigned long long start() const { return gagent::platform::read_process(int(pid)).start; }
    /** Tout ce que le processus a reçu jusqu'ici. */
    const std::string& received()
    {
        char c;
        while (::read(fd, &c, 1) == 1) got += c;
        return got;
    }
    bool receives(const std::string& all) { return wait_for([&] { return received() == all; }, 3000); }
    /** Vrai si le processus tourne encore, sans rien avoir reçu de plus que `all`. */
    bool untouched(const std::string& all = "")
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        return ::waitpid(pid, nullptr, WNOHANG) == 0 && received() == all;
    }
    /** Attend la fin du processus : son code de sortie, ou -signal. */
    int ended()
    {
        int status = 0;
        if (!wait_for([&] { return ::waitpid(pid, &status, WNOHANG) == pid; }, 3000)) return 0;
        pid = -1;
        return WIFEXITED(status) ? WEXITSTATUS(status) : -WTERMSIG(status);
    }
};

// -- Réseau ----------------------------------------------------------------------

static std::string tcp(const std::string& ip, int port, const std::string& cmd)
{
    int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    struct sockaddr_in a{};
    a.sin_family = AF_INET; a.sin_port = htons(uint16_t(port));
    ::inet_pton(AF_INET, ip.c_str(), &a.sin_addr);
    struct timeval tv { 4, 0 };
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    std::string out;
    if (::connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof(a)) == 0) {
        const std::string l = cmd + "\n";
        if (::send(fd, l.data(), l.size(), MSG_NOSIGNAL) > 0) {
            char buf[4096];
            for (ssize_t n; (n = ::recv(fd, buf, sizeof(buf), 0)) > 0; ) out.append(buf, std::size_t(n));
        }
    }
    ::close(fd);
    return out;
}
/** Trois ports libres qui se suivent. */
static int free_ports()
{
    for (int p = 22000 + int(::getpid()) % 20000; p < 60000; p += 3) {
        bool ok = true;
        for (int i = 0; i < 3 && ok; ++i) {
            int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
            struct sockaddr_in a{};
            a.sin_family = AF_INET; a.sin_port = htons(uint16_t(p + i));
            ok = ::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof(a)) == 0;
            ::close(fd);
        }
        if (ok) return p;
    }
    return -1;
}
static std::string slurp(const std::string& path)
{
    std::ifstream f(path);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}
static bool has(const std::string& text, const std::string& part)
{
    return text.find(part) != std::string::npos;
}

// -- Le cluster du test ------------------------------------------------------------

static const std::string MASTER_IP = "127.0.0.2";
static const std::string SLAVE_IP  = "127.0.0.3";
static int g_port = 0;   // AMS du master ; +1 son DF ; +2 le contrôle de l'esclave

static std::string ams(const std::string& cmd) { return tcp(MASTER_IP, g_port, cmd); }
static std::string df(const std::string& cmd)  { return tcp(MASTER_IP, g_port + 1, cmd); }
static std::string control(const std::string& cmd)
{
    std::string r = tcp(SLAVE_IP, g_port + 2, cmd);
    while (!r.empty() && r.back() == '\n') r.pop_back();
    return r;
}

/** Inscrit <p> à l'AMS et au DF du master, depuis <ip>, avec la date <start> (0 : non donnée). */
static void enroll(const std::string& name, const Proc& p, const std::string& ip, unsigned long long start)
{
    const std::string pid = std::to_string(p.pid);
    ams("REGISTER " + name + " " + pid + " tcp://x " + ip + (start ? " " + std::to_string(start) : ""));
    df("REGISTER " + name + " " + pid + " skill s-" + name + " - - - - " + ip);
}
static bool enrolled(const std::string& name)
{
    return ams("LOOKUP " + name).rfind("OK", 0) == 0 && has(df("SEARCH skill"), "s-" + name);
}
static bool withdrawn(const std::string& name)
{
    return ams("LOOKUP " + name).rfind("ERROR", 0) == 0 && !has(df("SEARCH skill"), "s-" + name);
}
static std::string state(const std::string& name)
{
    std::istringstream ss(ams("LOOKUP " + name));
    std::string ok, n, pid, address, st;
    ss >> ok >> n >> pid >> address >> st;
    return st;
}

// -- 1 et 3. agentmanager ----------------------------------------------------------

// <ip> : la machine des agents ; celle du master (signal direct) ou de
// l'esclave (par son serveur de contrôle). <log> : la trace de celui qui signale.
static void test_manager(const std::string& inst, const std::string& ip, const std::string& tag,
                         const std::string& manager_log, const std::string& signal_log)
{
    const std::size_t traced = slurp(signal_log).size();   // la trace d'avant ne compte pas
    auto run = [&](const std::string& command, const std::string& name) {
        return manager(inst, manager_log, command, tag + name);
    };
    auto add = [&](const std::string& name, const Proc& p, unsigned long long start) {
        enroll(tag + name, p, ip, start);
    };

    {   // pid confirmé : les trois signaux arrivent
        Proc agent;
        add("ok", agent, agent.start());
        Run r = run("suspend", "ok");
        check(r.code == 0 && agent.receives("s"), "suspend, pid confirmé : signal reçu");
        check(state(tag + "ok") == "suspended", "état noté : suspended");
        r = run("wake", "ok");
        check(r.code == 0 && agent.receives("sw") && state(tag + "ok") == "active",
              "wake, pid confirmé : signal reçu, état active");
        r = run("kill", "ok");
        check(r.code == 0 && agent.ended() == 42, "kill, pid confirmé : l'agent s'arrête");
    }
    for (const std::string command : {"kill", "suspend", "wake"}) {
        // pid repris : la date de démarrage n'est plus celle de l'inscription
        Proc other;
        add("reused", other, other.start() + 1);
        const Run r = run(command, "reused");
        check(r.code != 0 && other.untouched(), command + ", pid repris : aucun signal, le processus continue");
        check(has(r.text, "autre processus") && has(r.text, "aucun signal"), "message clair sur la sortie d'erreur");
        check(withdrawn(tag + "reused"), "agent retiré de l'AMS et du DF");
    }
    for (const std::string command : {"kill", "suspend"}) {
        // date de démarrage inconnue à l'inscription : rien ne confirme le pid
        Proc other;
        add("unknown", other, 0);
        const Run r = run(command, "unknown");
        check(r.code != 0 && other.untouched(), command + ", pid non vérifiable : aucun signal");
        check(has(r.text, "impossible de vérifier") && has(r.text, "aucun signal"), "message clair sur la sortie d'erreur");
        check(withdrawn(tag + "unknown"), "agent retiré de l'AMS et du DF");
    }
    {   // même processus, mais ce n'est pas un agent gAgent : un signal d'état le tuerait
        Proc plain(false);
        add("plain", plain, plain.start());
        Run r = run("suspend", "plain");
        check(r.code != 0 && plain.untouched() && has(r.text, "n'attend pas ce signal"),
              "suspend, processus qui n'attend pas le signal : refusé, il continue");
        check(enrolled(tag + "plain"), "son inscription reste");
        r = run("kill", "plain");
        check(r.code == 0 && plain.ended() == -SIG_AGENT_DELETE,
              "kill du même processus : c'est bien celui inscrit, il est arrêté");
    }
    const std::string trace = slurp(signal_log).substr(traced);
    check(has(trace, "signal_withheld") && has(trace, "pid-reused") && has(trace, "pid-unverified") &&
          has(trace, "\"state\":\"deleted\""),
          "trace signal_withheld, avec la raison et l'état demandé");
    const Run r = manager(inst, manager_log, "kill", tag + "nobody");
    check(r.code != 0 && has(r.text, "agent inconnu"), "agent inconnu : code de sortie non nul");
}

// -- 2. Serveur de contrôle de l'esclave -------------------------------------------

static void test_control()
{
    {
        Proc agent;
        enroll("c-ok", agent, SLAVE_IP, agent.start());
        check(control("SUSPEND " + std::to_string(agent.pid)) == "OK" && agent.receives("s"),
              "SUSPEND, pid confirmé : signal reçu");
        check(control("WAKE " + std::to_string(agent.pid)) == "OK" && agent.receives("sw"),
              "WAKE, pid confirmé : signal reçu");
        check(control("KILL " + std::to_string(agent.pid)) == "OK" && agent.ended() == 42,
              "KILL, pid confirmé : l'agent s'arrête");
    }
    for (const std::string command : {"KILL", "SUSPEND", "WAKE"}) {
        Proc other;
        enroll("c-reused", other, SLAVE_IP, other.start() + 1);
        const std::string r = control(command + " " + std::to_string(other.pid));
        check(r == "ERROR pid-reused" && other.untouched(), command + ", pid repris : " + r + ", aucun signal");
        check(withdrawn("c-reused"), "agent retiré de l'AMS et du DF du master");
    }
    for (const std::string command : {"KILL", "SUSPEND"}) {
        Proc other;
        enroll("c-unknown", other, SLAVE_IP, 0);
        const std::string r = control(command + " " + std::to_string(other.pid));
        check(r == "ERROR pid-unverified" && other.untouched(),
              command + ", pid non vérifiable : " + r + ", aucun signal");
        check(withdrawn("c-unknown"), "agent retiré de l'AMS et du DF du master");
    }
    {
        Proc plain(false);
        enroll("c-plain", plain, SLAVE_IP, plain.start());
        const std::string r = control("SUSPEND " + std::to_string(plain.pid));
        check(r == "ERROR not-listening" && plain.untouched() && enrolled("c-plain"),
              "SUSPEND, processus qui n'attend pas le signal : " + r + ", inscription gardée");
    }
    {   // un pid que l'AMS ne connaît pas sur cette machine n'est jamais signalé
        Proc stranger, elsewhere;
        std::string r = control("KILL " + std::to_string(stranger.pid));
        check(r == "ERROR not-registered" && stranger.untouched(),
              "KILL d'un processus qui n'est pas un agent inscrit : " + r + ", aucun signal");
        enroll("c-elsewhere", elsewhere, MASTER_IP, elsewhere.start());
        r = control("KILL " + std::to_string(elsewhere.pid));
        check(r == "ERROR not-registered" && elsewhere.untouched() && enrolled("c-elsewhere"),
              "KILL d'un agent inscrit depuis une autre machine : " + r);
        ams("DEREGISTER c-elsewhere");
        df("DEREGISTER c-elsewhere");
        check(control("KILL 0") == "ERROR" && control("STOP 1") == "ERROR", "commande invalide : ERROR");
    }
}

int main()
{
    std::cout << "=== test_agent_signals ===\n";
    ::alarm(110);   // jamais de test bloqué
    char dir_template[] = "/tmp/gagent_signals_XXXXXX";
    const char* made = ::mkdtemp(dir_template);
    if (!made) { std::cout << "mkdtemp a échoué\n"; return 1; }
    const std::string dir = made;
    const std::string inst = "ts" + std::to_string(::getpid());
    g_port = free_ports();

    const pid_t master = start_platform(inst + "m", {"--master", "--ip", MASTER_IP,
                                                     "--port", std::to_string(g_port)});
    check(wait_for([&] { return ams("LIST").rfind("OK", 0) == 0 && df("SEARCH *").rfind("OK", 0) == 0; }),
          "master prêt");
    const pid_t slave = start_platform(inst + "s", {"--slave", MASTER_IP + ":" + std::to_string(g_port),
                                                    "--ip", SLAVE_IP,
                                                    "--control-port", std::to_string(g_port + 2)},
                                       dir + "/slave.jsonl");
    check(wait_for([&] { return ams("LIST_SLAVES").rfind("OK 1", 0) == 0; }) &&
          wait_for([&] { return control("STOP 1") == "ERROR"; }), "esclave prêt");

    std::cout << "\n--- 1. agentmanager, agent de sa machine ---\n";
    test_manager(inst + "m", MASTER_IP, "m-", dir + "/manager.jsonl", dir + "/manager.jsonl");

    std::cout << "\n--- 2. Serveur de contrôle de l'esclave ---\n";
    test_control();

    std::cout << "\n--- 3. agentmanager, agent d'un esclave ---\n";
    test_manager(inst + "m", SLAVE_IP, "r-", dir + "/manager.jsonl", dir + "/slave.jsonl");

    stop_process(slave);
    stop_process(master);
    for (const char* f : {"/manager.jsonl", "/slave.jsonl"}) ::unlink((dir + f).c_str());
    ::rmdir(dir.c_str());
    ::unlink(("/tmp/gagent_" + inst + "m.cfg").c_str());
    ::unlink(("/tmp/gagent_" + inst + "s.cfg").c_str());

    std::cout << "\n=== " << g_ok << " OK, " << g_fail << " FAIL ===\n";
    return g_fail == 0 ? 0 : 1;
}
