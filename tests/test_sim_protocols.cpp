/*
 * test_sim_protocols.cpp - Jumeaux simulés des tests d'intégration
 *                          (test_request, test_contract_net,
 *                          test_subscribe_notify) - étape E3
 *
 * Mêmes scénarios, en SimExecutor + SimTransport (1 ms par trajet) : les
 * issues sont les mêmes qu'en ZeroMQ, et les instants virtuels sont exacts.
 * En plus : une échéance d'une heure virtuelle expire à l'instant exact en
 * moins d'une seconde de temps réel.
 */

#include <gagent/core/Agent.hpp>
#include <gagent/core/Behaviour.hpp>
#include <gagent/core/Executor.hpp>
#include <gagent/protocols/ContractNet.hpp>
#include <gagent/protocols/Request.hpp>
#include <gagent/protocols/SubscribeNotify.hpp>

#include <chrono>
#include <climits>
#include <functional>
#include <iostream>
#include <string>
#include <vector>

using namespace gagent;
using namespace gagent::messaging;
using namespace gagent::protocols;
using namespace std::chrono_literals;

static int g_ok = 0, g_fail = 0;
static void check(bool cond, const std::string& label)
{
    std::cout << "  [" << (cond ? "OK  " : "FAIL") << "] " << label << "\n";
    cond ? g_ok++ : g_fail++;
}
static std::int64_t ms(time::TimePoint t) { return time::toMicros(t) / 1000; }

class Node : public Agent {
public:
    using Setup = std::function<void(Agent*)>;
    Node(std::string name, Setup s) : s_(std::move(s)) { setAgentName(name); }
    void setup() override { s_(this); }
private:
    Setup s_;
};

/** Agents déclarés avant l'exécuteur : détruits après lui. */
static void simulate(std::vector<Node*> nodes, std::int64_t until_ms)
{
    SimExecutor::Options o;
    o.seed = 3;
    o.default_link.delay = laws::constant(1ms);
    SimExecutor sim(o);
    for (auto* n : nodes) sim.add(*n);
    sim.runUntil(time::fromMicros(until_ms * 1000));
}

// -- Request ------------------------------------------------------------------

struct Outcome { std::string kind; std::string content; std::int64_t at = -1; bool agreed = false; };

struct Client : RequestInitiator {
    Outcome& o;
    Client(Agent* a, const std::string& server, const std::string& content, Outcome& out, int t = 5000)
        : RequestInitiator(a, "client", server, content, "math", t), o(out) {}
    void handleAgree (const ACLMessage&)   override { o.agreed = true; }
    void handleInform(const ACLMessage& m) override { o = {"inform", m.getContent(), ms(now()), o.agreed}; }
    void handleRefuse(const ACLMessage& m) override { o = {"refuse", m.getContent(), ms(now()), o.agreed}; }
    void handleFailure(const ACLMessage& m) override { o = {"failure", m.getContent(), ms(now()), o.agreed}; }
    void handleTimeout() override { o = {"timeout", "", ms(now()), o.agreed}; }
};

struct Server : RequestParticipant {
    ACLMessage::Performative perf; bool agree;
    Server(Agent* a, ACLMessage::Performative p, bool ag = false)
        : RequestParticipant(a, "server", 0), perf(p), agree(ag) {}
    bool prepareAgree(const ACLMessage&) override { return agree; }
    ACLMessage handleRequest(const ACLMessage& r) override {
        auto rep = r.createReply(perf);
        rep.setSender(AgentIdentifier{"server"});
        rep.setContent(perf == ACLMessage::Performative::INFORM ? "7" : "non");
        return rep;
    }
};

static Outcome request(ACLMessage::Performative perf, bool with_server, bool agree = false)
{
    Outcome out;
    Node server("server", [&](Agent* a) { a->addBehaviour(new Server(a, perf, agree)); });
    Node client("client", [&](Agent* a) { a->addBehaviour(new Client(a, "server", "add(3,4)", out)); });
    std::vector<Node*> nodes{&client};
    if (with_server) nodes.insert(nodes.begin(), &server);
    simulate(nodes, 20'000);
    return out;
}

static void test_request()
{
    std::cout << "\n--- Request (jumeau de test_request) ---\n";
    auto s = request(ACLMessage::Performative::INFORM, true);
    check(s.kind == "inform" && s.content == "7" && s.at == 2, "succès : INFORM '7' à 2 ms");
    auto r = request(ACLMessage::Performative::REFUSE, true);
    check(r.kind == "refuse" && r.at == 2, "refus : REFUSE à 2 ms");
    auto t = request(ACLMessage::Performative::INFORM, false);
    check(t.kind == "timeout" && t.at == 5000, "pas de serveur : échéance à exactement 5 000 ms");
    auto f = request(ACLMessage::Performative::FAILURE, true);
    check(f.kind == "failure" && f.at == 2, "échec : FAILURE à 2 ms");
    auto a = request(ACLMessage::Performative::INFORM, true, true);
    check(a.agreed && a.kind == "inform" && a.at == 2, "AGREE puis INFORM (FIPA SC00026H §3.4)");
}

// -- Contract Net -------------------------------------------------------------

struct Carrier : ContractNetParticipant {
    int price; bool refuse;
    Carrier(Agent* a, const std::string& me, int p, bool r)
        : ContractNetParticipant(a, me, 5000), price(p), refuse(r) {}
    ACLMessage prepareProposal(const ACLMessage&) override {
        ACLMessage m(refuse ? ACLMessage::Performative::REFUSE : ACLMessage::Performative::PROPOSE);
        m.setContent("tarif:" + std::to_string(price));
        return m;
    }
    ACLMessage executeTask(const ACLMessage&) override {
        ACLMessage m(ACLMessage::Performative::INFORM);
        m.setContent("livré:Paris");
        return m;
    }
};

struct CnpResult { std::string winner; int proposals = 0, refuses = 0, informs = 0; std::int64_t inform_at = -1; };

struct Shipper : ContractNetInitiator {
    CnpResult& r;
    Shipper(Agent* a, std::vector<AgentIdentifier> parts, CnpResult& res)
        : ContractNetInitiator(a, "donneur", [] {
              ACLMessage c(ACLMessage::Performative::CFP); c.setContent("livraison"); return c; }(),
          std::move(parts), 4000, 6000), r(res) {}
    std::vector<std::string> selectProposals(const std::vector<ACLMessage>& p) override {
        r.proposals = (int)p.size();
        int best = INT_MAX;
        for (auto& m : p) {
            int v = std::stoi(m.getContent().substr(6));
            if (v < best) { best = v; r.winner = m.getSender().name; }
        }
        return r.winner.empty() ? std::vector<std::string>{} : std::vector<std::string>{r.winner};
    }
    void handleRefuse(const ACLMessage&) override { ++r.refuses; }
    void handleInform(const ACLMessage&) override { ++r.informs; r.inform_at = ms(now()); }
};

static void test_contract_net()
{
    std::cout << "\n--- Contract Net (jumeau de test_contract_net) ---\n";
    {
        CnpResult r;
        Node a("transp-a", [](Agent* x) { x->addBehaviour(new Carrier(x, "transp-a", 70, false)); });
        Node b("transp-b", [](Agent* x) { x->addBehaviour(new Carrier(x, "transp-b", 85, false)); });
        Node c("transp-c", [](Agent* x) { x->addBehaviour(new Carrier(x, "transp-c", 0, true)); });
        Node d("donneur", [&](Agent* x) { x->addBehaviour(new Shipper(x,
            {AgentIdentifier{"transp-a"}, AgentIdentifier{"transp-b"}, AgentIdentifier{"transp-c"}}, r)); });
        simulate({&a, &b, &c, &d}, 20'000);
        check(r.winner == "transp-a" && r.proposals == 2 && r.refuses == 1,
              "enchère : transp-a gagne (70 €), 2 PROPOSE, 1 REFUSE");
        check(r.informs == 1 && r.inform_at == 4,
              "résultat reçu à 4 ms (CFP, offre, acceptation, INFORM : 4 trajets)");
    }
    {
        CnpResult r;
        Node d1("transp-d", [](Agent* x) { x->addBehaviour(new Carrier(x, "transp-d", 0, true)); });
        Node e1("transp-e", [](Agent* x) { x->addBehaviour(new Carrier(x, "transp-e", 0, true)); });
        Node d("donneur", [&](Agent* x) { x->addBehaviour(new Shipper(x,
            {AgentIdentifier{"transp-d"}, AgentIdentifier{"transp-e"}}, r)); });
        simulate({&d1, &e1, &d}, 20'000);
        check(r.winner.empty() && r.proposals == 0 && r.refuses == 2 && r.informs == 0,
              "tous refusent : aucun gagnant, 2 REFUSE, aucun INFORM");
    }
}

// -- Subscribe-Notify ---------------------------------------------------------

struct SubResult { int notifies = 0; bool refused = false; bool last_inform = false; bool cancel_sent = false; };

struct Monitor : SubscribeInitiator {
    SubResult& r; int max;
    Monitor(Agent* a, const std::string& me, SubResult& res, int max_notify, const std::string& topic = "temperature")
        : SubscribeInitiator(a, me, "sensor", topic, "sensors", 3000), r(res), max(max_notify) {}
    void handleNotify(const ACLMessage& m) override {
        ++r.notifies;
        if (r.cancel_sent && m.getContent() == "fin-abonnement") r.last_inform = true;
    }
    void handleRefuse(const ACLMessage&) override { r.refused = true; }
    bool shouldCancel() override {
        if (max > 0 && r.notifies >= max) { r.cancel_sent = true; return true; }
        return false;
    }
};

struct Publisher : SubscribeParticipant {
    int subscribes = 0, cancels = 0;
    explicit Publisher(Agent* a) : SubscribeParticipant(a, "sensor", 0) {}
    bool handleSubscribe(const ACLMessage& m) override { ++subscribes; return m.getContent() != "secret"; }
    std::string handleCancel(const std::string&) override { ++cancels; return "fin-abonnement"; }
};

struct Every : TickerBehaviour {
    Publisher* p; int n = 0;
    Every(Agent* a, Publisher* pub) : TickerBehaviour(a, 1000), p(pub) {}
    void onTick() override { p->notify(std::to_string(20 + n++) + "°C", "sensors"); }
};

static void test_subscribe()
{
    std::cout << "\n--- Subscribe-Notify (jumeau de test_subscribe_notify) ---\n";
    {
        SubResult r; Publisher* pub = nullptr;
        Node s("sensor", [&](Agent* x) { pub = new Publisher(x); x->addBehaviour(pub); x->addBehaviour(new Every(x, pub)); });
        Node m("monitor", [&](Agent* x) { x->addBehaviour(new Monitor(x, "monitor", r, 3)); });
        simulate({&s, &m}, 20'000);
        check(r.notifies == 4 && r.cancel_sent && r.last_inform,
              "3 avis, CANCEL, puis l'avis final 'fin-abonnement'");
        check(pub->subscribes == 1 && pub->cancels == 1 && pub->subscriberCount() == 0,
              "le publisher a vu 1 SUBSCRIBE et 1 CANCEL, plus aucun abonné");
    }
    {
        SubResult r;
        Node s("sensor", [&](Agent* x) { x->addBehaviour(new Publisher(x)); });
        Node m("monitor2", [&](Agent* x) { x->addBehaviour(new Monitor(x, "monitor2", r, 0, "secret")); });
        simulate({&s, &m}, 20'000);
        check(r.refused && r.notifies == 0, "abonnement refusé : REFUSE, aucun avis");
    }
    {
        SubResult ra, rb; Publisher* pub = nullptr;
        Node s("sensor", [&](Agent* x) { pub = new Publisher(x); x->addBehaviour(pub); x->addBehaviour(new Every(x, pub)); });
        Node ma("monitor3a", [&](Agent* x) { x->addBehaviour(new Monitor(x, "monitor3a", ra, 2)); });
        Node mb("monitor3b", [&](Agent* x) { x->addBehaviour(new Monitor(x, "monitor3b", rb, 4)); });
        simulate({&s, &ma, &mb}, 20'000);
        check(ra.notifies == 3 && rb.notifies == 5 && pub->cancels == 2,
              "deux abonnés : désabonnés après 2 et 4 avis (+ avis final chacun)");
    }
}

/** Deux abonnements d'un même agent, langue des avis, agent relancé. */
static void test_subscribe_same_agent()
{
    std::cout << "\n--- Plusieurs abonnements d'un même agent ---\n";
    struct Reader : SubscribeInitiator {
        std::vector<std::string>& got;
        Reader(Agent* a, const std::string& topic, std::vector<std::string>& g)
            : SubscribeInitiator(a, "monitor", "sensor", topic), got(g) {}
        void handleNotify(const ACLMessage& m) override { got.push_back(m.getContent() + "/" + m.getLanguage()); }
    };
    std::vector<std::string> g1, g2;
    Reader* first = nullptr; Publisher* pub = nullptr;
    int count_both = -1, count_one = -1;
    Node s("sensor", [&](Agent* x) { pub = new Publisher(x); x->addBehaviour(pub); });
    Node m("monitor", [&](Agent* x) {
        first = new Reader(x, "a", g1);
        x->addBehaviour(first);
        x->addBehaviour(new Reader(x, "a", g2));
    });
    SimExecutor::Options o; o.seed = 3; o.default_link.delay = laws::constant(1ms);
    SimExecutor sim(o);
    sim.add(s); sim.add(m);
    auto at = [&](int t, std::function<void()> f) { sim.schedule(time::fromMicros(t * 1000LL), std::move(f)); };
    at(100, [&] { count_both = pub->subscriberCount(); pub->notify("n1", "", "json"); });
    at(200, [&] { first->cancel(); });
    at(300, [&] { count_one = pub->subscriberCount(); pub->notifyOne("monitor", "n2", "", "scheme"); });
    sim.runUntil(time::fromMicros(1'000'000));
    check(count_both == 2 && g1.size() == 2 && g1[0] == "n1/json" && g1[1] == "fin-abonnement/",
          "le premier abonnement reçoit l'avis, puis l'avis final de son annulation");
    check(count_one == 1 && g2 == std::vector<std::string>({"n1/json", "n2/scheme"}),
          "le second survit à l'annulation du premier ; les avis portent leur langue");

    // Réabonnement après relance (autre origine de conversation), sans CANCEL.
    Publisher* p2 = nullptr;
    Node s2("sensor", [&](Agent* x) { p2 = new Publisher(x); x->addBehaviour(p2); });
    SimExecutor sim2(o);
    sim2.add(s2);
    auto subscribe = [&](const std::string& who, const std::string& conv) {
        ACLMessage q(ACLMessage::Performative::SUBSCRIBE);
        q.setSender(AgentIdentifier{who}); q.setProtocol("fipa-subscribe"); q.setConversationId(conv);
        sim2.simTransport().send("sensor", q);
        sim2.runUntil(sim2.now() + 10ms);
    };
    subscribe("monitor", "snp-monitor-100-1");
    subscribe("monitor", "snp-monitor-100-2");
    subscribe("other",   "snp-other-101-1");
    const int before = p2->subscriberCount();
    subscribe("monitor", "snp-monitor-200-1");
    check(before == 3 && p2->subscriberCount() == 2,
          "agent relancé : ses anciens abonnements sont retirés, pas ceux des autres");
}

// -- Échéance d'une heure virtuelle ------------------------------------------

static void test_long_deadline()
{
    std::cout << "\n--- Échéance longue en temps virtuel ---\n";
    Outcome out;
    Node client("client", [&](Agent* a) {
        a->addBehaviour(new Client(a, "absent", "x", out, 3'600'000));   // 1 h
    });
    auto t0 = std::chrono::steady_clock::now();
    simulate({&client}, 2LL * 3'600'000);
    auto wall = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - t0).count();
    check(out.kind == "timeout" && out.at == 3'600'000,
          "échéance d'1 h : expire à exactement 3 600 000 ms virtuelles");
    check(wall < 1000, "simulée en " + std::to_string(wall) + " ms de temps réel");
}

int main()
{
    std::cout << "=== test_sim_protocols ===\n";
    test_request();
    test_contract_net();
    test_subscribe();
    test_subscribe_same_agent();
    test_long_deadline();
    std::cout << "\n=== " << g_ok << " OK, " << g_fail << " FAIL ===\n";
    return g_fail == 0 ? 0 : 1;
}
