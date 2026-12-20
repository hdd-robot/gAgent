/*
 * test_brokering_platform.cpp - Brokering et Recruiting sur une vraie plateforme
 *
 * Lance agentplatform --fipa (GAGENT_PLATFORM_BIN, fixé par CMake) sous une
 * instance privée, puis trois agents, chacun dans son processus :
 *
 *   w1        sait "porte" : inscrit au DF par un message FIPA, répond aux REQUEST
 *   courtier  porte les behaviours du courtier et du recruteur
 *   alice     confie "ouvre" au courtier (brokering), puis "ferme"
 *             (recruiting), puis cherche une compétence que personne n'a
 *
 * Les messages passent par ZeroMQ et par le lecteur ACL : :reply-to et
 * :X-origin font donc l'aller-retour par le texte. Chaque agent rapporte ses
 * étapes par un tube.
 */

#include <gagent/core/Agent.hpp>
#include <gagent/core/Behaviour.hpp>
#include <gagent/fipa/Client.hpp>
#include <gagent/platform/AMSClient.hpp>
#include <gagent/platform/DFClient.hpp>
#include <gagent/platform/PlatformConfig.hpp>
#include <gagent/protocols/Brokering.hpp>
#include <gagent/protocols/Recruiting.hpp>
#include <gagent/protocols/Request.hpp>

#include <algorithm>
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
using namespace gagent::protocols;
using namespace std::chrono_literals;
using P = ACLMessage::Performative;

static int g_ok = 0, g_fail = 0;
static void check(bool cond, const std::string& label)
{
    std::cout << "  [" << (cond ? "OK  " : "FAIL") << "] " << label << "\n";
    cond ? g_ok++ : g_fail++;
}
static void same(const std::string& got, const std::string& want, const std::string& label)
{
    check(got == want, label);
    if (got != want) std::cout << "    attendu '" << want << "'\n    obtenu  '" << got << "'\n";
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
static void stop_process(pid_t p)
{
    if (p <= 0) return;
    ::kill(p, SIGTERM);
    if (!wait_for([&] { return ::waitpid(p, nullptr, WNOHANG) != 0; }, 8000)) {
        ::kill(p, SIGKILL);
        ::waitpid(p, nullptr, 0);
    }
}

// -- Le tube : ce que les agents rapportent ----------------------------------------------

static int g_report = -1;   // côté écriture, dans les processus des agents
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
    std::string value(const std::string& key, int timeout_ms = 10000) {
        for (int waited = 0; ; waited += 20) {
            drain(20);
            for (const auto& l : lines)
                if (l.compare(0, key.size() + 1, key + "=") == 0) return l.substr(key.size() + 1);
            if (waited >= timeout_ms) return "";
        }
    }
};

// -- Agents ----------------------------------------------------------------------------

class W1 : public Agent {
public:
    W1() { setAgentName("w1"); }
    void setup() override {
        struct Door : RequestParticipant {
            explicit Door(Agent* a) : RequestParticipant(a, "w1") {}
            ACLMessage handleRequest(const ACLMessage& req) override {
                ACLMessage r = req.createReply(P::INFORM);
                r.setContent(req.getContent() + " fait par w1 pour " + req.getSender().name);
                return r;
            }
        };
        addBehaviour(new Door(this));
        fipa::FipaDF(this, "w1").registerAgent(
            fipa::DfAgentDescription::of("w1").skill("porte"),
            [](const fipa::DfResult& r) { report(std::string("w1-register=") + (r.ok() ? "ok" : r.error.toString())); });
    }
};

class Courtier : public Agent {
public:
    Courtier() { setAgentName("courtier"); }
    void setup() override {
        languages().add(sl::language());
        ProxyParticipant::Options o;
        o.df_timeout_ms = 5000;
        o.sub_timeout_ms = 5000;
        addBehaviour(new BrokeringParticipant(this, "courtier", o));
        addBehaviour(new RecruitingParticipant(this, "courtier", o));
        report("courtier=1");
    }
};

/** Les étapes "a | b | c | d", celles du milieu triées : la première et la dernière restent en place. */
static std::string middle_sorted(const std::string& steps)
{
    std::vector<std::string> parts;
    for (std::size_t from = 0;;) {
        const std::size_t bar = steps.find(" | ", from);
        parts.push_back(steps.substr(from, bar == std::string::npos ? bar : bar - from));
        if (bar == std::string::npos) break;
        from = bar + 3;
    }
    if (parts.size() > 3) std::sort(parts.begin() + 1, parts.end() - 1);
    std::string out;
    for (const auto& p : parts) out += (out.empty() ? "" : " | ") + p;
    return out;
}

/** Initiateur qui rapporte, sous `key`, la suite de ses étapes quand il a fini. */
template <class Base>
struct Told : Base {
    std::string key, steps;
    std::function<void()> next;
    Told(Agent* ag, sl::Node targets, ACLMessage act, std::string key_, std::function<void()> next_)
        : Base(ag, "alice", "courtier", std::move(targets), std::move(act), 8000)
        , key(std::move(key_)), next(std::move(next_)) {}

    void add(const std::string& s) { steps += (steps.empty() ? "" : " | ") + s; }
    void end() { report(key + "=" + steps); if (next) next(); }
    void handleAgree(const ACLMessage&) override { add("agree"); }
    void handleTargets(const std::vector<AgentIdentifier>& t) override {
        std::string names;
        for (const auto& a : t) names += (names.empty() ? "" : ",") + a.name;
        add("targets " + names);
    }
    void handleReply(const std::string& target, const ACLMessage& r) override {
        const auto origin = r.getUserParameter(PROXY_ORIGIN);
        add("reply " + target + " " + r.getContent() + " [de " + r.getSender().name +
            (origin ? ", origine " + *origin : "") + "]");
    }
    void handleAllReplies() override                       { add("fini"); end(); }
    void handleNoMatch(const ACLMessage& m) override        { add("no-match " + fipa::readReply(m).error.toString()); end(); }
    void handleRefuse(const ACLMessage& m) override         { add("refuse " + fipa::readReply(m).error.toString()); end(); }
    void handleNotUnderstood(const ACLMessage&) override    { add("not-understood"); end(); }
    void handleProxyFailure(const ACLMessage& m) override   { add("proxy-failure " + fipa::readReply(m).error.toString()); end(); }
    void handleTimeout() override                           { add("timeout"); end(); }
};

class Alice : public Agent {
public:
    Alice() { setAgentName("alice"); }
    void setup() override {
        auto door = [] { return registeredAgents(fipa::DfAgentDescription().skill("porte")); };
        addBehaviour(new Told<BrokeringInitiator>(this, door(), request("ouvre"), "brokering", [this, door] {
            addBehaviour(new Told<RecruitingInitiator>(this, door(), request("ferme"), "recruiting", [this] {
                addBehaviour(new Told<BrokeringInitiator>(
                    this, registeredAgents(fipa::DfAgentDescription().skill("inconnu")), request("x"),
                    "no-match", nullptr));
            }));
        }));
    }
private:
    static ACLMessage request(const std::string& content) {
        ACLMessage act(P::REQUEST);
        act.setContent(content);
        act.setProtocol("fipa-request");
        return act;
    }
};

// -- Test ----------------------------------------------------------------------------

int main()
{
    std::cout << "=== test_brokering_platform ===\n";
    ::alarm(100);   // jamais de test bloqué
    const std::string inst = "tb" + std::to_string(::getpid());
    ::setenv("GAGENT_INSTANCE", inst.c_str(), 1);

    const pid_t platform = start_platform(inst);
    AMSClient ams;
    DFClient  df;

    std::cout << "\n--- 1. Plateforme et agents ---\n";
    check(wait_for([&] { return ams.lookup("df") && ams.lookup("ams"); }, 10000),
          "agentplatform --fipa : df et ams sont inscrits à l'AMS");
    if (!ams.lookup("df")) {
        stop_process(platform);
        std::cout << "\n=== " << g_ok << " OK, " << g_fail << " FAIL ===\n";
        return 1;
    }

    int fds[2];
    if (::pipe(fds) != 0) return 1;
    g_report = fds[1];
    Reports reports;
    reports.fd = fds[0];

    W1 w1;
    Courtier courtier;
    Alice alice;
    std::cout.flush();
    w1.init();
    courtier.init();
    check(reports.value("w1-register") == "ok", "w1 inscrit sa compétence au DF par un message FIPA");
    check(reports.value("courtier") == "1" && wait_for([&] { return ams.lookup("courtier").has_value(); }),
          "le courtier est lancé");
    std::cout.flush();
    alice.init();
    ::close(fds[1]);

    std::cout << "\n--- 2. Brokering ---\n";
    same(reports.value("brokering"),
         "agree | targets w1 | reply w1 ouvre fait par w1 pour courtier [de courtier, origine w1] | fini",
         "la réponse de w1 revient par le courtier, avec :X-origin");

    std::cout << "\n--- 3. Recruiting ---\n";
    // La liste des agents retenus vient du courtier, la réponse de w1 : deux
    // émetteurs, donc aucun ordre garanti entre ces deux étapes.
    same(middle_sorted(reports.value("recruiting")),
         "agree | reply w1 ferme fait par w1 pour courtier [de w1] | targets w1 | fini",
         "w1 répond directement à alice, par le :reply-to de l'acte transmis");

    std::cout << "\n--- 4. Aucun agent ---\n";
    same(reports.value("no-match"), "agree | no-match failure-no-match", "compétence inconnue : failure-no-match");

    std::cout << "\n--- 5. Arrêt ---\n";
    for (Agent* a : {static_cast<Agent*>(&alice), static_cast<Agent*>(&courtier), static_cast<Agent*>(&w1)})
        stop_process(a->chldpid);
    // Au cas où un agent n'aurait pas retiré sa file de messages.
    for (const char* name : {"alice", "courtier", "w1"})
        ::unlink(("/tmp/acl." + inst + "." + name).c_str());
    stop_process(platform);
    check(::access(PlatformConfig::ams_socket_path().c_str(), F_OK) != 0 &&
          ::access(PlatformConfig::df_socket_path().c_str(), F_OK) != 0,
          "plateforme arrêtée : plus de socket");
    ::close(fds[0]);

    std::cout << "\n=== " << g_ok << " OK, " << g_fail << " FAIL ===\n";
    return g_fail == 0 ? 0 : 1;
}
