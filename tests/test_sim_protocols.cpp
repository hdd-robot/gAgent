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
#include <gagent/protocols/Brokering.hpp>
#include <gagent/protocols/ContractNet.hpp>
#include <gagent/protocols/Propose.hpp>
#include <gagent/protocols/Request.hpp>
#include <gagent/protocols/SubscribeNotify.hpp>
#include <gagent/utils/Logger.hpp>

#include <chrono>
#include <climits>
#include <functional>
#include <iostream>
#include <optional>
#include <set>
#include <sstream>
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

// -- Échanges irréguliers : doublons, intrus, silences, soi-même -----------------

using Perf = ACLMessage::Performative;
static time::TimePoint at(std::int64_t t) { return time::fromMicros(t * 1000); }

/** Agent écrit à la main : note tout ce qu'il reçoit, et répond par `on`. */
struct Puppet : Behaviour {
    std::string me, log;
    std::function<void(Puppet&, const ACLMessage&)> on;
    Puppet(Agent* a, std::string n) : Behaviour(a), me(std::move(n)) { listen(me); }
    void onStart() override { claim(messaging::MessageTemplate::any()); }
    void reply(const ACLMessage& to, Perf p, const std::string& content = "") {
        ACLMessage r = to.createReply(p);
        r.setSender(AgentIdentifier{me});
        r.setContent(content);
        this_agent->transport().send(to.getSender().name, r);
    }
    void action() override {
        while (auto m = receive()) {
            log += ACLMessage::performativeToString(m->getPerformative()) + "@" + std::to_string(ms(now())) + " ";
            if (on) on(*this, *m);
        }
        block();
    }
    bool done() override { return false; }
};

static SimExecutor::Options sim_options()
{
    SimExecutor::Options o;
    o.seed = 3;
    o.default_link.delay = laws::constant(1ms);
    return o;
}

static void test_irregular()
{
    std::cout << "\n--- Échanges irréguliers ---\n";
    struct Buyer : ContractNetInitiator {
        std::string log;
        Buyer(Agent* a, int result_ms)
            : ContractNetInitiator(a, "alice", cfp(), {AgentIdentifier{"p1"}, AgentIdentifier{"p2"}}, 500, result_ms) {}
        static ACLMessage cfp() { ACLMessage c(Perf::CFP); c.setContent("tache"); return c; }
        void note(const std::string& s) { log += s + "@" + std::to_string(ms(now())) + " "; }
        std::vector<std::string> selectProposals(const std::vector<ACLMessage>& ps) override {
            std::string s = "offres";
            for (const auto& o : ps) s += ":" + o.getSender().name + "=" + o.getContent();
            note(s);
            return {"p2"};
        }
        void handleInform(const ACLMessage& m) override { note("inform:" + m.getSender().name); }
        void handleResultTimeout(const std::string& who) override { note("delai:" + who); }
        void handleCancelConfirmed(const ACLMessage& m) override { note("annule:" + m.getSender().name); }
    };
    {
        // p1 propose deux fois, eve (pas invitée) propose aussi, p2 propose à 50 ms.
        // Puis p1 (perdant) et eve envoient un résultat, p2 en envoie deux.
        Puppet *p1 = nullptr, *p2 = nullptr, *eve = nullptr; Buyer* buyer = nullptr;
        ACLMessage cfp_seen;
        Node n1("p1", [&](Agent* a) {
            a->addBehaviour(p1 = new Puppet(a, "p1"));
            p1->on = [&](Puppet& me, const ACLMessage& m) {
                if (m.getPerformative() == Perf::CFP) { cfp_seen = m; me.reply(m, Perf::PROPOSE, "100"); me.reply(m, Perf::PROPOSE, "100"); }
                if (m.getPerformative() == Perf::REJECT_PROPOSAL) me.reply(m, Perf::INFORM, "intrus");
            };
        });
        Node n2("p2", [&](Agent* a) {
            a->addBehaviour(p2 = new Puppet(a, "p2"));
            p2->on = [&](Puppet& me, const ACLMessage& m) {
                if (m.getPerformative() == Perf::ACCEPT_PROPOSAL) { me.reply(m, Perf::INFORM, "fait"); me.reply(m, Perf::INFORM, "fait"); }
            };
        });
        Node ne("eve", [&](Agent* a) { a->addBehaviour(eve = new Puppet(a, "eve")); });
        Node na("alice", [&](Agent* a) { a->addBehaviour(buyer = new Buyer(a, 500)); });
        SimExecutor sim(sim_options());
        for (Node* n : {&n1, &n2, &ne, &na}) sim.add(*n);
        sim.schedule(at(20), [&] { eve->reply(cfp_seen, Perf::PROPOSE, "1"); });
        sim.schedule(at(50), [&] { p2->reply(cfp_seen, Perf::PROPOSE, "10"); });
        sim.runUntil(at(5000));
        check(buyer->log == "offres:p1=100:p2=10@51 inform:p2@53 ",
              "Contract Net : une offre par invité, un résultat par gagnant (" + buyer->log + ")");
        check(buyer->done(), "la négociation a fini");
    }
    {
        // Le gagnant ne rend rien : délai du résultat, CANCEL, confirmation.
        Puppet *p1 = nullptr, *p2 = nullptr; Buyer* buyer = nullptr;
        auto offers = [](Puppet& me, const ACLMessage& m) {
            if (m.getPerformative() == Perf::CFP)    me.reply(m, Perf::PROPOSE, "5");
            if (m.getPerformative() == Perf::CANCEL) me.reply(m, Perf::INFORM, "cancelled");
        };
        Node n1("p1", [&](Agent* a) { a->addBehaviour(p1 = new Puppet(a, "p1")); p1->on = offers; });
        Node n2("p2", [&](Agent* a) { a->addBehaviour(p2 = new Puppet(a, "p2")); p2->on = offers; });
        Node na("alice", [&](Agent* a) { a->addBehaviour(buyer = new Buyer(a, 300)); });
        SimExecutor sim(sim_options());
        for (Node* n : {&n1, &n2, &na}) sim.add(*n);
        sim.runUntil(at(5000));
        check(buyer->log == "offres:p1=5:p2=5@2 delai:p2@302 annule:p2@304 ",
              "gagnant muet : rappel du délai, CANCEL, annulation confirmée (" + buyer->log + ")");
        check(p2->log == "cfp@1 accept-proposal@3 cancel@303 ", "le gagnant muet a reçu le CANCEL (" + p2->log + ")");
        check(buyer->done(), "la négociation a fini");
    }
    {
        // CFP et SUBSCRIBE sans conversation-id, comme une autre plateforme
        // peut en envoyer (la norme rend ce champ facultatif) : acceptés. Les
        // messages sont écrits en texte ACL et lus par l'analyseur. La suite
        // se reconnaît à l'expéditeur et aux étiquettes :reply-with.
        struct Part : ContractNetParticipant {
            int cfps = 0;
            using ContractNetParticipant::ContractNetParticipant;
            ACLMessage prepareProposal(const ACLMessage&) override { ++cfps; ACLMessage p(Perf::PROPOSE); p.setContent("42"); return p; }
            ACLMessage executeTask(const ACLMessage&) override { ACLMessage r(Perf::INFORM); r.setContent("fait"); return r; }
        };
        struct Ear : Behaviour {
            std::string log;
            Ear(Agent* a) : Behaviour(a) { listen("bob"); }
            void action() override {
                while (auto m = receiveUnclaimed()) log += m->getContent() + "@" + std::to_string(ms(now())) + " ";
                block();
            }
            bool done() override { return false; }
        };
        Part* part = nullptr; Ear* ear = nullptr; Puppet* eve = nullptr; Publisher* pub = nullptr;
        Node nb("bob", [&](Agent* a) {
            a->addBehaviour(ear = new Ear(a));
            a->addBehaviour(part = new Part(a, "bob", 2000));
        });
        Node ns("sensor", [&](Agent* a) { a->addBehaviour(pub = new Publisher(a)); });
        std::string seen;   // ce que eve reçoit : acte, conversation, :in-reply-to
        std::string offer_tag;
        Node ne("eve", [&](Agent* a) {
            a->addBehaviour(eve = new Puppet(a, "eve"));
            eve->on = [&](Puppet&, const ACLMessage& m) {
                seen += ACLMessage::performativeToString(m.getPerformative()) + "[" + m.getConversationId()
                      + "|" + m.getInReplyTo() + "|" + m.getContent() + "] ";
                if (m.getPerformative() == Perf::PROPOSE) offer_tag = m.getReplyWith();
            };
        });
        SimExecutor sim(sim_options());
        for (Node* n : {&nb, &ns, &ne}) sim.add(*n);
        int unread = 0;
        auto text = [&](const std::string& to, const std::string& acl) {
            std::string why;
            auto m = ACLMessage::parse(acl, &why);
            if (!m) { ++unread; std::cout << "    illisible : " << why << "\n"; return; }
            ne.transport().send(to, *m);
        };
        const std::string from_eve = " :sender (agent-identifier :name eve)";
        sim.schedule(at(10), [&] {
            text("bob", "(cfp" + from_eve + " :receiver (set (agent-identifier :name bob))"
                        " :content \"tache\" :reply-with q1 :protocol fipa-contract-net)");
        });
        // Pendant la négociation : un message quelconque d'eve, lui aussi sans
        // conversation-id, n'est pas pris par le participant.
        sim.schedule(at(20), [&] {
            text("bob", "(inform" + from_eve + " :receiver (set (agent-identifier :name bob)) :content \"apres\")");
        });
        sim.schedule(at(30), [&] {
            text("bob", "(accept-proposal" + from_eve + " :receiver (set (agent-identifier :name bob))"
                        " :content \"ok\" :reply-with q2 :in-reply-to " + offer_tag + ")");
        });
        sim.schedule(at(40), [&] {
            text("sensor", "(subscribe" + from_eve + " :receiver (set (agent-identifier :name sensor))"
                           " :content \"temperature\" :reply-with s1)");
        });
        int subscribed = 0;
        sim.schedule(at(60), [&] { subscribed = pub->subscriberCount(); pub->notify("21"); });
        sim.schedule(at(70), [&] {
            text("sensor", "(cancel" + from_eve + " :receiver (set (agent-identifier :name sensor)) :reply-with s2)");
        });
        sim.schedule(at(90), [&] { pub->notify("22"); });
        sim.runUntil(at(1000));
        check(unread == 0 && eve->log == "propose@12 inform@32 agree@42 inform@61 inform@72 ",
              "CFP puis SUBSCRIBE sans conversation-id : servis jusqu'au bout (" + eve->log + ")");
        check(!offer_tag.empty() &&
              seen == "propose[|q1|42] inform[|q2|fait] agree[|s1|] inform[|s1|21] inform[|s2|fin-abonnement] ",
              "les réponses n'ont pas de conversation-id et reprennent :reply-with en :in-reply-to (" + seen + ")");
        check(ear->log == "apres@21 ", "un autre message sans conversation-id n'est pas avalé (" + ear->log + ")");
        check(part->cfps == 1 && part->done() && pub->subscribes == 1 && subscribed == 1
                  && pub->subscriberCount() == 0,
              "une offre, une tâche ; un abonnement, retiré par son CANCEL sans conversation-id");
        check(!MessageTemplate::conversation("").matches(ACLMessage(Perf::INFORM)),
              "une règle sur une conversation vide n'accepte toujours rien");
    }
    {
        // Un agent s'adresse à lui-même : sa demande va à son participant,
        // la réponse à son initiateur ; de même pour un CANCEL.
        struct Self : RequestInitiator {
            std::string log;
            Self(Agent* a, const std::string& content) : RequestInitiator(a, "solo", "solo", content, "", 500) {}
            void note(const std::string& s) { log += s + "@" + std::to_string(ms(now())) + " "; }
            void handleAgree(const ACLMessage&) override            { note("agree"); }
            void handleInform(const ACLMessage& m) override         { note("inform:" + m.getContent()); }
            void handleTimeout() override                           { note("timeout"); }
            void handleCancelConfirmed(const ACLMessage&) override  { note("annule"); }
        };
        struct Own : RequestParticipant {
            Own(Agent* a) : RequestParticipant(a, "solo", 0) {}
            Decision decide(const ACLMessage& q) override { return q.getContent() == "garde" ? Decision::Defer : Decision::Reply; }
            bool handleCancel(const ACLMessage& c) override { return confirmCancel(c.getConversationId()); }
            ACLMessage handleRequest(const ACLMessage& q) override {
                ACLMessage r = q.createReply(Perf::INFORM); r.setContent("fait"); return r;
            }
        };
        Self *quick = nullptr, *kept = nullptr; Own* own = nullptr;
        Node solo("solo", [&](Agent* a) {
            a->addBehaviour(own = new Own(a));
            a->addBehaviour(quick = new Self(a, "vite"));
            a->addBehaviour(kept = new Self(a, "garde"));
        });
        SimExecutor sim(sim_options());
        sim.add(solo);
        sim.schedule(at(100), [&] { kept->cancel(); });
        sim.runUntil(at(2000));
        check(quick->log == "inform:fait@2 ", "à soi-même : la demande est servie, la réponse reçue (" + quick->log + ")");
        check(kept->log == "agree@2 annule@102 ", "à soi-même, demande gardée puis annulée (" + kept->log + ")");
        check(own->pendingCount() == 0, "plus aucune demande gardée");
    }
    {
        // Abonnement : avis avant l'AGREE, FAILURE, publisher muet, CANCEL confirmé.
        struct Watcher : SubscribeInitiator {
            std::string log; bool stop = false;
            Watcher(Agent* a, const std::string& publisher) : SubscribeInitiator(a, "moi", publisher, "t", "", 300) {}
            void note(const std::string& s) { log += s + "@" + std::to_string(ms(now())) + " "; }
            void handleNotify(const ACLMessage& m) override  { note("avis:" + m.getContent()); }
            void handleFailure(const ACLMessage& m) override { note("echec:" + m.getContent()); }
            bool shouldCancel() override { return stop; }
        };
        struct Quiet : SubscribeParticipant {
            explicit Quiet(Agent* a) : SubscribeParticipant(a, "calme", 0) {}
        };
        Puppet *hasty = nullptr, *mute = nullptr; Watcher *w1 = nullptr, *w2 = nullptr, *w3 = nullptr;
        Quiet* quiet = nullptr;
        ACLMessage sub;
        Node nh("presse", [&](Agent* a) {
            a->addBehaviour(hasty = new Puppet(a, "presse"));
            hasty->on = [&](Puppet& me, const ACLMessage& m) {
                if (m.getPerformative() != Perf::SUBSCRIBE) return;
                sub = m;
                me.reply(m, Perf::INFORM, "tot");
                me.reply(m, Perf::AGREE);
            };
        });
        Node nm("muet", [&](Agent* a) { a->addBehaviour(mute = new Puppet(a, "muet")); });
        Node nq("calme", [&](Agent* a) { a->addBehaviour(quiet = new Quiet(a)); });
        Node me("moi", [&](Agent* a) {
            a->addBehaviour(w1 = new Watcher(a, "presse"));
            a->addBehaviour(w2 = new Watcher(a, "muet"));
            a->addBehaviour(w3 = new Watcher(a, "calme"));
        });
        SimExecutor sim(sim_options());
        for (Node* n : {&nh, &nm, &nq, &me}) sim.add(*n);
        sim.schedule(at(100), [&] { hasty->reply(sub, Perf::FAILURE, "panne"); });
        sim.schedule(at(200), [&] { w3->stop = true; w3->restart(); });
        sim.runUntil(at(5000));
        check(w1->log == "avis:tot@2 echec:panne@101 " && w1->done(),
              "l'avis arrivé avant l'AGREE est gardé ; un FAILURE finit l'abonnement (" + w1->log + ")");
        check(mute->log == "subscribe@1 cancel@301 " && w2->log.empty(),
              "publisher muet : CANCEL au délai de l'AGREE, avec :receiver (" + mute->log + ")");
        check(w3->log.empty() && w3->done() && quiet->subscriberCount() == 0,
              "CANCEL toujours confirmé : l'abonné finit sans attendre, sans avis en trop");
    }
    {
        // Propose : le CANCEL d'une offre revient au répondant même sans champ
        // :protocol, et l'état des offres répondues ne grossit pas sans fin.
        struct Yes : ProposeResponder {
            using ProposeResponder::ProposeResponder;
            Decision evaluateProposal(const ACLMessage&) override { return Decision::Accept; }
        };
        Yes* yes = nullptr; Puppet* asker = nullptr; Puppet* stray = nullptr;
        Node nr("vendeur", [&](Agent* a) {
            a->addBehaviour(yes = new Yes(a, "vendeur"));
            // Ce qui n'est réclamé par personne arriverait ici.
            a->addBehaviour(stray = new Puppet(a, "vendeur"));
        });
        Node na("client", [&](Agent* a) { a->addBehaviour(asker = new Puppet(a, "client")); });
        SimExecutor sim(sim_options());
        sim.add(nr); sim.add(na);
        auto say = [&](Perf p, const std::string& conv, bool protocol) {
            ACLMessage m(p);
            m.setSender(AgentIdentifier{"client"});
            m.addReceiver(AgentIdentifier{"vendeur"});
            m.setConversationId(conv);
            if (protocol) m.setProtocol(FIPA_PROPOSE);
            asker->this_agent->transport().send("vendeur", m);
        };
        sim.schedule(at(10), [&] { say(Perf::PROPOSE, "offre-1", true); });
        sim.schedule(at(20), [&] { say(Perf::CANCEL, "offre-1", false); });
        const int many = static_cast<int>(Yes::MAX_ANSWERED) + 500;
        sim.schedule(at(100), [&] {
            for (int i = 0; i < many; ++i) say(Perf::PROPOSE, "serie-" + std::to_string(i), true);
        });
        sim.runUntil(at(1000));
        check(asker->log.rfind("accept-proposal@12 failure@22 ", 0) == 0 && stray->log.empty(),
              "CANCEL sans :protocol : traité par le répondant (offre acceptée, annulation refusée)");
        check(yes->knownCount() == Yes::MAX_ANSWERED,
              "état des offres répondues borné (" + std::to_string(yes->knownCount()) + " après "
                  + std::to_string(many + 1) + " offres)");
    }
    // Un message écrit à la main, de `from` à `to`.
    auto raw = [](Puppet* from, const std::string& to, Perf p, const std::string& conv,
                  const std::string& protocol, const std::string& reply_by = "") {
        ACLMessage m(p);
        m.setSender(AgentIdentifier{from->me});
        m.addReceiver(AgentIdentifier{to});
        m.setConversationId(conv);
        m.setProtocol(protocol);
        m.setReplyWith("rw-" + conv);
        if (!reply_by.empty()) m.setReplyBy(reply_by);
        from->this_agent->transport().send(to, m);
    };
    const std::string past = "-00000000T000001000", in_300ms = "+00000000T000000300";
    {
        // Request : CANCEL d'une conversation jamais vue -> FAILURE ; d'une
        // conversation déjà répondue -> rien (la réponse suffit).
        struct Server : RequestParticipant {
            using RequestParticipant::RequestParticipant;
            ACLMessage handleRequest(const ACLMessage& req) override {
                ACLMessage r = req.createReply(Perf::INFORM);
                r.setContent("fait");
                return r;
            }
        };
        Puppet* client = nullptr;
        Node ns("serveur", [&](Agent* a) { a->addBehaviour(new Server(a, "serveur")); });
        Node nc("client", [&](Agent* a) { a->addBehaviour(client = new Puppet(a, "client")); });
        std::string failure_text;
        SimExecutor sim(sim_options());
        sim.add(ns); sim.add(nc);
        sim.schedule(at(5), [&] {
            client->on = [&](Puppet&, const ACLMessage& m) {
                if (m.getPerformative() == Perf::FAILURE) failure_text = m.getContent() + "/" + m.getInReplyTo();
            };
        });
        sim.schedule(at(10), [&] { raw(client, "serveur", Perf::CANCEL, "jamais", "fipa-request"); });
        sim.schedule(at(20), [&] { raw(client, "serveur", Perf::REQUEST, "r1", "fipa-request"); });
        sim.schedule(at(30), [&] { raw(client, "serveur", Perf::CANCEL, "r1", "fipa-request"); });
        sim.runUntil(at(500));
        check(client->log == "failure@12 inform@22 " && failure_text == "(unknown-conversation)/rw-jamais",
              "Request : CANCEL jamais vu -> FAILURE, CANCEL d'une demande déjà répondue -> pas de réponse ("
                  + client->log + ")");
    }
    // Un message ignoré parce qu'arrivé après son :reply-by laisse une trace.
    std::ostringstream late_trace;
    Logger::getInstance().setJsonSink(&late_trace);
    {
        // Contract Net, participant : CFP arrivé après son :reply-by ignoré ;
        // tâche différée abandonnée au :reply-by de l'ACCEPT_PROPOSAL.
        struct Worker : ContractNetParticipant {
            std::string log; bool late_answer = true;
            Worker(Agent* a) : ContractNetParticipant(a, "ouvrier", 5000) {}
            ACLMessage prepareProposal(const ACLMessage& cfp) override {
                ACLMessage p = cfp.createReply(Perf::PROPOSE); p.setContent("10"); return p;
            }
            ACLMessage executeTask(const ACLMessage& a) override { return a.createReply(Perf::INFORM); }
            Decision decide(const ACLMessage&) override { return Decision::Defer; }
            void handleExpired(const ACLMessage& a) override {
                log += "expire:" + a.getConversationId() + "@" + std::to_string(ms(now())) + " ";
            }
        };
        Worker* worker = nullptr; Puppet* boss = nullptr;
        Node nw("ouvrier", [&](Agent* a) { a->addBehaviour(worker = new Worker(a)); });
        Node nb("chef", [&](Agent* a) { a->addBehaviour(boss = new Puppet(a, "chef")); });
        SimExecutor sim(sim_options());
        sim.add(nw); sim.add(nb);
        sim.schedule(at(10), [&] { raw(boss, "ouvrier", Perf::CFP, "tard", "fipa-contract-net", past); });
        sim.schedule(at(100), [&] { raw(boss, "ouvrier", Perf::CFP, "c1", "fipa-contract-net", in_300ms); });
        sim.schedule(at(110), [&] { raw(boss, "ouvrier", Perf::ACCEPT_PROPOSAL, "c1", "fipa-contract-net", in_300ms); });
        sim.schedule(at(600), [&] {
            ACLMessage r(Perf::INFORM);
            worker->late_answer = worker->respond("c1", r);
        });
        sim.runUntil(at(1000));
        check(boss->log == "propose@102 failure@412 " && worker->log == "expire:c1@411 " && !worker->late_answer
                  && worker->done(),
              "Contract Net : CFP en retard ignoré ; tâche différée abandonnée à son :reply-by, avec FAILURE ("
                  + boss->log + "/ " + worker->log + ")");
    }
    {
        // Subscribe, participant : SUBSCRIBE arrivé après son :reply-by ignoré.
        struct Open : SubscribeParticipant {
            using SubscribeParticipant::SubscribeParticipant;
            bool handleSubscribe(const ACLMessage&) override { return true; }
        };
        Open* pub = nullptr; Puppet* reader = nullptr;
        Node np("journal", [&](Agent* a) { a->addBehaviour(pub = new Open(a, "journal")); });
        Node nr("lecteur", [&](Agent* a) { a->addBehaviour(reader = new Puppet(a, "lecteur")); });
        std::size_t after_late = 99;
        SimExecutor sim(sim_options());
        sim.add(np); sim.add(nr);
        sim.schedule(at(10), [&] { raw(reader, "journal", Perf::SUBSCRIBE, "s-tard", "fipa-subscribe", past); });
        sim.schedule(at(50), [&] { after_late = pub->subscriberCount(); });
        sim.schedule(at(100), [&] { raw(reader, "journal", Perf::SUBSCRIBE, "s-1", "fipa-subscribe", in_300ms); });
        sim.runUntil(at(500));
        check(after_late == 0 && reader->log == "agree@102 " && pub->subscriberCount() == 1,
              "Subscribe : SUBSCRIBE en retard ignoré, à temps accepté (" + reader->log + ")");
    }
    {
        // Propose, répondant : offre en retard ignorée ; offre différée
        // abandonnée à son :reply-by.
        struct Slow : ProposeResponder {
            std::string log;
            using ProposeResponder::ProposeResponder;
            Decision evaluateProposal(const ACLMessage&) override { return Decision::Defer; }
            void handleExpired(const ACLMessage& p) override {
                log += "expire:" + p.getConversationId() + "@" + std::to_string(ms(now())) + " ";
            }
        };
        Slow* slow = nullptr; Puppet* asker = nullptr;
        Node nsl("lent", [&](Agent* a) { a->addBehaviour(slow = new Slow(a, "lent")); });
        Node na("client", [&](Agent* a) { a->addBehaviour(asker = new Puppet(a, "client")); });
        bool late_answer = true; std::size_t pending_mid = 99;
        SimExecutor sim(sim_options());
        sim.add(nsl); sim.add(na);
        sim.schedule(at(10), [&] { raw(asker, "lent", Perf::PROPOSE, "p-tard", FIPA_PROPOSE, past); });
        sim.schedule(at(100), [&] { raw(asker, "lent", Perf::PROPOSE, "p-1", FIPA_PROPOSE, in_300ms); });
        sim.schedule(at(150), [&] { raw(asker, "lent", Perf::PROPOSE, "p-2", FIPA_PROPOSE); });
        sim.schedule(at(200), [&] { pending_mid = slow->pendingCount(); });
        sim.schedule(at(600), [&] { late_answer = slow->respond("p-1", true); slow->respond("p-2", true); });
        sim.runUntil(at(1000));
        check(pending_mid == 2 && slow->log == "expire:p-1@401 " && !late_answer
                  && asker->log == "accept-proposal@601 ",
              "Propose : offre en retard ignorée ; offre différée abandonnée à son :reply-by, l'autre gardée ("
                  + slow->log + "/ " + asker->log + ")");
    }
    Logger::getInstance().setJsonSink(nullptr);
    {
        // Une ligne expired_on_arrival par message ignoré, avec qui l'a
        // envoyé, à qui, et la conversation ; aucune pour un message à temps.
        std::string line, seen;
        int count = 0;
        std::istringstream lines(late_trace.str());
        while (std::getline(lines, line)) {
            if (line.find("\"event\":\"expired_on_arrival\"") == std::string::npos) continue;
            ++count;
            for (const char* key : {"subject", "from", "conv", "perf", "reply_by"}) {
                const std::string k = std::string("\"") + key + "\":\"";
                const auto at = line.find(k);
                seen += at == std::string::npos ? "?" : line.substr(at + k.size(), line.find('"', at + k.size()) - at - k.size());
                seen += " ";
            }
            seen += "| ";
        }
        check(count == 3 && seen == "ouvrier chef tard cfp " + past + " | journal lecteur s-tard subscribe " + past
                                        + " | lent client p-tard propose " + past + " | ",
              "message arrivé après son :reply-by : trace expired_on_arrival avec l'émetteur et la conversation ("
                  + seen + ")");
    }
}

// -- Abandon unique, envoi refusé, messages jetés ---------------------------------

/**
 * Transport qui refuse les envois vers certains agents, comme une file pleine.
 * `base` est le transport de la simulation : detach() avant qu'elle finisse.
 */
struct Refusing : messaging::ITransport {
    messaging::ITransport* base;
    std::set<std::string>  refused;
    Refusing(messaging::ITransport& b, std::set<std::string> r) : base(&b), refused(std::move(r)) {}
    void detach() { base = nullptr; }
    std::string bind(const std::string& n) override { return base ? base->bind(n) : n; }
    bool send(const std::string& to, const ACLMessage& m) override {
        return base && !refused.count(to) && base->send(to, m);
    }
    std::optional<ACLMessage> receive(const std::string& n, int t) override {
        return base ? base->receive(n, t) : std::nullopt;
    }
    void unlink(const std::string& n) override { if (base) base->unlink(n); }
    void flush() override { if (base) base->flush(); }
    bool bindPush(const std::string& n, messaging::Delivery d) override { return base && base->bindPush(n, std::move(d)); }
    void unbindPush(const std::string& n) override { if (base) base->unbindPush(n); }
};

static void test_give_up_and_not_sent()
{
    std::cout << "\n--- Abandon unique, envoi refusé, messages jetés ---\n";
    {
        // Contract Net : le gagnant ne finit jamais et refuse le CANCEL. Un
        // seul abandon : après le refus, encore un délai de résultat, puis fin.
        struct Slow : ContractNetParticipant {
            int cancels = 0;
            Slow(Agent* a) : ContractNetParticipant(a, "w", 600000) {}
            ACLMessage prepareProposal(const ACLMessage&) override { ACLMessage r(Perf::PROPOSE); r.setContent("1"); return r; }
            ACLMessage executeTask(const ACLMessage&) override { return ACLMessage(Perf::INFORM); }
            Decision decide(const ACLMessage&) override { return Decision::Defer; }
            bool handleCancel(const ACLMessage&) override { ++cancels; return false; }
        };
        struct Init : ContractNetInitiator {
            std::string log;
            static ACLMessage cfp() { ACLMessage c(Perf::CFP); c.setContent("x"); return c; }
            Init(Agent* a) : ContractNetInitiator(a, "i", cfp(), {AgentIdentifier{"w"}}, 500, 1000) {}
            void note(const std::string& s) { log += s + "@" + std::to_string(ms(now())) + " "; }
            std::vector<std::string> selectProposals(const std::vector<ACLMessage>& p) override { return {p[0].getSender().name}; }
            void handleResultTimeout(const std::string&) override { note("delai"); }
            void handleCancelRefused(const ACLMessage&) override { note("refus"); }
        };
        Slow* slow = nullptr; Init* init = nullptr;
        Node nw("w", [&](Agent* a) { a->addBehaviour(slow = new Slow(a)); });
        Node ni("i", [&](Agent* a) { a->addBehaviour(init = new Init(a)); });
        SimExecutor sim(sim_options());
        sim.add(nw); sim.add(ni);
        sim.runUntil(at(60000));
        check(init->log == "delai@1002 refus@1004 " && slow->cancels == 1,
              "Contract Net : un seul délai signalé, un seul CANCEL, refusé (" + init->log + ")");
        check(init->done(), "puis la négociation finit, un délai de résultat plus tard");
    }
    {
        // Request : cancel() vers un serveur qui ne connaît pas la conversation.
        struct Asker : RequestInitiator {
            std::string log;
            Asker(Agent* a) : RequestInitiator(a, "client", "serveur", "x", "", 5000, 5000) {}
            void note(const std::string& s) { log += s + "@" + std::to_string(ms(now())) + " "; }
            void handleCancelRefused(const ACLMessage& m) override { note("refus:" + m.getContent()); }
            void handleTimeout() override { note("timeout"); }
        };
        Asker* asker = nullptr; Puppet* server = nullptr;
        Node ns("serveur", [&](Agent* a) {
            a->addBehaviour(server = new Puppet(a, "serveur"));
            server->on = [](Puppet& me, const ACLMessage& m) {
                if (m.getPerformative() == Perf::CANCEL) me.reply(m, Perf::FAILURE, "(unknown-conversation)");
            };
        });
        Node nc("client", [&](Agent* a) { a->addBehaviour(asker = new Asker(a)); });
        SimExecutor sim(sim_options());
        sim.add(ns); sim.add(nc);
        sim.schedule(at(100), [&] { asker->cancel(); });
        sim.runUntil(at(20000));
        check(asker->log == "refus:(unknown-conversation)@102 " && asker->done(),
              "Request : FAILURE (unknown-conversation) au CANCEL finit la conversation (" + asker->log + ")");
    }
    {
        // Le message d'ouverture n'est pas parti : la conversation finit tout
        // de suite, par handleFailure et (not-sent <destinataire>).
        struct Ask : RequestInitiator {
            std::string log;
            Ask(Agent* a) : RequestInitiator(a, "alice", "plein", "x", "", 5000) {}
            void handleFailure(const ACLMessage& m) override {
                log += "failure:" + m.getContent() + "/" + m.getSender().name + "/" + m.getConversationId().substr(0, 3)
                     + "@" + std::to_string(ms(now())) + " ";
            }
            void handleTimeout() override { log += "timeout@" + std::to_string(ms(now())) + " "; }
        };
        struct Special : RequestInitiator {   // rappel dédié, au choix de l'application
            std::string log;
            Special(Agent* a) : RequestInitiator(a, "alice", "plein", "x", "", 5000) {}
            void handleNotSent(const ACLMessage& m) override { log += "not-sent:" + m.getContent() + " "; }
            void handleFailure(const ACLMessage&) override { log += "failure "; }
        };
        struct Sub : SubscribeInitiator {
            std::string log;
            Sub(Agent* a) : SubscribeInitiator(a, "alice", "plein", "sujet") {}
            void handleNotify(const ACLMessage&) override {}
            void handleFailure(const ACLMessage& m) override { log += "failure:" + m.getContent() + "@" + std::to_string(ms(now())) + " "; }
        };
        struct Offer : ProposeInitiator {
            std::string log;
            Offer(Agent* a) : ProposeInitiator(a, "alice", "plein", "offre") {}
            void handleNotSent(const ACLMessage& m) override { log += "not-sent:" + m.getContent() + "@" + std::to_string(ms(now())) + " "; }
        };
        struct Call : ContractNetInitiator {
            std::string log;
            static ACLMessage cfp() { ACLMessage c(Perf::CFP); c.setContent("x"); return c; }
            Call(Agent* a) : ContractNetInitiator(a, "alice", cfp(), {AgentIdentifier{"plein"}, AgentIdentifier{"p1"}}, 5000, 5000) {}
            void note(const std::string& s) { log += s + "@" + std::to_string(ms(now())) + " "; }
            void handleRefuse(const ACLMessage& m) override { note("refuse:" + m.getContent()); }
            std::vector<std::string> selectProposals(const std::vector<ACLMessage>& p) override {
                note("offres:" + std::to_string(p.size()));
                return {};
            }
        };
        struct Via : BrokeringInitiator {
            std::string log;
            static ACLMessage act() { ACLMessage m(Perf::REQUEST); m.setContent("x"); return m; }
            Via(Agent* a) : BrokeringInitiator(a, "alice", "plein", namedAgents({"p1"}), act(), 5000) {}
            void handleProxyFailure(const ACLMessage& m) override { log += "proxy-failure:" + m.getContent() + "@" + std::to_string(ms(now())) + " "; }
        };
        Via* via = nullptr;
        Ask* ask = nullptr; Special* special = nullptr; Sub* sub = nullptr; Offer* offer = nullptr; Call* call = nullptr;
        Puppet* p1 = nullptr;
        Node n1("p1", [&](Agent* a) {
            a->addBehaviour(p1 = new Puppet(a, "p1"));
            p1->on = [](Puppet& me, const ACLMessage& m) { if (m.getPerformative() == Perf::CFP) me.reply(m, Perf::PROPOSE, "5"); };
        });
        Node na("alice", [&](Agent* a) {
            a->addBehaviour(ask = new Ask(a));
            a->addBehaviour(special = new Special(a));
            a->addBehaviour(sub = new Sub(a));
            a->addBehaviour(offer = new Offer(a));
            a->addBehaviour(call = new Call(a));
            a->addBehaviour(via = new Via(a));
        });
        SimExecutor sim(sim_options());
        auto refusing = std::make_shared<Refusing>(sim.simTransport(), std::set<std::string>{"plein"});
        na.setTransport(refusing);
        sim.add(n1); sim.add(na);
        sim.runUntil(at(20000));
        na.stopMailboxes();
        refusing->detach();
        check(ask->log == "failure:(not-sent plein)/plein/req@0 " && ask->done(),
              "Request : envoi refusé -> handleFailure (not-sent plein) à 0 ms, sans attendre le délai (" + ask->log + ")");
        check(special->log == "not-sent:(not-sent plein) " && special->done(),
              "handleNotSent() surchargé : handleFailure() n'est pas appelé (" + special->log + ")");
        check(sub->log == "failure:(not-sent plein)@0 " && sub->done(), "Subscribe : de même (" + sub->log + ")");
        check(offer->log == "not-sent:(not-sent plein)@0 " && offer->done()
                  && offer->outcome() == ProposeInitiator::Outcome::NotSent,
              "Propose : de même, outcome() vaut NotSent (" + offer->log + ")");
        check(via->log == "proxy-failure:(not-sent plein)@0 " && via->done(),
              "Brokering : PROXY pas parti -> handleProxyFailure (" + via->log + ")");
        check(call->log == "refuse:(not-sent plein)@0 offres:1@2 " && call->done(),
              "Contract Net : l'invité injoignable n'est pas attendu, les autres offres comptent (" + call->log + ")");
    }
    {
        // Côté participant : une réponse qui ne part pas laisse une trace,
        // avec la conversation concernée.
        Outcome out;
        Node server("server", [&](Agent* a) { a->addBehaviour(new Server(a, Perf::INFORM)); });
        Node client("client", [&](Agent* a) { a->addBehaviour(new Client(a, "server", "add(3,4)", out, 500)); });
        std::ostringstream trace;
        std::string conv;
        {
            SimExecutor sim(sim_options());
            auto refusing = std::make_shared<Refusing>(sim.simTransport(), std::set<std::string>{"client"});
            server.setTransport(refusing);
            sim.add(server); sim.add(client);
            Logger::getInstance().setJsonSink(&trace);
            sim.runUntil(at(2000));
            Logger::getInstance().setJsonSink(nullptr);
            server.stopMailboxes();
            refusing->detach();
        }
        std::string line;
        std::istringstream lines(trace.str());
        std::string found;
        while (std::getline(lines, line))
            if (line.find("\"acl_not_sent\"") != std::string::npos) found += line;
        check(out.kind == "timeout" && found.find("\"to\":\"client\"") != std::string::npos
                  && found.find("\"perf\":\"inform\"") != std::string::npos
                  && found.find("\"conv\":\"req-client") != std::string::npos,
              "INFORM du participant pas parti : trace acl_not_sent avec la conversation");
    }
    {
        // Brokering : le courtier répond au CANCEL qu'il ne connaît pas la
        // conversation ; elle finit tout de suite.
        struct Via : BrokeringInitiator {
            std::string log;
            static ACLMessage act() { ACLMessage m(Perf::REQUEST); m.setContent("x"); return m; }
            Via(Agent* a) : BrokeringInitiator(a, "alice", "courtier", namedAgents({"p1"}), act(), 5000, 5000) {}
            void handleCancelRefused(const ACLMessage& m) override { log += "refus:" + m.getContent() + "@" + std::to_string(ms(now())) + " "; }
            void handleTimeout() override { log += "timeout@" + std::to_string(ms(now())) + " "; }
        };
        Via* via = nullptr; Puppet* broker = nullptr;
        Node nb("courtier", [&](Agent* a) {
            a->addBehaviour(broker = new Puppet(a, "courtier"));
            broker->on = [](Puppet& me, const ACLMessage& m) {
                if (m.getPerformative() == Perf::CANCEL) me.reply(m, Perf::FAILURE, "(unknown-conversation)");
            };
        });
        Node na("alice", [&](Agent* a) { a->addBehaviour(via = new Via(a)); });
        SimExecutor sim(sim_options());
        sim.add(nb); sim.add(na);
        sim.schedule(at(100), [&] { via->cancel(); });
        sim.runUntil(at(20000));
        check(via->log == "refus:(unknown-conversation)@102 " && via->done(),
              "Brokering : FAILURE (unknown-conversation) au CANCEL finit la conversation (" + via->log + ")");
    }
    {
        // Messages non réclamés jetés : compteur de l'agent et rappel facultatif.
        struct Idle : Behaviour {   // garde l'agent en vie, ne lit rien
            Idle(Agent* a) : Behaviour(a) { a->mailbox("bob"); }
            void action() override { block(); }
            bool done() override { return false; }
        };
        std::string gone;
        Node nb("bob", [&](Agent* a) {
            a->setUnclaimedLimit(3);
            a->setDroppedHandler([&](const std::string& box, const ACLMessage& m) { gone += box + ":" + m.getContent() + " "; });
            a->addBehaviour(new Idle(a));
        });
        Puppet* eve = nullptr;
        Node ne("eve", [&](Agent* a) { a->addBehaviour(eve = new Puppet(a, "eve")); });
        SimExecutor sim(sim_options());
        sim.add(nb); sim.add(ne);
        sim.schedule(at(10), [&] {
            for (int i = 1; i <= 5; ++i) {
                ACLMessage m(Perf::INFORM);
                m.setSender(AgentIdentifier{"eve"});
                m.setContent("m" + std::to_string(i));
                ne.transport().send("bob", m);
            }
        });
        sim.runUntil(at(100));
        check(nb.droppedMessages() == 2 && gone == "bob:m1 bob:m2 ",
              "Agent::droppedMessages() compte les messages jetés ; le rappel les reçoit, dans l'ordre (" + gone + ")");
        check(ne.droppedMessages() == 0, "aucun message jeté chez un agent qui lit les siens");
    }
    {
        // Abonné d'une version précédente : son CANCEL n'a pas de :reply-with.
        // Sans dernier message à lui donner, rien ne lui est envoyé : il
        // prendrait une confirmation vide pour une notification.
        struct Quiet : SubscribeParticipant {
            Quiet(Agent* a) : SubscribeParticipant(a, "sensor", 0) {}
            bool handleSubscribe(const ACLMessage&) override { return true; }
        };
        Quiet* quiet = nullptr; Puppet* old = nullptr;
        Node ns("sensor", [&](Agent* a) { a->addBehaviour(quiet = new Quiet(a)); });
        Node no("ancien", [&](Agent* a) { a->addBehaviour(old = new Puppet(a, "ancien")); });
        SimExecutor sim(sim_options());
        sim.add(ns); sim.add(no);
        auto say = [&](Perf p, const std::string& reply_with) {
            ACLMessage m(p);
            m.setSender(AgentIdentifier{"ancien"});
            m.addReceiver(AgentIdentifier{"sensor"});
            m.setConversationId("snp-ancien-1-1");
            m.setProtocol("fipa-subscribe");
            m.setReplyWith(reply_with);
            no.transport().send("sensor", m);
        };
        sim.schedule(at(10), [&] { say(Perf::SUBSCRIBE, "sub-1"); });
        sim.schedule(at(20), [&] { say(Perf::CANCEL, ""); });
        sim.schedule(at(30), [&] { say(Perf::SUBSCRIBE, "sub-2"); });
        sim.schedule(at(40), [&] { say(Perf::CANCEL, "cancel-snp-ancien-1-1"); });
        sim.runUntil(at(200));
        check(old->log == "agree@12 agree@32 inform@42 " && quiet->subscriberCount() == 0,
              "CANCEL sans :reply-with : pas de confirmation vide ; avec : INFORM (" + old->log + ")");
    }
}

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
    test_irregular();
    test_give_up_and_not_sent();
    test_long_deadline();
    std::cout << "\n=== " << g_ok << " OK, " << g_fail << " FAIL ===\n";
    return g_fail == 0 ? 0 : 1;
}
