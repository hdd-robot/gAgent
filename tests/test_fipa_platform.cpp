/*
 * test_fipa_platform.cpp - DF et AMS par messages FIPA, sur une vraie plateforme
 *
 * Lance agentplatform --fipa (GAGENT_PLATFORM_BIN, fixé par CMake) sous une
 * instance privée, puis un agent "alice" dans son propre processus. Alice
 * parle aux agents df et ams par messages ACL (ZeroMQ) et rapporte chaque
 * issue par un tube ; ce test, lui, parle le protocole texte (DFClient,
 * AMSClient) et vérifie que les deux portes donnent sur le même annuaire :
 *
 *   1. df et ams sont lancés et inscrits à l'AMS ;
 *   2. un service inscrit par FIPA est trouvé par DFClient, avec ses propriétés ;
 *   3. un service inscrit par DFClient est trouvé par une recherche FIPA ;
 *   4. already-registered, nom global nom@plateforme, get-description ;
 *   5. abonnement : prévenu d'un service inscrit par le protocole texte ;
 *   6. modify de l'état par l'AMS : alice est réellement suspendue (signal),
 *      puis réveillée ;
 *   7. alice tuée : son inscription FIPA part avec son processus ;
 *   8. plateforme arrêtée : plus d'agent df ni ams, plus de socket.
 */

#include <gagent/core/Agent.hpp>
#include <gagent/core/Behaviour.hpp>
#include <gagent/fipa/Client.hpp>
#include <gagent/platform/AMSClient.hpp>
#include <gagent/platform/DFClient.hpp>
#include <gagent/platform/PlatformConfig.hpp>

#include <chrono>
#include <csignal>
#include <cstdio>
#include <functional>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace gagent;
using namespace gagent::platform;
using namespace std::chrono_literals;

static int g_ok = 0, g_fail = 0;
static void check(bool cond, const std::string& label)
{
    std::cout << "  [" << (cond ? "OK  " : "FAIL") << "] " << label << "\n";
    cond ? g_ok++ : g_fail++;
}
static bool wait_for(const std::function<bool()>& cond, int timeout_ms = 5000)
{
    for (int waited = 0; waited < timeout_ms; waited += 20) {
        if (cond()) return true;
        std::this_thread::sleep_for(20ms);
    }
    return cond();
}

// -- Processus -------------------------------------------------------------------

static pid_t start_platform(const std::string& instance)
{
    std::cout.flush();
    const pid_t p = ::fork();
    if (p != 0) return p;
    ::setenv("GAGENT_INSTANCE", instance.c_str(), 1);
    if (!std::freopen("/dev/null", "r", stdin) || !std::freopen("/dev/null", "w", stdout)) ::_exit(126);
    char a0[] = "agentplatform", a1[] = "--fipa";
    char* argv[] = {a0, a1, nullptr};
    ::execv(GAGENT_PLATFORM_BIN, argv);
    ::_exit(127);
}
static void stop_process(pid_t p, int sig = SIGTERM)
{
    if (p <= 0) return;
    ::kill(p, sig);
    if (!wait_for([&] { return ::waitpid(p, nullptr, WNOHANG) != 0; }, 8000)) {
        ::kill(p, SIGKILL);
        ::waitpid(p, nullptr, 0);
    }
}

// -- Le tube : ce qu'alice rapporte ----------------------------------------------------

static int g_report = -1;   // côté écriture, dans le processus d'alice
static void report(const std::string& line)
{
    const std::string out = line + "\n";
    ssize_t r = ::write(g_report, out.c_str(), out.size());
    (void)r;
}

struct Reports {
    int fd = -1;
    std::string pending;
    std::vector<std::string> lines;

    void drain(int timeout_ms) {
        struct pollfd p{fd, POLLIN, 0};
        while (::poll(&p, 1, timeout_ms) > 0 && (p.revents & POLLIN)) {
            char buf[1024];
            const ssize_t n = ::read(fd, buf, sizeof(buf));
            if (n <= 0) return;
            pending.append(buf, static_cast<std::size_t>(n));
            for (std::size_t nl; (nl = pending.find('\n')) != std::string::npos; pending.erase(0, nl + 1))
                lines.push_back(pending.substr(0, nl));
            timeout_ms = 0;
        }
    }
    /** La valeur de la ligne "clé=valeur", attendue au plus timeout_ms ; "" sinon. */
    std::string value(const std::string& key, int timeout_ms = 8000) {
        for (int waited = 0; ; waited += 20) {
            drain(20);
            for (const auto& l : lines)
                if (l.compare(0, key.size() + 1, key + "=") == 0) return l.substr(key.size() + 1);
            if (waited >= timeout_ms) return "";
        }
    }
    int beats() {
        int n = 0;
        for (const auto& l : lines) n += l == "beat";
        return n;
    }
};

// -- Alice ---------------------------------------------------------------------------

static std::string outcome(const fipa::Error& e) { return e ? e.toString() : "ok"; }

struct Beat : Behaviour {
    using Behaviour::Behaviour;
    void action() override { report("beat"); block(50ms); }
    bool done() override { return false; }
};

class Alice : public Agent {
public:
    Alice() { setAgentName("alice"); }

    void setup() override {
        addBehaviour(new Beat(this));
        fipa::FipaDF df(this, "alice");
        df.registerAgent(
            fipa::DfAgentDescription::of("alice")
                .skill("aller-vers", {{"effet", "(pres ?x)"}, {"vitesse", "3"}})
                .skill("saisir")
                .language("fipa-sl").language("kif").ontology("logistique"),
            [this](const fipa::DfResult& r) { report("register=" + outcome(r.error)); afterRegister(); });
    }

private:
    void afterRegister() {
        fipa::FipaDF df(this, "alice");
        df.registerAgent(fipa::DfAgentDescription::of("alice"),
                         [](const fipa::DfResult& r) { report("again=" + outcome(r.error)); });
        fipa::DfAgentDescription lift;
        lift.skill("soulever", {{"charge", "40"}});
        df.search(lift, [](const fipa::DfResult& r) {
            std::string found = outcome(r.error);
            for (const auto& a : r.agents) found += " " + a.name.name;
            report("search-text=" + found);
        });
        fipa::DfAgentDescription me;
        me.skill("aller-vers", {{"vitesse", "3"}});
        me.languages = {"kif", "fipa-sl"};
        df.search(me, [](const fipa::DfResult& r) {
            std::string found = outcome(r.error);
            for (const auto& a : r.agents) found += " " + a.name.name + " " + std::to_string(a.services.size());
            report("search-self=" + found);
        });
        fipa::DfAgentDescription push;
        push.skill("pousser");
        df.subscribe(push, [this](const std::vector<fipa::DfAgentDescription>& agents) {
            for (const auto& a : agents) report("notify=" + a.name.name + " " + std::to_string(a.services.size()));
            // Le signal du test : alice demande à l'AMS de la suspendre.
            if (!asked_) {
                asked_ = true;
                fipa::FipaAMS(this, "alice").setState("alice", "suspended",
                    [](const fipa::AmsResult& r) { report("suspend=" + outcome(r.error)); });
            }
        });
        fipa::FipaAMS ams(this, "alice");
        fipa::AmsAgentDescription who;
        who.name = AgentIdentifier("alice");
        ams.search(who, [](const fipa::AmsResult& r) {
            std::string found = outcome(r.error);
            for (const auto& a : r.agents) found += " " + a.name.name + " " + a.state;
            report("ams-search=" + found);
        });
        ams.getDescription([](const fipa::AmsResult& r) {
            report("platform=" + (r.platform ? r.platform->name + " " + std::to_string(r.platform->services.size())
                                             : outcome(r.error)));
        });
        ams.setState("df", "suspended",
                     [](const fipa::AmsResult& r) { report("suspend-df=" + outcome(r.error)); });
        // En dernier : les demandes précédentes sont parties.
        ams.setState("alice", "transit",
                     [](const fipa::AmsResult& r) { report("transit=" + outcome(r.error)); report("ready=1"); });
    }

    bool asked_ = false;
};

// -- Test ----------------------------------------------------------------------------

int main()
{
    std::cout << "=== test_fipa_platform ===\n";
    ::alarm(100);   // jamais de test bloqué
    const std::string inst = "tf" + std::to_string(::getpid());
    ::setenv("GAGENT_INSTANCE", inst.c_str(), 1);
    const int me = static_cast<int>(::getpid());

    const pid_t platform = start_platform(inst);
    AMSClient ams;
    DFClient  df;

    std::cout << "\n--- 1. Agents d'accueil ---\n";
    check(wait_for([&] { return ams.lookup("df") && ams.lookup("ams"); }, 10000),
          "agentplatform --fipa : df et ams sont inscrits à l'AMS");
    const auto df_agent = ams.lookup("df"), ams_agent = ams.lookup("ams");
    if (!df_agent || !ams_agent) {
        stop_process(platform);
        std::cout << "\n=== " << g_ok << " OK, " << g_fail << " FAIL ===\n";
        return 1;
    }

    // Par le protocole texte, avant qu'alice cherche.
    ServiceInfo lift;
    lift.agentName = "texty"; lift.type = "skill"; lift.serviceName = "soulever";
    lift.language = "pddl"; lift.properties = {{"charge", "40"}};
    ams.registerAgent("texty", me, "/texty");
    check(df.registerService(lift), "un service inscrit par le protocole texte");

    int fds[2];
    if (::pipe(fds) != 0) return 1;
    g_report = fds[1];
    Alice alice;
    std::cout.flush();
    alice.init();          // processus d'alice
    ::close(fds[1]);
    Reports reports;
    reports.fd = fds[0];

    std::cout << "\n--- 2 à 4. Les deux portes, un seul annuaire ---\n";
    check(reports.value("register") == "ok", "alice s'inscrit au DF par un message FIPA");
    check(!reports.value("ready").empty(), "alice a reçu toutes ses réponses");
    auto rows = df.search("skill");
    bool found = false;
    for (const auto& r : rows)
        found = found || (r.agentName == "alice" && r.serviceName == "aller-vers" &&
                          r.properties.count("effet") && r.properties.at("effet") == "(pres ?x)");
    check(found, "DFClient trouve sa compétence et ses propriétés");
    check(df.searchByProperties("skill", {{"vitesse", "3"}}).size() == 1, "et la cherche par propriété");
    check(reports.value("search-text") == "ok texty@" + inst,
          "une recherche FIPA trouve le service du protocole texte");
    check(reports.value("search-self") == "ok alice@" + inst + " 2",
          "une recherche FIPA rend alice, nom@plateforme, avec ses deux compétences");
    check(reports.value("again") == "already-registered", "second register : already-registered");
    check(reports.value("ams-search") == "ok alice@" + inst + " active", "AMS : search rend alice active");
    check(reports.value("platform") == inst + " 1", "AMS : get-description rend le nom de la plateforme");
    check(reports.value("suspend-df") == "unauthorised", "AMS : alice ne suspend pas un autre agent");
    check(reports.value("transit") == "(unrecognised-parameter-value ams-agent-description state)",
          "AMS : transit refusé");

    std::cout << "\n--- 5. Abonnement ---\n";
    ServiceInfo push;
    push.agentName = "texty"; push.type = "skill"; push.serviceName = "pousser";
    df.registerService(push);
    check(reports.value("notify") == "texty@" + inst + " 2",
          "abonnée prévenue d'un service inscrit par le protocole texte");

    std::cout << "\n--- 6. État changé par l'AMS ---\n";
    check(wait_for([&] { auto a = ams.lookup("alice"); return a && a->state == "suspended"; }),
          "modify :state suspended : l'AMS note suspended");
    std::this_thread::sleep_for(200ms);
    reports.drain(0);
    const int before = reports.beats();
    std::this_thread::sleep_for(400ms);
    reports.drain(0);
    check(before > 0 && reports.beats() == before, "alice est réellement suspendue : plus aucun pas");
    union sigval value;
    value.sival_int = 0;
    ::sigqueue(alice.chldpid, SIG_AGENT_WAKE, value);
    check(wait_for([&] { auto a = ams.lookup("alice"); return a && a->state == "active"; }), "réveillée : active");
    check(reports.value("suspend") == "ok", "et la réponse à son modify lui arrive");
    std::this_thread::sleep_for(300ms);
    reports.drain(0);
    check(reports.beats() > before, "alice repart");

    std::cout << "\n--- 7. Agent mort ---\n";
    ::kill(alice.chldpid, SIGKILL);
    ::waitpid(alice.chldpid, nullptr, 0);
    check(wait_for([&] {
              for (const auto& r : df.search("*")) if (r.agentName == "alice") return false;
              return true;
          }), "alice tuée : son inscription FIPA part avec son processus");

    // Tuée, elle n'a pas pu retirer sa file de messages.
    ::unlink(("/tmp/acl." + inst + ".alice").c_str());

    std::cout << "\n--- 8. Arrêt ---\n";
    df.deregisterAgent("texty");
    ams.deregisterAgent("texty");
    stop_process(platform);
    check(wait_for([&] { return ::kill(df_agent->pid, 0) != 0 && ::kill(ams_agent->pid, 0) != 0; }),
          "plateforme arrêtée : plus d'agent df ni ams");
    check(::access(PlatformConfig::ams_socket_path().c_str(), F_OK) != 0 &&
          ::access(PlatformConfig::df_socket_path().c_str(), F_OK) != 0, "ni de socket");
    ::close(fds[0]);

    std::cout << "\n=== " << g_ok << " OK, " << g_fail << " FAIL ===\n";
    return g_fail == 0 ? 0 : 1;
}
