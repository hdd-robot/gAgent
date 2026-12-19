/*
 * test_brokering.cpp - Protocoles FIPA Brokering (SC00033H) et Recruiting (SC00034H)
 *
 * Tout en simulation (SimExecutor, 1 ms par trajet), avec le DF par messages
 * FIPA et son annuaire en mémoire :
 *   - contenu d'un PROXY : écriture, lecture, message ACL en terme SL ;
 *   - :reply-to suivi par les participants (Request, Subscribe) ;
 *   - brokering et recruiting : un agent, plusieurs, aucun, refus, échec d'un
 *     agent, délais, annulation, destinataire désigné, conversations
 *     simultanées ;
 *   - courtier : annulation qu'un agent refuse, ou que son résultat croise ;
 *   - recruteur : l'initiateur fait partie des agents choisis ;
 *   - trace : le même scénario rejoué donne la même suite d'événements.
 */

#include <gagent/core/Agent.hpp>
#include <gagent/core/Behaviour.hpp>
#include <gagent/core/Executor.hpp>
#include <gagent/fipa/Agents.hpp>
#include <gagent/fipa/Client.hpp>
#include <gagent/protocols/Brokering.hpp>
#include <gagent/protocols/Recruiting.hpp>
#include <gagent/protocols/Request.hpp>
#include <gagent/protocols/SubscribeNotify.hpp>

#include <chrono>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <vector>

using namespace gagent;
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
static std::int64_t ms(time::TimePoint t) { return time::toMicros(t) / 1000; }
static time::TimePoint at(std::int64_t t_ms) { return time::fromMicros(t_ms * 1000); }

// -- Trace --------------------------------------------------------------------------

using Trace = std::vector<std::string>;
static Trace* g_trace = nullptr;
static void note(const std::string& who, const std::string& what)
{
    if (g_trace)
        g_trace->push_back(std::to_string(ms(time::currentClock().now())) + " " + who + " " + what);
}
/** Les événements de `who`, sans leur date, séparés par " | ". */
static std::string events(const Trace& t, const std::string& who)
{
    std::string out;
    for (const auto& line : t) {
        const auto a = line.find(' ');
        const auto b = line.find(' ', a + 1);
        if (line.substr(a + 1, b - a - 1) != who) continue;
        out += (out.empty() ? "" : " | ") + line.substr(b + 1);
    }
    return out;
}
static std::string joined(const Trace& t)
{
    std::string out;
    for (const auto& line : t) out += line + "\n";
    return out;
}

// -- Agents de test -------------------------------------------------------------------

/** Exécute chaque étape à son instant virtuel, sur le thread de l'agent. */
struct Script : Behaviour {
    std::vector<std::pair<std::int64_t, std::function<void()>>> steps;
    std::size_t next = 0;
    using Behaviour::Behaviour;
    void action() override {
        while (next < steps.size() && ms(now()) >= steps[next].first) steps[next++].second();
        if (next < steps.size()) blockUntil(at(steps[next].first));
    }
    bool done() override { return next >= steps.size(); }
};

class Node : public Agent {
public:
    using Setup = std::function<void(Agent*)>;
    explicit Node(std::string name, Setup s = nullptr) : s_(std::move(s)) { setAgentName(name); }
    void setup() override {
        if (s_) s_(this);
        if (pending_.empty()) return;
        auto* s = new Script(this);
        s->steps = pending_;
        addBehaviour(s);
    }
    /** Étape à jouer à t_ms ; avant sim.add(). */
    void at_ms(std::int64_t t_ms, std::function<void()> fn) { pending_.emplace_back(t_ms, std::move(fn)); }
private:
    Setup s_;
    std::vector<std::pair<std::int64_t, std::function<void()>>> pending_;
};

static SimExecutor::Options options()
{
    SimExecutor::Options o;
    o.seed = 7;
    o.default_link.delay = laws::constant(1ms);
    return o;
}

/** Un agent de service : répond aux REQUEST selon son humeur. */
class Worker : public RequestParticipant {
public:
    enum class Mood { Ok, Fail, Mute };
    Worker(Agent* ag, const std::string& name, Mood mood)
        : RequestParticipant(ag, name, 0), mood_(mood) {}

    Decision decide(const ACLMessage&) override {
        return mood_ == Mood::Mute ? Decision::Defer : Decision::Reply;
    }
    void handleDeferred(const ACLMessage& req) override { note(my_name_, "garde " + req.getContent()); }
    bool handleCancel(const ACLMessage& c) override {
        note(my_name_, "annule");
        return confirmCancel(c.getConversationId());
    }
    ACLMessage handleRequest(const ACLMessage& req) override {
        note(my_name_, "recoit " + req.getContent() + " de " + req.getSender().name);
        ACLMessage r = req.createReply(mood_ == Mood::Ok ? P::INFORM : P::FAILURE);
        r.setContent(mood_ == Mood::Ok ? req.getContent() + " fait par " + my_name_ : "bloque");
        return r;
    }
private:
    Mood mood_;
};

/** Note tout message que personne ne réclame. */
struct Collector : Behaviour {
    std::string me;
    Collector(Agent* a, std::string name) : Behaviour(a), me(std::move(name)) { listen(me); }
    void action() override {
        while (auto m = receiveUnclaimed())
            note(me, ACLMessage::performativeToString(m->getPerformative()) + " de " +
                         m->getSender().name + " : " + m->getContent());
        block();
    }
    bool done() override { return false; }
};

/** Initiateur qui note chaque étape. */
template <class Base>
struct Recorder : Base {
    std::string tag;
    Recorder(Agent* ag, const std::string& me, const std::string& proxy, sl::Node targets, ACLMessage act,
             std::string tag_, int timeout_ms = 1000, int result_timeout_ms = -1)
        : Base(ag, me, proxy, std::move(targets), std::move(act), timeout_ms, result_timeout_ms)
        , tag(std::move(tag_)) {}

    static std::string reason(const ACLMessage& m) { return fipa::readReply(m).error.toString(); }
    void handleAgree(const ACLMessage&) override            { note(tag, "agree"); }
    void handleRefuse(const ACLMessage& m) override         { note(tag, "refuse " + reason(m)); }
    void handleNotUnderstood(const ACLMessage& m) override  { note(tag, "not-understood " + reason(m)); }
    void handleNoMatch(const ACLMessage& m) override        { note(tag, "no-match " + reason(m)); }
    void handleProxyFailure(const ACLMessage& m) override   { note(tag, "proxy-failure " + reason(m)); }
    void handleTargets(const std::vector<AgentIdentifier>& t) override {
        std::string names;
        for (const auto& a : t) names += (names.empty() ? "" : ",") + a.name;
        note(tag, "targets " + names);
    }
    void handleReply(const std::string& target, const ACLMessage& r) override {
        note(tag, "reply " + target + " " + ACLMessage::performativeToString(r.getPerformative()) +
                      " " + r.getContent());
    }
    void handleBrokeringFailure(const std::string& target, const ACLMessage& m) override {
        note(tag, "brokering-failure " + target + " " + reason(m));
    }
    void handleAllReplies() override                        { note(tag, "fini"); }
    void handleTimeout() override                           { note(tag, "timeout"); }
    void handleCancelConfirmed(const ACLMessage& m) override { note(tag, "annulation confirmee par " + m.getSender().name); }
    void handleCancelRefused(const ACLMessage&) override    { note(tag, "annulation refusee"); }
};
using Brokered  = Recorder<BrokeringInitiator>;
using Recruited = Recorder<RecruitingInitiator>;

static ACLMessage request(const std::string& content)
{
    ACLMessage act(P::REQUEST);
    act.setContent(content);
    act.setProtocol("fipa-request");
    return act;
}
static sl::Node skilled(const std::string& skill, Which which = Which::All)
{
    return registeredAgents(fipa::DfAgentDescription().skill(skill), which);
}

/** Courtier qui refuse ce que demande "mallory". */
struct PickyBroker : BrokeringParticipant {
    using BrokeringParticipant::BrokeringParticipant;
    bool acceptProxy(const ACLMessage& proxy, const Proxy& content, fipa::Error& why) override {
        if (proxy.getSender().name == "mallory") { why = fipa::Error::refuse("unauthorised"); return false; }
        return BrokeringParticipant::acceptProxy(proxy, content, why);
    }
};

/**
 * Le monde commun : le DF, quatre agents de service, un courtier, un
 * recruteur. w1 et w2 savent "porte", w3 "fenetre" (et échoue), w4 "coffre"
 * (et ne répond pas). Les inscriptions sont faites à 20 ms.
 */
struct World {
    std::shared_ptr<fipa::MemoryDfDirectory> dir = std::make_shared<fipa::MemoryDfDirectory>();
    fipa::DfAgent df{dir};
    std::vector<std::unique_ptr<Node>> nodes;
    BrokeringParticipant*  broker = nullptr;
    RecruitingParticipant* recruiter = nullptr;

    Node& add(const std::string& name, Node::Setup setup = nullptr) {
        nodes.push_back(std::make_unique<Node>(name, std::move(setup)));
        return *nodes.back();
    }
    Node& worker(const std::string& name, const std::string& skill, Worker::Mood mood) {
        Node& n = add(name, [name, mood](Agent* a) { a->addBehaviour(new Worker(a, name, mood)); });
        Node* self = &n;
        n.at_ms(5, [self, name, skill] {
            fipa::FipaDF(self, name).registerAgent(fipa::DfAgentDescription::of(name).skill(skill));
        });
        return n;
    }

    World() {
        worker("w1", "porte", Worker::Mood::Ok);
        worker("w2", "porte", Worker::Mood::Ok);
        worker("w3", "fenetre", Worker::Mood::Fail);
        worker("w4", "coffre", Worker::Mood::Mute);
        add("courtier", [this](Agent* a) {
            a->languages().add(sl::language());
            ProxyParticipant::Options o;
            o.sub_timeout_ms = 200;
            o.tick_ms = 0;
            a->addBehaviour(broker = new PickyBroker(a, "courtier", o));
        });
        add("recruteur", [this](Agent* a) {
            a->languages().add(sl::language());
            ProxyParticipant::Options o;
            o.tick_ms = 0;
            a->addBehaviour(recruiter = new RecruitingParticipant(a, "recruteur", o));
        });
        // Un courtier dont le DF ne répond pas.
        add("isole", [](Agent* a) {
            ProxyParticipant::Options o;
            o.df = "absent";
            o.df_timeout_ms = 100;
            o.tick_ms = 0;
            a->addBehaviour(new BrokeringParticipant(a, "isole", o));
        });
    }

    Trace run(std::int64_t until_ms) {
        Trace trace;
        g_trace = &trace;
        {
            SimExecutor sim(options());
            sim.add(df);
            for (auto& n : nodes) sim.add(*n);
            sim.runUntil(at(until_ms));
        }
        g_trace = nullptr;
        return trace;
    }
};

// -- Contenu --------------------------------------------------------------------------

static void test_content()
{
    std::cout << "\n--- Contenu d'un PROXY ---\n";
    ACLMessage act(P::REQUEST);
    act.setSender(AgentIdentifier{"courtier"});
    act.setContent("((action x (dire \"bonjour\" a\\b)))");
    act.setLanguage("fipa-sl");
    act.setOntology("mon ontologie");
    act.setProtocol("fipa-request");
    act.setReplyWith("r1");
    act.setReplyBy("20261219T104000000Z");
    act.addReplyTo(AgentIdentifier{"dave"});
    act.setUserParameter("X-priorite", "5");

    Proxy p;
    p.targets = skilled("porte");
    p.act = act;
    const std::string text = proxyContent(p, "courtier");
    same(text,
         "((all ?x (registered (df-agent-description :name ?x :services (set "
         "(service-description :name porte :type skill))))) "
         "(action (agent-identifier :name courtier) (request :sender (agent-identifier :name courtier) "
         ":content \"((action x (dire \\\"bonjour\\\" a\\b)))\" :language fipa-sl "
         ":ontology \"mon ontologie\" :protocol fipa-request :reply-with r1 "
         ":reply-by 20261219T104000000Z :reply-to (set (agent-identifier :name dave)) :X-priorite \"5\")) "
         "true)",
         "contenu écrit en SL : agents visés, acte, condition");

    auto back = readProxyContent(text);
    check(back.has_value(), "contenu relu");
    if (back) {
        same(back->act.toString(), act.toString(), "l'acte relu est le même message");
        check(back->targets == p.targets && back->condition.kind == sl::Node::Kind::True,
              "agents visés et condition relus");
        same(proxyContent(*back, "courtier"), text, "réécrit à l'identique");
    }

    auto t = readTargets(skilled("porte", Which::Any));
    check(t && t->which == Which::Any && t->models.size() == 1 && t->agents.empty() &&
          t->models[0].find("porte") && t->models[0].name.name.empty(),
          "any : un modèle, sans nom");
    t = readTargets(namedAgents({"bob", "carol"}, Which::The));
    check(t && t->which == Which::The && t->models.empty() && t->agents.size() == 2 &&
          t->agents[0].name == "bob" && t->agents[1].name == "carol", "iota sur des agents nommés");
    same(sl::print(namedAgents({"bob", "carol"})),
         "(all ?x (or (= ?x (agent-identifier :name bob)) (= ?x (agent-identifier :name carol))))",
         "agents nommés écrits en SL");
    auto mixed = sl::single("((all ?y (or (registered (df-agent-description :name ?y :languages (set fipa-sl)))"
                            " (= (agent-identifier :name bob) ?y))))");
    t = mixed ? readTargets(*mixed) : std::nullopt;
    check(t && t->models.size() == 1 && t->models[0].languages.size() == 1 && t->agents.size() == 1,
          "or : un modèle et un agent nommé");
    auto bad = sl::single("((all ?x (p ?x)))");
    check(bad && !readTargets(*bad), "formule inconnue refusée");
    check(!readProxyContent("((all ?x (p ?x)) (action a (request :content x)) true)"),
          "contenu aux agents illisibles refusé");
    check(!readProxyContent("(" + sl::print(skilled("porte")) + " (action a (bonjour :content x)))"),
          "contenu dont l'acte n'est pas un message refusé");
    check(readProxyContent("(" + sl::print(skilled("porte")) + " (action a (inform :content x)))").has_value(),
          "la condition est facultative");

    same(proxyDoneContent("courtier", {AgentIdentifier{"w1"}, AgentIdentifier{"w2"}}),
         "((done (action (agent-identifier :name courtier) (proxy (set (agent-identifier :name w1) "
         "(agent-identifier :name w2))))))",
         "INFORM de transmission écrit en SL");
    auto done = readProxyDone(proxyDoneContent("courtier", {AgentIdentifier{"w1"}, AgentIdentifier{"w2"}}));
    check(done && done->size() == 2 && (*done)[1].name == "w2", "INFORM de transmission relu");
    check(!readProxyDone("((done (action a (autre))))"), "autre INFORM : pas une transmission");

    // Le PROXY entier fait l'aller-retour par le lecteur ACL.
    ACLMessage proxy(P::PROXY);
    proxy.setSender(AgentIdentifier{"alice"});
    proxy.addReceiver(AgentIdentifier{"courtier"});
    proxy.setContent(text);
    proxy.setLanguage("fipa-sl");
    proxy.setProtocol(FIPA_BROKERING);
    proxy.setConversationId("brk-alice-1");
    auto parsed = ACLMessage::parse(proxy.toString());
    check(parsed && parsed->getPerformative() == P::PROXY && parsed->getContent() == text &&
          parsed->getProtocol() == "fipa-brokering", "PROXY : aller-retour ACL");

    check(actExpectsReply(P::REQUEST) && actExpectsReply(P::QUERY_REF) && !actExpectsReply(P::INFORM),
          "actes qui appellent une réponse");
    bool thrown = false;
    try { namedAgents({}); } catch (const std::invalid_argument&) { thrown = true; }
    check(thrown, "namedAgents sans agent : exception");
}

// -- :reply-to dans les participants ------------------------------------------------------

static void test_reply_to()
{
    std::cout << "\n--- :reply-to : les réponses vont aux agents désignés ---\n";

    struct Ask : RequestInitiator {
        bool designate;
        Ask(Agent* a, const std::string& me, const std::string& target, const std::string& content,
            bool designate_)
            : RequestInitiator(a, me, target, content, "", 100), designate(designate_) {}
        void prepareRequest(ACLMessage& req) override {
            if (!designate) return;
            req.addReplyTo(AgentIdentifier{"carol"});
            req.addReplyTo(AgentIdentifier{"dave"});
        }
        void handleInform(const ACLMessage& m) override { note(my_name_, "inform " + m.getContent()); }
        void handleAgree(const ACLMessage&) override    { note(my_name_, "agree"); }
        void handleTimeout() override                   { note(my_name_, "timeout"); }
    };
    struct Agreeing : Worker {
        using Worker::Worker;
        bool prepareAgree(const ACLMessage&) override { return true; }
    };
    struct News : SubscribeParticipant {
        News(Agent* a) : SubscribeParticipant(a, "bob", 0) {}
        bool handleSubscribe(const ACLMessage&) override { return true; }
    };
    struct Sub : SubscribeInitiator {
        Sub(Agent* a) : SubscribeInitiator(a, "alice", "bob", "meteo", "", 100) {}
        void prepareSubscribe(ACLMessage& s) override { s.addReplyTo(AgentIdentifier{"carol"}); }
        void handleNotify(const ACLMessage& m) override { note("alice", "notify " + m.getContent()); }
    };

    News* news = nullptr;
    Node alice("alice"), erin("erin");
    Node bob("bob", [&](Agent* a) {
        a->addBehaviour(new Agreeing(a, "bob", Worker::Mood::Ok));
        a->addBehaviour(news = new News(a));
    });
    Node carol("carol", [](Agent* a) { a->addBehaviour(new Collector(a, "carol")); });
    Node dave("dave", [](Agent* a) { a->addBehaviour(new Collector(a, "dave")); });
    alice.at_ms(10, [&] { alice.addBehaviour(new Ask(&alice, "alice", "bob", "t1", true)); });
    erin.at_ms(10, [&] { erin.addBehaviour(new Ask(&erin, "erin", "bob", "t2", false)); });
    alice.at_ms(200, [&] { alice.addBehaviour(new Sub(&alice)); });
    bob.at_ms(250, [&] { news->notify("soleil"); });

    Trace trace;
    g_trace = &trace;
    {
        SimExecutor sim(options());
        for (Node* n : {&alice, &bob, &carol, &dave, &erin}) sim.add(*n);
        sim.runUntil(at(400));
    }
    g_trace = nullptr;

    same(events(trace, "carol"),
         "agree de bob :  | inform de bob : t1 fait par bob | agree de bob :  | inform de bob : soleil",
         "carol, désignée, reçoit AGREE, le résultat, et les notifications de l'abonnement");
    same(events(trace, "dave"), "agree de bob :  | inform de bob : t1 fait par bob",
         "dave, désigné lui aussi, reçoit les mêmes réponses à la demande");
    same(events(trace, "alice"), "timeout",
         "alice, qui a désigné d'autres agents, ne reçoit rien");
    same(events(trace, "erin"), "agree | inform t2 fait par bob",
         "sans :reply-to, la réponse revient à l'expéditeur");
}

// -- Brokering ------------------------------------------------------------------------

static Trace brokering_scenario()
{
    World w;
    Node& alice = w.add("alice");
    Node& bob   = w.add("bob", [](Agent* ag) { ag->addBehaviour(new Collector(ag, "bob")); });
    Node& mallory = w.add("mallory");
    Node* a = &alice;
    Node* b = &bob;
    Node* m = &mallory;
    Brokered* muted = nullptr;

    // Un seul agent (any), tous (all), aucun.
    alice.at_ms(100, [a] { a->addBehaviour(new Brokered(a, "alice", "courtier", skilled("porte", Which::Any), request("ouvre"), "un")); });
    alice.at_ms(200, [a] { a->addBehaviour(new Brokered(a, "alice", "courtier", skilled("porte"), request("ferme"), "tous")); });
    alice.at_ms(300, [a] { a->addBehaviour(new Brokered(a, "alice", "courtier", skilled("inconnu"), request("x"), "aucun")); });
    // iota : deux agents conviennent, donc aucun.
    alice.at_ms(320, [a] { a->addBehaviour(new Brokered(a, "alice", "courtier", skilled("porte", Which::The), request("x"), "iota2")); });
    alice.at_ms(340, [a] { a->addBehaviour(new Brokered(a, "alice", "courtier", skilled("fenetre", Which::The), request("lave"), "iota1")); });
    // Refus : condition, acte, décision du courtier.
    alice.at_ms(400, [a] {
        auto* i = new Brokered(a, "alice", "courtier", skilled("porte"), request("x"), "condition");
        i->setCondition(sl::atom("jour"));
        a->addBehaviour(i);
    });
    alice.at_ms(420, [a] {
        ACLMessage cfp(P::CFP);
        cfp.setContent("x");
        a->addBehaviour(new Brokered(a, "alice", "courtier", skilled("porte"), cfp, "cfp"));
    });
    mallory.at_ms(440, [m] { m->addBehaviour(new Brokered(m, "mallory", "courtier", skilled("porte"), request("x"), "mallory")); });
    // PROXY illisible.
    alice.at_ms(460, [a] {
        struct Garbled : Brokered {
            using Brokered::Brokered;
            void prepareProxy(ACLMessage& p) override { p.setContent("((n'importe quoi"); }
        };
        a->addBehaviour(new Garbled(a, "alice", "courtier", skilled("porte"), request("x"), "illisible"));
    });
    // Du SL bien formé, qui n'est pas un contenu de PROXY.
    alice.at_ms(480, [a] {
        struct Other : Brokered {
            using Brokered::Brokered;
            void prepareProxy(ACLMessage& p) override { p.setContent("((p a))"); }
        };
        a->addBehaviour(new Other(a, "alice", "courtier", skilled("porte"), request("x"), "autre"));
    });
    // Agents nommés, sans DF ; l'un échoue.
    alice.at_ms(500, [a] { a->addBehaviour(new Brokered(a, "alice", "courtier", namedAgents({"w3", "w1"}), request("lave"), "nommes")); });
    // Acte sans réponse : transmis, et c'est fini.
    alice.at_ms(600, [a] {
        ACLMessage inf(P::INFORM);
        inf.setContent("il pleut");
        a->addBehaviour(new Brokered(a, "alice", "courtier", namedAgents({"bob"}), inf, "inform"));
    });
    // Délais : l'agent ne répond pas au courtier ; personne ne répond au PROXY ; DF muet.
    alice.at_ms(700, [a] { a->addBehaviour(new Brokered(a, "alice", "courtier", skilled("coffre"), request("compte"), "muet")); });
    alice.at_ms(1000, [a] { a->addBehaviour(new Brokered(a, "alice", "personne", skilled("porte"), request("x"), "absent", 100)); });
    alice.at_ms(1200, [a] { a->addBehaviour(new Brokered(a, "alice", "isole", skilled("porte"), request("x"), "sans-df")); });
    // Annulation : w4 garde la demande, alice annule, le courtier annule w4 puis confirme.
    alice.at_ms(1500, [a, &muted] { a->addBehaviour(muted = new Brokered(a, "alice", "courtier", skilled("coffre"), request("garde"), "annule")); });
    alice.at_ms(1550, [&muted] { note("annule", muted->cancel() ? "cancel" : "cancel impossible"); });
    // Conversations simultanées : deux d'alice et une de bob, au même instant.
    alice.at_ms(2000, [a] {
        a->addBehaviour(new Brokered(a, "alice", "courtier", skilled("porte"), request("a1"), "sim-a1"));
        a->addBehaviour(new Brokered(a, "alice", "courtier", skilled("fenetre"), request("a2"), "sim-a2"));
    });
    bob.at_ms(2000, [b] { b->addBehaviour(new Brokered(b, "bob", "courtier", skilled("porte", Which::Any), request("b1"), "sim-b1")); });

    std::size_t left = 99;
    alice.at_ms(2400, [&] { left = w.broker->pendingCount(); });
    Trace t = w.run(2500);
    t.push_back("2500 courtier conversations " + std::to_string(left));
    return t;
}

static void test_brokering()
{
    std::cout << "\n--- Brokering ---\n";
    const Trace t = brokering_scenario();
    if (std::getenv("GAGENT_TRACE")) std::cout << joined(t);

    same(events(t, "un"), "agree | targets w1 | reply w1 inform ouvre fait par w1 | fini",
         "any : un seul agent, sa réponse relayée");
    same(events(t, "tous"),
         "agree | targets w1,w2 | reply w1 inform ferme fait par w1 | reply w2 inform ferme fait par w2 | fini",
         "all : les deux agents, leurs réponses relayées");
    same(events(t, "aucun"), "agree | no-match failure-no-match", "aucun agent : failure-no-match");
    same(events(t, "iota2"), "agree | no-match failure-no-match", "iota avec deux agents : aucun");
    same(events(t, "iota1"), "agree | targets w3 | reply w3 failure bloque | fini",
         "iota avec un agent ; son échec est relayé tel quel");
    same(events(t, "condition"), "refuse unsupported-condition", "condition autre que true : refus par défaut");
    same(events(t, "cfp"), "refuse (unsupported-act cfp)", "acte que le courtier ne sait pas relayer : refus");
    same(events(t, "mallory"), "refuse unauthorised", "refus décidé par acceptProxy()");
    check(events(t, "illisible").find("not-understood (internal-error \"(invalid-content syntax") == 0,
          "PROXY mal formé : NOT_UNDERSTOOD de la langue fipa-sl");
    same(events(t, "autre"), "not-understood (unrecognised-value content)",
         "SL bien formé qui n'est pas un contenu de PROXY : NOT_UNDERSTOOD");
    same(events(t, "nommes"),
         "agree | targets w3,w1 | reply w3 failure bloque | reply w1 inform lave fait par w1 | fini",
         "agents nommés, sans recherche au DF");
    same(events(t, "inform"), "agree | targets bob | fini", "acte sans réponse : fini à la transmission");
    check(events(t, "bob").find("inform de courtier : il pleut") == 0, "l'INFORM est arrivé à bob, au nom du courtier");
    same(events(t, "muet"), "agree | targets w4 | brokering-failure w4 (failure-brokering w4 timeout) | fini",
         "agent muet : failure-brokering au bout du délai du courtier");
    same(events(t, "absent"), "timeout", "courtier absent : délai de l'initiateur");
    same(events(t, "sans-df"), "agree | proxy-failure (failure-proxy timeout)", "DF muet : failure-proxy");
    same(events(t, "annule"), "agree | targets w4 | cancel | annulation confirmee par courtier",
         "annulation : confirmée par le courtier");
    check(events(t, "w4").find("garde garde | annule") != std::string::npos,
          "annulation : le courtier a annulé sa conversation avec w4");
    same(events(t, "sim-a1"),
         "agree | targets w1,w2 | reply w1 inform a1 fait par w1 | reply w2 inform a1 fait par w2 | fini",
         "simultanées : la première d'alice ne reçoit que ses réponses");
    same(events(t, "sim-a2"), "agree | targets w3 | reply w3 failure bloque | fini",
         "simultanées : la seconde d'alice aussi");
    same(events(t, "sim-b1"), "agree | targets w1 | reply w1 inform b1 fait par w1 | fini",
         "simultanées : celle de bob aussi");
    check(events(t, "w1").find("recoit ouvre de courtier") == 0, "l'agent reçoit l'acte du courtier");
    same(events(t, "courtier"), "conversations 0", "à la fin, le courtier n'a plus de conversation ouverte");

    const Trace again = brokering_scenario();
    check(!t.empty() && joined(t) == joined(again), "trace identique d'une exécution à l'autre ("
          + std::to_string(t.size()) + " événements)");
}

// -- Recruiting -------------------------------------------------------------------------

static Trace recruiting_scenario()
{
    World w;
    Node& alice = w.add("alice");
    Node& bob   = w.add("bob");
    Node& dave  = w.add("dave", [](Agent* ag) { ag->addBehaviour(new Collector(ag, "dave")); });
    (void)dave;
    Node* a = &alice;
    Node* b = &bob;
    Recruited* muted = nullptr;
    Recruited* early = nullptr;

    alice.at_ms(100, [a] { a->addBehaviour(new Recruited(a, "alice", "recruteur", skilled("porte", Which::Any), request("ouvre"), "un")); });
    alice.at_ms(200, [a] { a->addBehaviour(new Recruited(a, "alice", "recruteur", skilled("porte"), request("ferme"), "tous")); });
    alice.at_ms(300, [a] { a->addBehaviour(new Recruited(a, "alice", "recruteur", skilled("inconnu"), request("x"), "aucun")); });
    alice.at_ms(400, [a] {
        auto* i = new Recruited(a, "alice", "recruteur", skilled("porte"), request("x"), "condition");
        i->setCondition(sl::atom("jour"));
        a->addBehaviour(i);
    });
    // Échec d'un agent : il arrive directement.
    alice.at_ms(500, [a] { a->addBehaviour(new Recruited(a, "alice", "recruteur", skilled("fenetre"), request("lave"), "echec")); });
    // Destinataire désigné : les réponses vont à dave.
    alice.at_ms(600, [a] {
        ACLMessage act = request("peins");
        act.addReplyTo(AgentIdentifier{"dave"});
        a->addBehaviour(new Recruited(a, "alice", "recruteur", skilled("porte"), act, "designe"));
    });
    // Désignés : dave et alice ; alice attend donc aussi les réponses.
    alice.at_ms(650, [a] {
        ACLMessage act = request("vernis");
        act.addReplyTo(AgentIdentifier{"dave"});
        act.addReplyTo(AgentIdentifier{"alice"});
        a->addBehaviour(new Recruited(a, "alice", "recruteur", skilled("porte", Which::Any), act, "deux"));
    });
    // Délais : l'agent ne répond pas ; le recruteur n'existe pas.
    alice.at_ms(700, [a] { a->addBehaviour(new Recruited(a, "alice", "recruteur", skilled("coffre"), request("compte"), "muet", 1000, 150)); });
    alice.at_ms(1000, [a] { a->addBehaviour(new Recruited(a, "alice", "personne", skilled("porte"), request("x"), "absent", 100)); });
    // Annulation après la transmission : CANCEL va à w4, qui confirme.
    alice.at_ms(1500, [a, &muted] { a->addBehaviour(muted = new Recruited(a, "alice", "recruteur", skilled("coffre"), request("garde"), "annule")); });
    alice.at_ms(1550, [&muted] { note("annule", muted->cancel() ? "cancel" : "cancel impossible"); });
    // Annulation avant la transmission : CANCEL va au recruteur, pendant sa recherche.
    alice.at_ms(1700, [a, &early] {
        a->addBehaviour(early = new Recruited(a, "alice", "recruteur", skilled("porte"), request("tard"), "tot"));
    });
    alice.at_ms(1701, [&early] { note("tot", early->cancel() ? "cancel" : "cancel impossible"); });
    // Conversations simultanées.
    alice.at_ms(2000, [a] {
        a->addBehaviour(new Recruited(a, "alice", "recruteur", skilled("porte"), request("a1"), "sim-a1"));
        a->addBehaviour(new Recruited(a, "alice", "recruteur", skilled("fenetre"), request("a2"), "sim-a2"));
    });
    bob.at_ms(2000, [b] { b->addBehaviour(new Recruited(b, "bob", "recruteur", skilled("porte", Which::Any), request("b1"), "sim-b1")); });
    // Acte qui ouvre un échange long : refusé, comme par le courtier.
    alice.at_ms(2200, [a] {
        ACLMessage cfp(P::CFP);
        cfp.setContent("x");
        a->addBehaviour(new Recruited(a, "alice", "recruteur", skilled("porte"), cfp, "cfp"));
    });
    // PROXY sans champ :protocol : le recruteur le prend quand même.
    alice.at_ms(2250, [a] {
        struct Bare : Recruited {
            using Recruited::Recruited;
            void prepareProxy(ACLMessage& p) override { p.setProtocol(""); }
        };
        a->addBehaviour(new Bare(a, "alice", "recruteur", skilled("porte", Which::Any), request("nu"), "sans-protocole"));
    });

    std::size_t left = 99;
    alice.at_ms(2400, [&] { left = w.recruiter->pendingCount(); });
    Trace t = w.run(2500);
    t.push_back("2500 recruteur conversations " + std::to_string(left));
    return t;
}

static void test_recruiting()
{
    std::cout << "\n--- Recruiting ---\n";
    const Trace t = recruiting_scenario();
    if (std::getenv("GAGENT_TRACE")) std::cout << joined(t);

    same(events(t, "un"), "agree | targets w1 | reply w1 inform ouvre fait par w1 | fini",
         "any : un seul agent, qui répond directement");
    same(events(t, "tous"),
         "agree | targets w1,w2 | reply w1 inform ferme fait par w1 | reply w2 inform ferme fait par w2 | fini",
         "all : les deux agents répondent directement");
    same(events(t, "aucun"), "agree | no-match failure-no-match", "aucun agent : failure-no-match");
    same(events(t, "condition"), "refuse unsupported-condition", "condition autre que true : refus par défaut");
    same(events(t, "echec"), "agree | targets w3 | reply w3 failure bloque | fini", "échec d'un agent, reçu directement");
    same(events(t, "designe"), "agree | targets w1,w2 | fini",
         "destinataire désigné : l'initiateur finit à la transmission");
    same(events(t, "deux"), "agree | targets w1 | reply w1 inform vernis fait par w1 | fini",
         "initiateur parmi les désignés : il attend la réponse");
    same(events(t, "dave"),
         "inform de w1 : peins fait par w1 | inform de w2 : peins fait par w2 | inform de w1 : vernis fait par w1",
         "dave, désigné, reçoit les réponses des agents");
    same(events(t, "muet"), "agree | targets w4 | reply w4 agree  | timeout",
         "agent muet : son AGREE arrive, puis le délai de l'initiateur");
    same(events(t, "absent"), "timeout", "recruteur absent : délai de l'initiateur");
    same(events(t, "annule"), "agree | targets w4 | reply w4 agree  | cancel | annulation confirmee par w4",
         "annulation après la transmission : confirmée par l'agent lui-même");
    same(events(t, "tot"), "cancel | agree | annulation confirmee par recruteur",
         "annulation pendant la recherche : confirmée par le recruteur");
    check(events(t, "w1").find("tard") == std::string::npos, "annulée à temps : l'acte n'est pas parti");
    same(events(t, "cfp"), "refuse (unsupported-act cfp)", "CFP : le recruteur refuse un acte qu'il ne sait pas suivre");
    same(events(t, "sans-protocole"), "agree | targets w1 | reply w1 inform nu fait par w1 | fini",
         "PROXY sans :protocol : servi par la règle de repli");
    same(events(t, "sim-a1"),
         "agree | targets w1,w2 | reply w1 inform a1 fait par w1 | reply w2 inform a1 fait par w2 | fini",
         "simultanées : la première d'alice ne reçoit que ses réponses");
    same(events(t, "sim-a2"), "agree | targets w3 | reply w3 failure bloque | fini",
         "simultanées : la seconde d'alice aussi");
    same(events(t, "sim-b1"), "agree | targets w1 | reply w1 inform b1 fait par w1 | fini",
         "simultanées : celle de bob aussi");
    check(events(t, "w1").find("recoit ouvre de recruteur") == 0, "l'agent reçoit l'acte du recruteur");
    same(events(t, "recruteur"), "conversations 0", "à la fin, le recruteur n'a plus de conversation ouverte");

    const Trace again = recruiting_scenario();
    check(!t.empty() && joined(t) == joined(again), "trace identique d'une exécution à l'autre ("
          + std::to_string(t.size()) + " événements)");
}

// -- Annulation par un courtier : un agent n'annule pas -----------------------------------

/**
 * Garde chaque demande. Sur CANCEL : confirme, refuse, ou ne dit rien, selon
 * `on_cancel`. finishNow() rend le résultat.
 */
struct Keeper : RequestParticipant {
    enum class OnCancel { Confirm, Refuse };
    OnCancel    on_cancel;
    std::string last;
    Keeper(Agent* a, const std::string& n, OnCancel c) : RequestParticipant(a, n, 0), on_cancel(c) {}
    Decision decide(const ACLMessage&) override { return Decision::Defer; }
    void handleDeferred(const ACLMessage& r) override { last = r.getConversationId(); }
    bool handleCancel(const ACLMessage& c) override {
        note(my_name_, on_cancel == OnCancel::Confirm ? "annule" : "refuse d'annuler");
        return on_cancel == OnCancel::Confirm && confirmCancel(c.getConversationId());
    }
    void finishNow() {
        ACLMessage r(P::INFORM);
        r.setContent("fait par " + my_name_);
        note(my_name_, respond(last, r) ? "finit" : "finit trop tard");
    }
};

struct CancelRun { Trace trace; std::size_t left = 99; };

/**
 * alice confie "ouvre" à `agents` par le courtier à 10 ms et annule à 50 ms.
 * Chaque agent de `finish_at` rend son résultat à l'instant donné.
 */
static CancelRun broker_cancel(const std::vector<std::pair<std::string, Keeper::OnCancel>>& agents,
                               const std::map<std::string, std::int64_t>& finish_at)
{
    CancelRun out;
    std::map<std::string, Keeper*> keepers;
    std::vector<std::unique_ptr<Node>> nodes;
    std::vector<std::string> names;
    BrokeringParticipant* broker = nullptr;
    Brokered* init = nullptr;
    for (const auto& [name, mode] : agents) {
        names.push_back(name);
        nodes.push_back(std::make_unique<Node>(name, [&keepers, name = name, mode = mode](Agent* a) {
            a->addBehaviour(keepers[name] = new Keeper(a, name, mode));
        }));
        auto it = finish_at.find(name);
        if (it != finish_at.end())
            nodes.back()->at_ms(it->second, [&keepers, name = name] { keepers[name]->finishNow(); });
    }
    Node courtier("courtier", [&](Agent* a) {
        a->languages().add(sl::language());
        ProxyParticipant::Options o;
        o.tick_ms = 0;
        o.sub_timeout_ms = 200;
        o.sub_result_timeout_ms = 2000;
        a->addBehaviour(broker = new BrokeringParticipant(a, "courtier", o));
        a->addBehaviour(new Collector(a, "courtier"));
    });
    Node alice("alice", [](Agent* a) { a->addBehaviour(new Collector(a, "alice")); });
    alice.at_ms(10, [&] {
        alice.addBehaviour(init = new Brokered(&alice, "alice", "courtier", namedAgents(names),
                                               request("ouvre"), "init", 1000, 3000));
    });
    alice.at_ms(50, [&] { note("init", init->cancel() ? "cancel" : "cancel impossible"); });
    alice.at_ms(3900, [&] { out.left = broker->pendingCount(); });

    g_trace = &out.trace;
    {
        SimExecutor sim(options());
        for (auto& n : nodes) sim.add(*n);
        sim.add(courtier);
        sim.add(alice);
        sim.runUntil(at(4000));
    }
    g_trace = nullptr;
    return out;
}

static void test_broker_cancel()
{
    std::cout << "\n--- Courtier : annulation qu'un agent ne confirme pas ---\n";
    using C = Keeper::OnCancel;
    {
        const CancelRun r = broker_cancel({{"w", C::Refuse}}, {{"w", 100}});
        if (std::getenv("GAGENT_TRACE")) std::cout << joined(r.trace);
        same(joined(r.trace),
             "12 init agree\n12 init targets w\n50 init cancel\n52 w refuse d'annuler\n"
             "54 init annulation refusee\n100 w finit\n102 init reply w inform fait par w\n102 init fini\n",
             "l'agent refuse d'annuler : CANCEL refusé (FAILURE), puis son résultat est relayé");
        check(r.left == 0, "le courtier a fermé la conversation");
    }
    {
        const CancelRun r = broker_cancel({{"w", C::Refuse}}, {{"w", 51}});
        if (std::getenv("GAGENT_TRACE")) std::cout << joined(r.trace);
        same(joined(r.trace),
             "12 init agree\n12 init targets w\n50 init cancel\n51 w finit\n"
             "53 init annulation refusee\n53 init reply w inform fait par w\n53 init fini\n",
             "le résultat croise le CANCEL : CANCEL refusé, le résultat suit, rien n'est perdu");
        check(r.left == 0, "le courtier a fermé la conversation");
    }
    {
        const CancelRun r = broker_cancel({{"w1", C::Confirm}, {"w2", C::Refuse}}, {{"w2", 100}});
        if (std::getenv("GAGENT_TRACE")) std::cout << joined(r.trace);
        same(events(r.trace, "init"),
             "agree | targets w1,w2 | cancel | annulation refusee | "
             "brokering-failure w1 (failure-brokering w1 cancelled) | reply w2 inform fait par w2 | fini",
             "un agent annule, l'autre non : CANCEL refusé, l'agent annulé est signalé, le résultat relayé");
        check(r.left == 0, "le courtier a fermé la conversation");
    }
    {
        const CancelRun r = broker_cancel({{"w1", C::Confirm}, {"w2", C::Confirm}}, {});
        same(events(r.trace, "init"),
             "agree | targets w1,w2 | cancel | annulation confirmee par courtier",
             "tous les agents annulent : une seule confirmation");
        check(r.left == 0, "le courtier a fermé la conversation");
    }
    {
        // w ne répond pas au CANCEL (il le refuse, et son FAILURE est tout
        // ce qu'il dira) : son résultat ne vient jamais.
        const CancelRun r = broker_cancel({{"w", C::Refuse}}, {});
        same(events(r.trace, "init"),
             "agree | targets w | cancel | annulation refusee | "
             "brokering-failure w (failure-brokering w timeout) | fini",
             "annulation refusée puis pas de résultat : failure-brokering au délai du courtier");
        check(events(r.trace, "alice").empty() && events(r.trace, "courtier").empty(),
              "aucun message non réclamé");
    }
}

// -- Recruiting : l'initiateur fait partie des agents choisis ------------------------------

static void test_recruiting_self()
{
    std::cout << "\n--- Recruiting : l'initiateur parmi les agents choisis ---\n";
    Trace trace;
    Recruited* held = nullptr;
    Keeper* own = nullptr;
    Node w("w", [](Agent* a) { a->addBehaviour(new Worker(a, "w", Worker::Mood::Ok)); });
    Node rec("recruteur", [](Agent* a) {
        a->languages().add(sl::language());
        ProxyParticipant::Options o;
        o.tick_ms = 0;
        a->addBehaviour(new RecruitingParticipant(a, "recruteur", o));
    });
    Node alice("alice", [](Agent* a) {
        a->addBehaviour(new Worker(a, "alice", Worker::Mood::Ok));
        a->addBehaviour(new Collector(a, "alice"));
    });
    // carol garde les demandes : son propre CANCEL doit aussi lui revenir.
    Node carol("carol", [&](Agent* a) {
        a->addBehaviour(own = new Keeper(a, "carol", Keeper::OnCancel::Confirm));
        a->addBehaviour(new Collector(a, "carol"));
    });
    alice.at_ms(10, [&] {
        alice.addBehaviour(new Recruited(&alice, "alice", "recruteur", namedAgents({"w", "alice"}),
                                         request("ouvre"), "soi", 500));
    });
    carol.at_ms(100, [&] {
        carol.addBehaviour(held = new Recruited(&carol, "carol", "recruteur", namedAgents({"carol"}),
                                                request("garde"), "garde", 500));
    });
    carol.at_ms(150, [&] { note("garde", held->cancel() ? "cancel" : "cancel impossible"); });

    g_trace = &trace;
    {
        SimExecutor sim(options());
        for (Node* n : {&w, &rec, &alice, &carol}) sim.add(*n);
        sim.runUntil(at(1000));
    }
    g_trace = nullptr;
    if (std::getenv("GAGENT_TRACE")) std::cout << joined(trace);

    same(events(trace, "soi"),
         "agree | targets w,alice | reply alice inform ouvre fait par alice | "
         "reply w inform ouvre fait par w | fini",
         "l'initiateur reçoit sa propre réponse et celle de l'autre agent");
    check(events(trace, "alice").find("recoit ouvre de recruteur") == 0,
          "sa copie de l'acte est arrivée à son RequestParticipant");
    same(events(trace, "garde"),
         "agree | targets carol | reply carol agree  | cancel | annulation confirmee par carol",
         "demande gardée par soi-même : AGREE reçu, CANCEL remis au participant, confirmation reçue");
    check(events(trace, "carol").find("annule") != std::string::npos, "son participant a traité le CANCEL");
    check(own && own->pendingCount() == 0, "plus aucune demande gardée");
}

int main()
{
    std::cout << "=== Brokering et Recruiting ===\n";
    test_content();
    test_reply_to();
    test_brokering();
    test_recruiting();
    test_broker_cancel();
    test_recruiting_self();
    std::cout << "\nRésultat : " << g_ok << " OK, " << g_fail << " FAIL\n";
    return g_fail > 0 ? 1 : 0;
}
