/*
 * test_platform_watch.cpp - Propriétés du DF, abonnements à l'AMS et au DF
 *
 * Lance ses propres plateformes (GAGENT_PLATFORM_BIN) sous des instances
 * privées. Un agent de ce processus porte les behaviours de surveillance.
 *   1. propriétés : recherche, caractères quelconques, mise à jour
 *   2. événements du DF : présent, ajouté, modifié, retiré, expiré, dans l'ordre
 *   3. événements de l'AMS : né, suspendu, parti ; vrai agent suspendu, réveillé
 *   4. processus tué, pas encore récupéré par son parent : prévenu en moins d'une
 *      seconde, et le DF ne rend plus ses services
 *   5. plateforme arrêtée puis relancée : "reset", puis l'état présent
 *   6. cluster : mort d'un agent sur un esclave, retrait d'un esclave
 */

#include <algorithm>
#include <atomic>
#include <stdexcept>
#include <gagent/core/Agent.hpp>
#include <gagent/core/Executor.hpp>
#include <gagent/messaging/MockTransport.hpp>
#include <gagent/platform/PlatformWatch.hpp>
#include <gagent/utils/CvWait.hpp>

#include <arpa/inet.h>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <mutex>
#include <sstream>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace gagent;
using namespace gagent::platform;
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

/** Suite d'événements, remplie par l'agent, attendue par le test. */
class Journal {
public:
    void add(const std::string& e) {
        std::lock_guard<std::mutex> lk(m_);
        all_.push_back(e);
        cv_.notify_all();
    }
    /** Attend <e> après les événements déjà consommés, et consomme jusqu'à lui. */
    bool next(const std::string& e, int timeout_ms = 5000) {
        std::unique_lock<std::mutex> lk(m_);
        std::size_t i = pos_;
        const bool found = gagent::detail::cvWaitFor(cv_, lk, std::chrono::milliseconds(timeout_ms), [&] {
            for (; i < all_.size(); ++i) if (all_[i] == e) return true;
            return false;
        });
        if (found) pos_ = i + 1;
        else { std::cout << "    attendu '" << e << "', reçu :"; for (auto& x : all_) std::cout << " [" << x << "]"; std::cout << "\n"; }
        return found;
    }
    int count(const std::string& e) {
        std::lock_guard<std::mutex> lk(m_);
        int n = 0;
        for (auto& x : all_) n += x == e;
        return n;
    }
private:
    std::mutex m_;
    std::condition_variable cv_;
    std::vector<std::string> all_;
    std::size_t pos_ = 0;
};

struct WatchAgents : AMSWatchBehaviour {
    Journal& j;
    WatchAgents(Agent* a, Journal& x) : AMSWatchBehaviour(a), j(x) {}
    void onAgentEvent(const AgentEvent& e) override {
        j.add(e.kind + (e.kind == "reset" ? "" : " " + e.agent.name + " " + e.agent.state));
        if (!e.reason.empty()) j.add("reason " + e.agent.name + " " + e.reason);
    }
};
struct WatchSkills : DFWatchBehaviour {
    Journal& j;
    WatchSkills(Agent* a, Journal& x) : DFWatchBehaviour(a, "skill"), j(x) {}
    void onServiceEvent(const ServiceEvent& e) override {
        std::string s = e.kind;
        if (e.kind != "reset") s += " " + e.service.serviceName;
        auto it = e.service.properties.find("v");
        if (it != e.service.properties.end()) s += " v=" + it->second;
        j.add(s);
    }
};

struct Node : Agent {
    std::function<void(Agent*)> s;
    Node(const std::string& name, std::function<void(Agent*)> f) : s(std::move(f)) { setAgentName(name); }
    void setup() override { s(this); }
};
struct Idle : Behaviour {
    using Behaviour::Behaviour;
    void action() override { block(); }
    bool done() override { return false; }
};

// -- Processus -------------------------------------------------------------------

static pid_t start_platform(const std::string& instance, std::vector<std::string> args = {})
{
    std::cout.flush();
    const pid_t p = ::fork();
    if (p != 0) return p;
    ::setenv("GAGENT_INSTANCE", instance.c_str(), 1);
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
/** Processus qui attend un signal ; meurt avec le test. */
static pid_t sleeper(const std::function<void()>& before = nullptr)
{
    const pid_t p = ::fork();
    if (p != 0) return p;
    if (before) before();
    ::alarm(60);
    for (;;) ::pause();
}

/** Unification réduite à ce test : mot à mot, "?x" accepte tout. */
static bool unifies(const std::string& a, const std::string& b)
{
    std::istringstream x(a), y(b);
    std::string u, v;
    for (;;) {
        const bool more = bool(x >> u), same = bool(y >> v);
        if (!more || !same) return more == same;
        if (u != v && u[0] != '?' && v[0] != '?') return false;
    }
}

// -- 1 à 5 -------------------------------------------------------------------------

static void test_local()
{
    const std::string inst = "tw" + std::to_string(::getpid());
    ::setenv("GAGENT_INSTANCE", inst.c_str(), 1);
    pid_t platform = start_platform(inst);
    AMSClient ams;
    DFClient  df;
    check(wait_for([&] { return ams.registerAgent("early", int(::getpid()), "/early"); }), "plateforme prête");

    // Processus créés avant les threads de ce test.
    Node real("real", [](Agent* a) {
        a->languages().add("pddl");
        a->languages().add("scheme");
        a->addBehaviour(new Idle(a));
    });
    real.init();
    check(wait_for([&] { return ams.lookup("real").has_value(); }), "agent réel enregistré");
    const pid_t victim = sleeper([] {
        AMSClient().registerAgent("victim", int(::getpid()), "/victim");
        ServiceInfo s; s.agentName = "victim"; s.type = "skill"; s.serviceName = "victim-skill";
        DFClient().registerService(s);
    });
    check(wait_for([&] { return df.search("skill").size() == 1; }), "victime enregistrée");

    Journal agents, skills;
    Node watcher("watcher", [&](Agent* a) {
        a->addBehaviour(new WatchAgents(a, agents));
        a->addBehaviour(new WatchSkills(a, skills));
    });
    watcher.setTransport(std::make_shared<messaging::MockTransport>(std::make_shared<messaging::MockBus>()));
    RealExecutor ex;
    ex.add(watcher);
    watcher.setup();
    std::thread loop([&] { ex.run(); });

    std::cout << "\n--- 1-2. Propriétés et événements du DF ---\n";
    check(skills.next("present victim-skill"), "l'état présent est livré à l'abonnement");
    ServiceInfo s;
    s.agentName = "early"; s.type = "skill"; s.serviceName = "go-near";
    s.properties = {{"v", "1"}, {"effect", "(near ?r apple-1) & 100 % = \"été\"\n"}, {"vide", ""}};
    check(df.registerService(s), "service enregistré avec propriétés");
    check(skills.next("added go-near v=1"), "abonné prévenu de l'ajout");
    auto r = df.searchByProperties("skill", {{"effect", s.properties["effect"]}});
    check(r.size() == 1 && r[0].properties == s.properties && r[0].serviceName == "go-near",
          "retrouvé par une propriété, caractères spéciaux intacts");
    check(df.searchByProperties("*", {{"v", "1"}, {"vide", ""}}).size() == 1, "deux filtres, tout type");
    check(df.searchByProperties("skill", {{"v", "2"}}).empty() &&
          df.searchByProperties("skill", {{"absente", ""}}).empty() &&
          df.searchByProperties("autre", {{"v", "1"}}).empty(), "valeur, clé ou type différents : rien");
    s.properties["v"] = "2";
    df.registerService(s);
    check(skills.next("updated go-near v=2"), "propriété changée : événement updated");
    df.registerService(s);
    check(df.search("skill").size() == 2, "réenregistré : pas de doublon");
    df.registerService("early", "autre", "hors-sujet");
    check(df.deregisterService("early", "skill", "go-near") &&
          !df.deregisterService("early", "skill", "go-near"), "un seul service retiré");
    check(skills.next("removed go-near v=2"), "abonné prévenu du retrait, après l'ajout");
    check(skills.count("updated go-near v=2") == 1 && skills.count("added hors-sujet") == 0,
          "ni événement pour un renouvellement, ni pour un autre type");

    // Deux agents, deux domaines ; l'unification appartient à l'application.
    ServiceInfo near, paint;
    near.agentName  = "mover";   near.type  = "action"; near.serviceName  = "go";
    near.properties = {{"effect", "(near ?r ?obj)"}};
    paint.agentName = "painter"; paint.type = "action"; paint.serviceName = "paint";
    paint.properties = {{"effect", "(painted ?obj)"}};
    df.registerService(near); df.registerService(paint);
    auto gives = [](const std::string& goal) {
        return [goal](const ServiceInfo& i) {
            auto e = i.properties.find("effect");
            return e != i.properties.end() && unifies(e->second, goal);
        };
    };
    r = df.searchIf("action", gives("(near ?r apple-1)"));
    check(r.size() == 1 && r[0].agentName == "mover", "recherche par effet : l'agent qui a l'action");
    check(df.searchIf("*", gives("(painted wall)")).size() == 1 &&
          df.searchIf("action", gives("(opened door)")).empty(), "autre effet, effet que personne n'a");

    check(wait_for([&] { return df.commonLanguage("real", {"scheme"}).has_value(); }),
          "langues d'un vrai agent annoncées au DF");
    check(df.commonLanguage("real", {"fipa-sl", "scheme", "pddl"}) == std::optional<std::string>("scheme") &&
          !df.commonLanguage("real", {"fipa-sl"}) && !df.commonLanguage("early", {"pddl"}),
          "langue commune : dans l'ordre des préférences, sinon aucune");

    ServiceInfo t; t.agentName = "early"; t.type = "skill"; t.serviceName = "court";
    df.registerService(t, 300);
    check(skills.next("added court") && skills.next("removed court", 2000) && df.search("skill").size() == 1,
          "durée de vie de 300 ms : service expiré, abonné prévenu");

    std::cout << "\n--- 3. Événements de l'AMS ---\n";
    check(agents.next("present early active") && agents.next("present real active"), "état présent");
    ams.registerAgent("bob", int(::getpid()), "/bob");
    check(agents.next("born bob active"), "né");
    ams.setState("bob", "suspended");
    ams.setState("bob", "suspended");
    check(agents.next("state bob suspended"), "suspendu");
    ams.deregisterAgent("bob");
    check(agents.next("gone bob suspended"), "désenregistré");
    check(agents.count("state bob suspended") == 1, "même état répété : un seul événement");
    real.doSuspend();
    check(agents.next("state real suspended"), "doSuspend() d'un vrai agent est annoncé");
    real.doWake();
    check(agents.next("state real active"), "doWake() aussi");
    real.doDelete();
    check(agents.next("gone real active"), "fin normale d'un vrai agent");
    check(wait_for([&] { return !df.commonLanguage("real", {"pddl"}); }), "ses langues partent avec lui");

    std::cout << "\n--- 4. Processus tué ---\n";
    const auto t0 = Steady::now();
    ::kill(victim, SIGKILL);   // pas de waitpid : il reste à l'état zombie
    const bool told = agents.next("dead victim active");
    const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(Steady::now() - t0).count();
    check(told && took < 1000, "abonné prévenu en " + std::to_string(took) + " ms (< 1 s)");
    check(df.search("skill").empty(), "le DF ne rend plus ses services");
    check(skills.next("removed victim-skill"), "et ses abonnés le savent");
    ::waitpid(victim, nullptr, 0);

    std::cout << "\n--- 4 bis. Agent arrêté par une exception ---\n";
    {
        // L'agent tourne dans un thread de ce processus, qui reste en vie :
        // seul son propre départ peut le retirer de l'AMS et du DF.
        struct Faulty : Behaviour {
            std::atomic<bool>& fail;
            Faulty(Agent* a, std::atomic<bool>& f) : Behaviour(a), fail(f) {}
            void action() override {
                if (fail) throw std::runtime_error("capteur perdu");
                block(std::chrono::milliseconds(20));
            }
            bool done() override { return false; }
        };
        std::atomic<bool> fail{false};
        Node faulty("faulty", [&](Agent* a) {
            a->mailbox("faulty");   // file ZeroMQ : l'agent est inscrit à l'AMS
            a->addBehaviour(new Faulty(a, fail));
        });
        RealExecutor ex2;
        ex2.add(faulty);
        faulty.setup();
        std::thread loop2([&] { ex2.run(); });
        check(agents.next("born faulty active"), "agent d'un exécuteur inscrit à l'AMS");
        ServiceInfo fs;
        fs.agentName = "faulty"; fs.type = "skill"; fs.serviceName = "faulty-skill";
        check(df.registerService(fs) && skills.next("added faulty-skill"), "sa compétence est au DF");
        fail = true;
        check(agents.next("dead faulty active"), "exception dans un behaviour : l'AMS annonce sa mort");
        check(wait_for([&] { return agents.count("reason faulty capteur perdu") == 1; }),
              "avec la raison de l'arrêt");
        check(skills.next("removed faulty-skill"), "le DF retire sa compétence, ses abonnés le savent");
        auto still = df.search("skill");
        check(std::none_of(still.begin(), still.end(), [](const ServiceInfo& x) { return x.agentName == "faulty"; })
                  && !ams.lookup("faulty"),
              "ni le DF ni l'AMS ne le rendent plus");
        loop2.join();
        faulty.stopMailboxes();
    }

    std::cout << "\n--- 5. Plateforme relancée ---\n";
    stop_process(platform);
    check(agents.next("reset") && skills.next("reset"), "plateforme perdue : reset");
    platform = start_platform(inst);
    check(wait_for([&] { return ams.registerAgent("after", int(::getpid()), "/after"); }), "relancée");
    check(wait_for([&] { return agents.count("born after active") + agents.count("present after active") == 1; }),
          "réabonné tout seul");
    check(agents.count("reset") == 1, "un seul reset");

    ex.stop();
    loop.join();
    watcher.stopMailboxes();
    stop_process(platform);
    ::waitpid(real.chldpid, nullptr, WNOHANG);
}

// -- 6. Cluster --------------------------------------------------------------------

static std::string tcp(int port, const std::string& cmd, const char* ip = "127.0.0.1")
{
    int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    struct sockaddr_in a{};
    a.sin_family = AF_INET; a.sin_port = htons(uint16_t(port));
    ::inet_pton(AF_INET, ip, &a.sin_addr);
    struct timeval tv { 2, 0 };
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
    for (int p = 21000 + int(::getpid()) % 20000; p < 60000; p += 3) {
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

static void test_cluster()
{
    std::cout << "\n--- 6. Cluster (master et esclave sur cette machine) ---\n";
    const int port = free_ports();
    const std::string inst = "tc" + std::to_string(::getpid());
    const std::string slave_ip = "127.0.0.3";
    const char* const master_ip = "127.0.0.2";
    // Avec --ip, le master n'écoute que sur cette adresse : tout passe par elle.
    auto tcp = [&](int p, const std::string& cmd) { return ::tcp(p, cmd, master_ip); };
    const pid_t master = start_platform(inst + "m", {"--master", "--ip", "127.0.0.2",
                                                     "--port", std::to_string(port)});
    check(wait_for([&] { return tcp(port, "LIST").rfind("OK", 0) == 0 &&
                                tcp(port + 1, "SEARCH *").rfind("OK", 0) == 0; }), "master prêt");
    const pid_t slave = start_platform(inst + "s", {"--slave", std::string(master_ip) + ":" + std::to_string(port),
                                                    "--ip", slave_ip,
                                                    "--control-port", std::to_string(port + 2)});
    check(wait_for([&] { return tcp(port, "LIST_SLAVES").rfind("OK 1", 0) == 0; }), "esclave connecté");
    check(::tcp(port, "LIST").empty() && ::tcp(port + 1, "SEARCH *").empty(),
          "--ip : l'AMS et le DF du master n'écoutent que sur cette adresse");
    check(tcp(port, "LIST_SLAVES").find(slave_ip) != std::string::npos,
          "le master voit l'esclave sous l'adresse de son --ip");
    auto control_open = [&](const char* ip) {
        int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        struct sockaddr_in a{};
        a.sin_family = AF_INET; a.sin_port = htons(uint16_t(port + 2));
        ::inet_pton(AF_INET, ip, &a.sin_addr);
        const bool ok = ::connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof(a)) == 0;
        ::close(fd);
        return ok;
    };
    check(wait_for([&] { return control_open(slave_ip.c_str()); }) && !control_open("127.0.0.1"),
          "--ip : le serveur de contrôle de l'esclave n'écoute que sur cette adresse");

    auto enroll = [&](const std::string& name, int pid) {
        tcp(port, "REGISTER " + name + " " + std::to_string(pid) + " tcp://x " + slave_ip);
        tcp(port + 1, "REGISTER " + name + " " + std::to_string(pid) + " skill s-" + name +
                      " - - - - " + slave_ip);
    };
    const pid_t mortal = sleeper(), survivor = sleeper();
    enroll("mortal", int(mortal));
    enroll("survivor", int(survivor));
    check(tcp(port, "LIST").rfind("OK 2", 0) == 0 && tcp(port + 1, "SEARCH skill").rfind("OK 2", 0) == 0,
          "deux agents de l'esclave enregistrés (ancien format du DF accepté)");
    ::kill(mortal, SIGKILL);
    ::waitpid(mortal, nullptr, 0);
    check(wait_for([&] { return tcp(port, "LOOKUP mortal").rfind("ERROR", 0) == 0; }, 3000),
          "mort sur l'esclave : retiré de l'AMS du master");
    const std::string left = tcp(port + 1, "SEARCH skill");
    check(left.rfind("OK 1", 0) == 0 && left.find("survivor") != std::string::npos,
          "et de son DF ; l'autre agent reste");
    stop_process(slave);
    check(wait_for([&] { return tcp(port, "LIST").rfind("OK 0", 0) == 0 &&
                                tcp(port + 1, "SEARCH *").rfind("OK 0", 0) == 0; }, 3000),
          "esclave retiré : AMS et DF vidés de ses agents");
    ::kill(survivor, SIGKILL);
    ::waitpid(survivor, nullptr, 0);
    stop_process(master);
    ::unlink(("/tmp/gagent_" + inst + "m.cfg").c_str());
    ::unlink(("/tmp/gagent_" + inst + "s.cfg").c_str());

    // Sans --ip : toutes les interfaces, comme avant.
    const int port2 = free_ports();
    const pid_t open_master = start_platform(inst + "o", {"--master", "--port", std::to_string(port2)});
    check(wait_for([&] { return ::tcp(port2, "LIST").rfind("OK", 0) == 0 &&
                                ::tcp(port2, "LIST", master_ip).rfind("OK", 0) == 0; }),
          "sans --ip : le master écoute sur toutes les interfaces");
    stop_process(open_master);
    ::unlink(("/tmp/gagent_" + inst + "o.cfg").c_str());

    // --ip avec une adresse qui n'est pas à cette machine (adresse publique
    // derrière un NAT, hôte d'un conteneur) : avertissement, et écoute sur
    // toutes les interfaces plutôt que pas du tout.
    const int port3 = free_ports();
    const pid_t nat_master = start_platform(inst + "n", {"--master", "--ip", "192.0.2.1",
                                                         "--port", std::to_string(port3)});
    check(wait_for([&] { return ::tcp(port3, "LIST").rfind("OK", 0) == 0 &&
                                ::tcp(port3 + 1, "SEARCH *").rfind("OK", 0) == 0; }),
          "--ip d'une autre machine : l'AMS et le DF écoutent sur toutes les interfaces");
    stop_process(nat_master);
    ::unlink(("/tmp/gagent_" + inst + "n.cfg").c_str());
}

int main()
{
    std::cout << "=== test_platform_watch ===\n";
    ::alarm(55);   // jamais de test bloqué
    test_cluster();   // d'abord : ne crée aucun thread
    test_local();
    std::cout << "\n=== " << g_ok << " OK, " << g_fail << " FAIL ===\n";
    return g_fail == 0 ? 0 : 1;
}
