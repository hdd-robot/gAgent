/*
 * test_sim_determinism.cpp - Même graine + mêmes paramètres => même trace
 *                            JSON Lines, octet pour octet (étape E3)
 *
 * Le scénario exerce tout ce qui consomme du hasard ou du temps :
 * Request, Contract Net (un participant refuse), Subscribe-Notify alimenté
 * par un TickerBehaviour, 60 offres Propose avec décisions différées par des
 * délibérations runAsync de durée exponentielle, 10 % de perte et délais
 * uniformes sur les liens, un lien au modèle particulier.
 *
 * Vérifie :
 *   1. deux exécutions dans le même processus -> traces identiques ;
 *   2. une exécution dans un AUTRE processus (exec de ce binaire) -> trace
 *      identique ;
 *   3. graine différente -> trace différente ;
 *   4. la trace est horodatée en temps virtuel (vt_us), sans pid, et contient
 *      pertes, livraisons et fins de runAsync.
 * Les empreintes SHA-256 sont affichées.
 *
 * `test_sim_determinism --emit <graine>` écrit la trace sur la sortie
 * standard (utilisé pour le point 2).
 */

#include <gagent/core/Agent.hpp>
#include <gagent/core/Behaviour.hpp>
#include <gagent/core/Executor.hpp>
#include <gagent/protocols/ContractNet.hpp>
#include <gagent/protocols/Propose.hpp>
#include <gagent/protocols/Request.hpp>
#include <gagent/protocols/SubscribeNotify.hpp>
#include <gagent/utils/Logger.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

using namespace gagent;
using namespace gagent::messaging;
using namespace gagent::protocols;
using namespace std::chrono_literals;

// -- SHA-256 (FIPS 180-4), pour afficher et comparer les empreintes ----------

static std::string sha256(const std::string& data)
{
    static const std::uint32_t K[64] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
    std::uint32_t h[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
                          0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    auto rotr = [](std::uint32_t x, int n) { return (x >> n) | (x << (32 - n)); };

    std::string m = data;
    const std::uint64_t bits = std::uint64_t(data.size()) * 8;
    m += char(0x80);
    while (m.size() % 64 != 56) m += char(0);
    for (int i = 7; i >= 0; --i) m += char((bits >> (8 * i)) & 0xff);

    for (std::size_t off = 0; off < m.size(); off += 64) {
        std::uint32_t w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = (std::uint32_t(std::uint8_t(m[off + 4*i])) << 24) |
                   (std::uint32_t(std::uint8_t(m[off + 4*i + 1])) << 16) |
                   (std::uint32_t(std::uint8_t(m[off + 4*i + 2])) << 8) |
                    std::uint32_t(std::uint8_t(m[off + 4*i + 3]));
        for (int i = 16; i < 64; ++i) {
            std::uint32_t s0 = rotr(w[i-15],7) ^ rotr(w[i-15],18) ^ (w[i-15] >> 3);
            std::uint32_t s1 = rotr(w[i-2],17) ^ rotr(w[i-2],19) ^ (w[i-2] >> 10);
            w[i] = w[i-16] + s0 + w[i-7] + s1;
        }
        std::uint32_t a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],hh=h[7];
        for (int i = 0; i < 64; ++i) {
            std::uint32_t S1 = rotr(e,6) ^ rotr(e,11) ^ rotr(e,25);
            std::uint32_t ch = (e & f) ^ (~e & g);
            std::uint32_t t1 = hh + S1 + ch + K[i] + w[i];
            std::uint32_t S0 = rotr(a,2) ^ rotr(a,13) ^ rotr(a,22);
            std::uint32_t mj = (a & b) ^ (a & c) ^ (b & c);
            std::uint32_t t2 = S0 + mj;
            hh=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
        }
        h[0]+=a; h[1]+=b; h[2]+=c; h[3]+=d; h[4]+=e; h[5]+=f; h[6]+=g; h[7]+=hh;
    }
    std::ostringstream os;
    for (auto v : h) os << std::hex << std::setw(8) << std::setfill('0') << v;
    return os.str();
}

// -- Scénario -----------------------------------------------------------------

class Node : public Agent {
public:
    using Setup = std::function<void(Agent*)>;
    Node(std::string name, Setup s) : s_(std::move(s)) { setAgentName(name); }
    void setup() override { s_(this); }
private:
    Setup s_;
};

struct Calc : RequestParticipant {
    explicit Calc(Agent* a) : RequestParticipant(a, "calc", 0) {}
    ACLMessage handleRequest(const ACLMessage& r) override {
        auto rep = r.createReply(ACLMessage::Performative::INFORM);
        rep.setSender(AgentIdentifier{"calc"});
        rep.setContent(std::to_string(2 * std::stoi(r.getContent())));
        return rep;
    }
};

struct Asker : RequestInitiator {
    Asker(Agent* a, int x) : RequestInitiator(a, "asker", "calc", std::to_string(x), "", 400) {}
};

struct Carrier : ContractNetParticipant {
    int price; bool refuse;
    Carrier(Agent* a, std::string me, int p, bool r)
        : ContractNetParticipant(a, std::move(me), 2000), price(p), refuse(r) {}
    ACLMessage prepareProposal(const ACLMessage&) override {
        ACLMessage m(refuse ? ACLMessage::Performative::REFUSE : ACLMessage::Performative::PROPOSE);
        m.setContent("prix:" + std::to_string(price));
        return m;
    }
    ACLMessage executeTask(const ACLMessage&) override {
        ACLMessage m(ACLMessage::Performative::INFORM);
        m.setContent("livré");
        return m;
    }
};

struct Shipper : ContractNetInitiator {
    explicit Shipper(Agent* a) : ContractNetInitiator(a, "shipper", [] {
            ACLMessage c(ACLMessage::Performative::CFP); c.setContent("colis"); return c; }(),
        {AgentIdentifier{"c1"}, AgentIdentifier{"c2"}, AgentIdentifier{"c3"}}, 300, 300) {}
    std::vector<std::string> selectProposals(const std::vector<ACLMessage>& p) override {
        std::string best; int bp = 1 << 30;
        for (auto& m : p) {
            int v = std::stoi(m.getContent().substr(5));
            if (v < bp) { bp = v; best = m.getSender().name; }
        }
        return best.empty() ? std::vector<std::string>{} : std::vector<std::string>{best};
    }
};

struct Sensor : SubscribeParticipant {
    explicit Sensor(Agent* a) : SubscribeParticipant(a, "sensor", 0) {}
};
struct SensorTick : TickerBehaviour {
    Sensor* s; int n = 0;
    SensorTick(Agent* a, Sensor* sp) : TickerBehaviour(a, 50), s(sp) {}
    void onTick() override { s->notify("t=" + std::to_string(++n)); }
};
struct Watcher : SubscribeInitiator {
    int seen = 0;
    explicit Watcher(Agent* a) : SubscribeInitiator(a, "watcher", "sensor", "temp", "", 500) {}
    void handleNotify(const ACLMessage&) override { ++seen; }
    bool shouldCancel() override { return seen >= 5; }
};

struct Owner : ProposeResponder {
    std::vector<std::string> todo;
    explicit Owner(Agent* a) : ProposeResponder(a, "owner") {}
    Decision evaluateProposal(const ACLMessage& p) override {
        todo.push_back(p.getConversationId());
        return Decision::Defer;
    }
};
/** Délibère sur chaque offre (durée exponentielle, moyenne 40 ms). */
struct Deliberation : Behaviour {
    Owner* o;
    std::vector<std::pair<std::string, std::shared_ptr<AsyncResult<bool>>>> jobs;
    Deliberation(Agent* a, Owner* ow) : Behaviour(a), o(ow) {}
    void action() override {
        while (!o->todo.empty()) {
            auto conv = o->todo.front(); o->todo.erase(o->todo.begin());
            AsyncOptions opt; opt.sim_duration = laws::exponential(40ms); opt.label = conv;
            bool accept = (conv.back() - '0') % 3 != 0;
            jobs.push_back({conv, runAsync([accept] { return accept; }, opt)});
        }
        for (auto it = jobs.begin(); it != jobs.end();) {
            if (it->second->ready()) { o->respond(it->first, it->second->get()); it = jobs.erase(it); }
            else ++it;
        }
        block(5ms);
    }
    bool done() override { return false; }
};

static std::string play(std::uint64_t seed)
{
    std::ostringstream trace;
    Logger::getInstance().setJsonSink(&trace);
    {
        SimExecutor::Options o;
        o.seed = seed;
        o.default_link.delay = laws::uniform(1ms, 20ms);
        o.default_link.loss  = 0.1;
        SimExecutor sim(o);
        LinkModel slow; slow.delay = laws::lognormal(std::log(30000.0), 0.4);
        sim.simTransport().setLink("shipper", "c2", slow);

        Node calc("calc", [](Agent* a) { a->addBehaviour(new Calc(a)); });
        Node asker("asker", [](Agent* a) { for (int i = 1; i <= 3; ++i) a->addBehaviour(new Asker(a, i)); });
        Node c1("c1", [](Agent* a) { a->addBehaviour(new Carrier(a, "c1", 70, false)); });
        Node c2("c2", [](Agent* a) { a->addBehaviour(new Carrier(a, "c2", 60, false)); });
        Node c3("c3", [](Agent* a) { a->addBehaviour(new Carrier(a, "c3", 0, true)); });
        Node shipper("shipper", [](Agent* a) { a->addBehaviour(new Shipper(a)); });
        Node sensor("sensor", [](Agent* a) {
            auto* s = new Sensor(a); a->addBehaviour(s); a->addBehaviour(new SensorTick(a, s)); });
        Node watcher("watcher", [](Agent* a) { a->addBehaviour(new Watcher(a)); });
        Node owner("owner", [](Agent* a) {
            auto* o = new Owner(a); a->addBehaviour(o); a->addBehaviour(new Deliberation(a, o)); });
        Node bidder("bidder", [](Agent* a) {
            for (int i = 0; i < 60; ++i)
                a->addBehaviour(new ProposeInitiator(a, "bidder", "owner",
                                                     "tache-" + std::to_string(i), "", 300));
        });

        for (Agent* a : std::vector<Agent*>{&calc, &asker, &c1, &c2, &c3, &shipper,
                                            &sensor, &watcher, &owner, &bidder})
            sim.add(*a);
        sim.runUntil(time::fromMicros(2'000'000));   // 2 s virtuelles
    }
    Logger::getInstance().setJsonSink(nullptr);
    return trace.str();
}

static std::string trace_from_other_process(const char* self, std::uint64_t seed)
{
    int fd[2];
    if (pipe(fd) != 0) return "";
    pid_t pid = fork();
    if (pid == 0) {
        dup2(fd[1], STDOUT_FILENO);
        close(fd[0]); close(fd[1]);
        std::string s = std::to_string(seed);
        execl(self, self, "--emit", s.c_str(), (char*)nullptr);
        _exit(127);
    }
    close(fd[1]);
    std::string out;
    char buf[65536];
    ssize_t n;
    while ((n = read(fd[0], buf, sizeof(buf))) > 0) out.append(buf, std::size_t(n));
    close(fd[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    return out;
}

static int g_ok = 0, g_fail = 0;
static void check(bool cond, const std::string& label)
{
    std::cout << "  [" << (cond ? "OK  " : "FAIL") << "] " << label << "\n";
    cond ? g_ok++ : g_fail++;
}

static int count(const std::string& t, const std::string& needle)
{
    int n = 0;
    for (std::size_t p = t.find(needle); p != std::string::npos; p = t.find(needle, p + 1)) ++n;
    return n;
}

int main(int argc, char** argv)
{
    if (argc == 3 && std::strcmp(argv[1], "--emit") == 0) {
        std::cout << play(std::stoull(argv[2]));
        return 0;
    }

    std::cout << "=== test_sim_determinism ===\n";
    std::string a = play(42);
    std::string b = play(42);
    std::string c = trace_from_other_process("/proc/self/exe", 42);
    std::string d = play(43);

    std::cout << "    graine 42, processus courant (1) : " << sha256(a) << "\n"
              << "    graine 42, processus courant (2) : " << sha256(b) << "\n"
              << "    graine 42, autre processus       : " << sha256(c) << "\n"
              << "    graine 43                        : " << sha256(d) << "\n"
              << "    taille : " << a.size() << " octets, "
              << std::count(a.begin(), a.end(), '\n') << " lignes\n";

    check(!a.empty() && a == b, "même graine, même processus : traces identiques octet pour octet");
    check(a == c, "même graine, autre processus : trace identique octet pour octet");
    check(a != d, "graine différente : trace différente");

    check(a.rfind("{\"schema\":1,\"ts\":\"1970-01-01T", 0) == 0 && count(a, "\"vt_us\":") == count(a, "\n"),
          "chaque ligne est horodatée en temps virtuel (vt_us)");
    check(a.find("\"pid\"") == std::string::npos, "aucun pid dans la trace");
    check(count(a, "\"reason\":\"sim_loss\"") > 0 && count(a, "\"event\":\"acl_recv\"") > 100 &&
          count(a, "\"event\":\"async_end\"") > 0,
          "la trace contient des pertes (" + std::to_string(count(a, "sim_loss")) +
          "), des livraisons (" + std::to_string(count(a, "\"event\":\"acl_recv\"")) +
          ") et des fins de runAsync (" + std::to_string(count(a, "\"event\":\"async_end\"")) + ")");

    std::cout << "\n=== " << g_ok << " OK, " << g_fail << " FAIL ===\n";
    return g_fail == 0 ? 0 : 1;
}
