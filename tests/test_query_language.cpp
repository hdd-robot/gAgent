/*
 * test_query_language.cpp - Protocole Query et langues de contenu
 *
 * Temps virtuel, 10 ms par trajet. Les langues annoncées au DF sont testées
 * dans test_platform_watch.
 */

#include <gagent/core/Agent.hpp>
#include <gagent/core/Behaviour.hpp>
#include <gagent/core/Executor.hpp>
#include <gagent/protocols/ContractNet.hpp>
#include <gagent/protocols/Propose.hpp>
#include <gagent/protocols/Query.hpp>
#include <gagent/protocols/Request.hpp>
#include <gagent/protocols/SubscribeNotify.hpp>

#include <chrono>
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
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

struct Node : Agent {
    std::function<void(Agent*)> s;
    Node(const std::string& name, std::function<void(Agent*)> f) : s(std::move(f)) { setAgentName(name); }
    void setup() override { s(this); }
};
static std::string at()
{
    return "@" + std::to_string(time::toMicros(time::currentClock().now()) / 1000) + " ";
}
static void simulate(std::vector<Node*> nodes, std::int64_t until_ms = 20'000)
{
    SimExecutor::Options o;
    o.seed = 3;
    o.default_link.delay = laws::constant(10ms);
    SimExecutor sim(o);
    for (auto* n : nodes) sim.add(*n);
    sim.runUntil(time::fromMicros(until_ms * 1000));
}

// -- Query ----------------------------------------------------------------------

struct Ask : QueryInitiator {
    std::string& log;
    Ask(Agent* a, std::string& l, P kind, const std::string& q, int timeout = 5000)
        : QueryInitiator(a, "alice", "bob", kind, q, "", timeout), log(l) {}
    void handleInform(const ACLMessage& m) override { log += m.getContent() + "/" + m.getProtocol() + at(); }
    void handleRefuse(const ACLMessage&) override { log += "refus" + at(); }
    void handleNotUnderstood(const ACLMessage& m) override { log += m.getContent() + at(); }
    void handleTimeout() override { log += "échéance" + at(); }
    void handleCancelConfirmed(const ACLMessage&) override { log += "annulé" + at(); }
};
struct Answer : QueryParticipant {
    bool defer; int seen = 0;
    Answer(Agent* a, bool d = false) : QueryParticipant(a, "bob", 0), defer(d) {}
    Decision decide(const ACLMessage&) override { return defer ? Decision::Defer : Decision::Reply; }
    bool handleCancel(const ACLMessage& c) override { return confirmCancel(c.getConversationId()); }
    ACLMessage handleQuery(const ACLMessage& q) override {
        ++seen;
        if (q.getPerformative() == P::QUERY_IF)
            return answer(q, q.getContent() == "(door-open)" ? "true" : "false");
        if (q.getContent() == "(secret)") return q.createReply(P::REFUSE);
        return answer(q, "42");
    }
};
struct Serve : RequestParticipant {
    int seen = 0;
    explicit Serve(Agent* a) : RequestParticipant(a, "bob", 0) {}
    ACLMessage handleRequest(const ACLMessage& r) override {
        ++seen;
        auto m = r.createReply(P::INFORM);
        m.setContent("fait");
        return m;
    }
};
struct Need : RequestInitiator {
    std::string& log; std::string lang;
    Need(Agent* a, std::string& l, std::string language = "", const std::string& content = "agir")
        : RequestInitiator(a, "alice", "bob", content), log(l), lang(std::move(language)) {}
    void prepareRequest(ACLMessage& r) override { r.setLanguage(lang); }
    void handleInform(const ACLMessage& m) override { log += m.getContent() + at(); }
    void handleNotUnderstood(const ACLMessage& m) override { log += m.getContent() + "[" + m.getLanguage() + "]" + at(); }
};

static std::string ask(P kind, const std::string& q, bool with_bob = true)
{
    std::string log;
    Node alice("alice", [&](Agent* a) { a->addBehaviour(new Ask(a, log, kind, q)); });
    Node bob("bob", [&](Agent* a) { a->addBehaviour(new Answer(a)); });
    simulate(with_bob ? std::vector<Node*>{&alice, &bob} : std::vector<Node*>{&alice});
    return log;
}

static void test_query()
{
    std::cout << "\n--- 1. Query ---\n";
    same(ask(P::QUERY_IF, "(door-open)"), "true/fipa-query@20 ", "query-if : vrai");
    same(ask(P::QUERY_IF, "(door-shut)"), "false/fipa-query@20 ", "query-if : faux");
    same(ask(P::QUERY_REF, "(answer ?x)"), "42/fipa-query@20 ", "query-ref : la valeur");
    same(ask(P::QUERY_REF, "(secret)"), "refus@20 ", "refus");
    same(ask(P::QUERY_IF, "(door-open)", false), "échéance@5000 ", "personne : échéance");

    std::string log;
    Answer* answers = nullptr; Serve* serves = nullptr;
    Node alice("alice", [&](Agent* a) {
        a->addBehaviour(new Need(a, log));
        a->addBehaviour(new Ask(a, log, P::QUERY_IF, "(door-open)"));
    });
    Node bob("bob", [&](Agent* a) {
        a->addBehaviour(answers = new Answer(a));
        a->addBehaviour(serves = new Serve(a));
    });
    simulate({&alice, &bob});
    check(answers->seen == 1 && serves->seen == 1 && log.find("fait@20") != std::string::npos &&
          log.find("true/fipa-query@20") != std::string::npos,
          "Request et Query côte à côte : chacun reçoit les siens");

    struct Stop : WakerBehaviour {
        QueryInitiator* q;
        Stop(Agent* a, QueryInitiator* x) : WakerBehaviour(a, 1000), q(x) {}
        void onWake() override { q->cancel(); }
    };
    std::string cancelled;
    Node c("alice", [&](Agent* a) {
        auto* q = new Ask(a, cancelled, P::QUERY_REF, "(long ?x)");
        a->addBehaviour(q);
        a->addBehaviour(new Stop(a, q));
    });
    Node d("bob", [&](Agent* a) { a->addBehaviour(new Answer(a, true)); });
    simulate({&c, &d});
    same(cancelled, "annulé@1020 ", "réponse différée, puis annulée");

    bool thrown = false;
    try { Ask bad(&c, cancelled, P::REQUEST, "x"); } catch (const std::invalid_argument&) { thrown = true; }
    check(thrown, "autre performative refusée");
}

// -- Langues ----------------------------------------------------------------------

static void pddlOnly(Agent* a)
{
    a->languages().add("pddl", [](const std::string& text, const std::string& ontology) -> std::string {
        if (text == "boum") throw std::runtime_error("lecteur en panne");
        if (ontology == "interdite") return "ontologie";
        return text.empty() || text[0] == '(' ? "" : "parenthèse attendue";
    });
}

static std::string need(const std::string& lang, const std::string& content, bool registered, int& seen)
{
    std::string log;
    Serve* s = nullptr;
    Node alice("alice", [&](Agent* a) { a->addBehaviour(new Need(a, log, lang, content)); });
    Node bob("bob", [&](Agent* a) {
        if (registered) pddlOnly(a);
        a->addBehaviour(s = new Serve(a));
    });
    simulate({&alice, &bob});
    seen = s->seen;
    return log;
}

static void test_request_language()
{
    std::cout << "\n--- 2. Langues : Request ---\n";
    int seen = -1;
    same(need("scheme", "(x)", true, seen), "(unsupported-language scheme)[]@20 ", "langue inconnue : not-understood");
    check(seen == 0, "handleRequest() n'est pas appelée");
    same(need("pddl", "x", true, seen), "(invalid-content parenthèse attendue)[]@20 ", "contenu invalide, avec sa raison");
    check(seen == 0, "handleRequest() n'est pas appelée");
    same(need("pddl", "boum", true, seen), "(invalid-content lecteur en panne)[]@20 ", "exception du validateur : refus");
    same(need("pddl", "(x)", true, seen), "fait@20 ", "langue connue, contenu valide");
    check(seen == 1, "handleRequest() est appelée une fois");
    same(need("", "x", true, seen), "fait@20 ", "sans :language : transmise");
    same(need("scheme", "x", false, seen), "fait@20 ", "aucune langue enregistrée : rien n'est vérifié");
}

/** Envoie une demande en langue inconnue par protocole, note les réponses. */
static void test_other_protocols()
{
    std::cout << "\n--- 3. Langues : les autres protocoles ---\n";
    struct Raw : Behaviour {
        std::string& log; bool sent = false;
        Raw(Agent* a, std::string& l) : Behaviour(a), log(l) { listen("alice"); }
        void onStart() override { claim(messaging::MessageTemplate::any()); }
        void action() override {
            if (!sent) {
                sent = true;
                int n = 0;
                for (auto [p, proto] : std::vector<std::pair<P, std::string>>{
                         {P::CFP, "fipa-contract-net"}, {P::PROPOSE, "fipa-propose"},
                         {P::SUBSCRIBE, "fipa-subscribe"}, {P::QUERY_REF, "fipa-query"}}) {
                    ACLMessage m(p);
                    m.setSender(AgentIdentifier{"alice"}); m.addReceiver(AgentIdentifier{"bob"});
                    m.setProtocol(proto); m.setLanguage("scheme"); m.setContent("(x)");
                    m.setConversationId("c" + std::to_string(++n));
                    send(m);
                }
            }
            while (auto m = receive())
                log += m->getConversationId() + ":" +
                       ACLMessage::performativeToString(m->getPerformative()) + " ";
            block();
        }
        bool done() override { return false; }
    };
    static int called;
    called = 0;
    struct Bid : ContractNetParticipant {
        explicit Bid(Agent* a) : ContractNetParticipant(a, "bob", 5000) {}
        ACLMessage prepareProposal(const ACLMessage&) override { ++called; return ACLMessage(P::PROPOSE); }
        ACLMessage executeTask(const ACLMessage&) override { return ACLMessage(P::INFORM); }
    };
    struct Judge : ProposeResponder {
        explicit Judge(Agent* a) : ProposeResponder(a, "bob") {}
        Decision evaluateProposal(const ACLMessage&) override { ++called; return Decision::Accept; }
    };
    struct News : SubscribeParticipant {
        explicit News(Agent* a) : SubscribeParticipant(a, "bob") {}
        bool handleSubscribe(const ACLMessage&) override { ++called; return true; }
    };
    std::string log;
    Answer* q = nullptr;
    Node alice("alice", [&](Agent* a) { a->addBehaviour(new Raw(a, log)); });
    Node bob("bob", [&](Agent* a) {
        pddlOnly(a);
        a->addBehaviour(new Bid(a));
        a->addBehaviour(new Judge(a));
        a->addBehaviour(new News(a));
        a->addBehaviour(q = new Answer(a));
    });
    simulate({&alice, &bob});
    int n = 0;
    for (const char* c : {"c1", "c2", "c3", "c4"})
        n += log.find(std::string(c) + ":not-understood ") != std::string::npos;
    check(n == 4, "Contract Net, Propose, Subscribe, Query : not-understood (" + log + ")");
    check(called == 0 && q->seen == 0, "aucun code d'application appelé");
}

static void test_registry()
{
    std::cout << "\n--- 4. Registre ---\n";
    messaging::ContentLanguages r;
    r.add("b"); r.add("a"); r.add("a");
    check(r.names() == std::vector<std::string>({"a", "b"}) && r.has("a") && !r.has("c"), "noms triés, sans doublon");
    int refused = 0;
    for (const char* bad : {"", "deux mots", "(x)", "a\nb"})
        try { r.add(bad); } catch (const std::invalid_argument&) { ++refused; }
    try { r.add(std::shared_ptr<const messaging::ContentLanguage>()); } catch (const std::invalid_argument&) { ++refused; }
    check(refused == 5, "noms impossibles et langue nulle refusés");
}

int main()
{
    std::cout << "=== test_query_language ===\n";
    test_query();
    test_request_language();
    test_other_protocols();
    test_registry();
    std::cout << "\n=== " << g_ok << " OK, " << g_fail << " FAIL ===\n";
    return g_fail == 0 ? 0 : 1;
}
