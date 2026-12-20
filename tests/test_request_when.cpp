/*
 * test_request_when.cpp - Protocole FIPA Request-When (SC00028H)
 *
 * Simulation (SimExecutor, 10 ms par trajet, instants virtuels exacts) :
 *    1. contenu : écriture, lecture, formes refusées
 *    2. condition déjà vraie ; vraie plus tard, par conditionChanged() ou par
 *       la période d'évaluation ; résultat donné plus tard
 *    3. jamais vraie : délai du résultat, pas de limite, agent absent
 *    4. refus, contenu incompris, échec de l'action
 *    5. annulation : avant la condition, pendant l'action (confirmée,
 *       refusée), après le résultat, avec une conversation mère
 *    6. plusieurs demandes gardées à la fois
 *    7. REQUEST_WHENEVER : répétitions, annulation, échec
 *    8. :reply-to ; par un courtier (Brokering), par un recruteur (Recruiting)
 *    9. trace identique d'une exécution à l'autre
 * Temps réel (RealExecutor, MockTransport) :
 *   10. conditionChanged(), respond(), confirmCancel() et cancel() depuis
 *       d'autres threads
 */

#include <gagent/core/Agent.hpp>
#include <gagent/core/Behaviour.hpp>
#include <gagent/core/Executor.hpp>
#include <gagent/messaging/MockTransport.hpp>
#include <gagent/protocols/Brokering.hpp>
#include <gagent/protocols/Recruiting.hpp>
#include <gagent/protocols/RequestWhen.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <vector>

using namespace gagent;
using namespace gagent::messaging;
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
/** Les événements de `who`, "instant quoi", séparés par " | ". */
static std::string events(const Trace& t, const std::string& who)
{
    std::string out;
    for (const auto& line : t) {
        const auto a = line.find(' ');
        const auto b = line.find(' ', a + 1);
        if (line.substr(a + 1, b - a - 1) != who) continue;
        out += (out.empty() ? "" : " | ") + line.substr(0, a) + line.substr(b);
    }
    return out;
}
static std::string joined(const Trace& t)
{
    std::string out;
    for (const auto& line : t) out += line + "\n";
    return out;
}

// -- Contenus -------------------------------------------------------------------------

/** L'action "(action (agent-identifier :name bob) (<nom> <argument>))". */
static sl::Node act(const std::string& name, const std::string& arg = "porte", const std::string& agent = "bob")
{
    return sl::action(sl::agent(AgentIdentifier{agent}), sl::function(name, {sl::symbol(arg)}));
}
static sl::Node wait_ms(int n)
{
    return sl::action(sl::agent(AgentIdentifier{"bob"}), sl::function("attendre", {sl::integer(n)}));
}
static sl::Node fact(const std::string& name) { return sl::atom(name); }
static std::string done_of(const sl::Node& a) { return "((done " + sl::print(a) + "))"; }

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
    const std::string name;
    explicit Node(std::string n, Setup s = nullptr) : name(std::move(n)), s_(std::move(s)) { setAgentName(name); }
    void setup() override {
        if (s_) s_(this);
        if (pending_.empty()) return;
        auto* s = new Script(this);
        std::stable_sort(pending_.begin(), pending_.end(),
                         [](const auto& a, const auto& b) { return a.first < b.first; });
        s->steps = pending_;
        addBehaviour(s);
    }
    /** Étape à jouer à t_ms ; avant le lancement. */
    void at_ms(std::int64_t t_ms, std::function<void()> fn) { pending_.emplace_back(t_ms, std::move(fn)); }
private:
    Setup s_;
    std::vector<std::pair<std::int64_t, std::function<void()>>> pending_;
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
    std::string garbage;                 // contenu envoyé à la place du contenu normal
    std::string language = "fipa-sl";
    std::string reply_to;
    std::string reply_by;
    Recorder(Node* ag, std::string tag_, sl::Node action, sl::Node condition,
             int timeout_ms = 1000, int result_timeout_ms = 0, const std::string& target = "bob")
        : Base(ag, ag->name, target, std::move(action), std::move(condition), "",
               timeout_ms, result_timeout_ms)
        , tag(std::move(tag_)) {}

    void prepareRequest(ACLMessage& req) override {
        if (!garbage.empty()) req.setContent(garbage);
        req.setLanguage(language);
        if (!reply_to.empty()) req.addReplyTo(AgentIdentifier{reply_to});
        if (!reply_by.empty()) req.setReplyBy(reply_by);
    }
    void handleAgree(const ACLMessage&) override            { note(tag, "agree"); }
    void handleInform(const ACLMessage& m) override         { note(tag, "inform " + m.getContent()); }
    void handleRefuse(const ACLMessage& m) override         { note(tag, "refuse " + m.getContent()); }
    void handleFailure(const ACLMessage& m) override        { note(tag, "failure " + m.getContent()); }
    void handleNotUnderstood(const ACLMessage& m) override  { note(tag, "not-understood " + m.getContent()); }
    void handleTimeout() override                           { note(tag, "timeout"); }
    void handleCancelConfirmed(const ACLMessage& m) override { note(tag, "annulation confirmee " + m.getContent()); }
    void handleCancelRefused(const ACLMessage&) override    { note(tag, "annulation refusee"); }
};
using When     = Recorder<RequestWhenInitiator>;
using Whenever = Recorder<RequestWheneverInitiator>;

static SimExecutor::Options options()
{
    SimExecutor::Options o;
    o.seed = 7;
    o.default_link.delay = laws::constant(10ms);
    return o;
}

/**
 * Le participant de test : une condition est vraie quand son texte est parmi
 * les faits connus. Actions :
 *   (ouvrir x)     faite sur place
 *   (mesurer x)    faite sur place, rend 42
 *   (casser x)     échoue
 *   (attendre n)   finit n ms plus tard, et ne s'arrête pas sur CANCEL
 *   (veiller x)    ne finit pas ; s'arrête sur CANCEL
 */
class Guard : public RequestWhenParticipant {
public:
    SimExecutor*& sim;
    int  evaluations = 0;
    std::map<std::string, std::string> running;   // conversation -> action en cours
    std::set<std::string> facts;

    Guard(Agent* ag, SimExecutor*& s, int poll_ms)
        : RequestWhenParticipant(ag, "bob", poll_ms), sim(s) {}

    /** Change un fait, et le signale. */
    void set(const std::string& f, bool value = true) {
        if (value) facts.insert("(" + f + ")"); else facts.erase("(" + f + ")");
        conditionChanged();
    }
    /** Change un fait sans rien signaler : la période d'évaluation le verra. */
    void setQuietly(const std::string& f) { facts.insert("(" + f + ")"); }

    std::string lastConversation;        // la dernière demande examinée
    bool acceptRequest(const ACLMessage& req, const RequestWhen&, std::string& why) override {
        lastConversation = req.getConversationId();
        if (req.getSender().name != "mallory") return true;
        why = "unauthorised";
        return false;
    }
    bool conditionHolds(const ACLMessage& req, const sl::Node& condition) override {
        ++evaluations;
        if (RequestWhenParticipant::conditionHolds(req, condition)) return true;
        return facts.count("(" + sl::print(condition) + ")") != 0;
    }
    void performAction(const ACLMessage& req, const sl::Node& action) override {
        const std::string conv = req.getConversationId();
        const sl::Node& term = action.children[1];
        note(my_name_, "fait " + sl::print(term));
        running[conv] = term.text;
        if (term.text == "ouvrir")       respond(conv, informDone(action));
        else if (term.text == "mesurer") respond(conv, informResult(action, sl::integer(42)));
        else if (term.text == "casser")  respond(conv, failure(action, sl::atom("bloque")));
        else if (term.text == "attendre") {
            const auto d = std::chrono::milliseconds(*sl::asInteger(term.children[0]));
            sim->schedule(sim->now() + d, [this, conv, action] {
                if (!respond(conv, informDone(action))) note(my_name_, "trop tard");
            });
        }
    }
    bool handleCancel(const ACLMessage& c) override {
        const bool stoppable = running[c.getConversationId()] == "veiller";
        note(my_name_, stoppable ? "arrete" : "continue");
        return stoppable && confirmCancel(c.getConversationId());
    }
    void handleWithdrawn(const ACLMessage& req) override {
        note(my_name_, "retire " + req.getSender().name);
    }
    void handleExpired(const ACLMessage& req) override {
        note(my_name_, "expire " + req.getSender().name);
    }
};

/** bob garde les demandes ; alice, carol et mallory demandent ; dave écoute. */
struct World {
    std::vector<std::unique_ptr<Node>> nodes;
    SimExecutor* sim = nullptr;
    Guard* guard = nullptr;
    Node *bob, *alice, *carol, *mallory, *dave;

    Node& add(const std::string& name, Node::Setup setup = nullptr) {
        nodes.push_back(std::make_unique<Node>(name, std::move(setup)));
        return *nodes.back();
    }

    explicit World(int poll_ms = 0, bool with_language = true) {
        bob = &add("bob", [this, poll_ms, with_language](Agent* a) {
            if (with_language) a->languages().add(sl::language());
            a->addBehaviour(guard = new Guard(a, sim, poll_ms));
        });
        alice   = &add("alice");
        carol   = &add("carol");
        mallory = &add("mallory");
        dave    = &add("dave", [](Agent* a) { a->addBehaviour(new Collector(a, "dave")); });
    }

    /** bob apprend `f` à t_ms, et le signale. */
    void learn(std::int64_t t_ms, const std::string& f, bool value = true) {
        bob->at_ms(t_ms, [this, f, value] { guard->set(f, value); });
    }
    /** `who` lance `b` à t_ms. */
    template <class B> void start(Node* who, std::int64_t t_ms, std::function<B*()> make, B** out = nullptr) {
        who->at_ms(t_ms, [who, make, out] {
            B* b = make();
            if (out) *out = b;
            who->addBehaviour(b);
        });
    }
    void when(Node* who, std::int64_t t_ms, const std::string& tag, sl::Node action, sl::Node condition,
              When** out = nullptr, int timeout_ms = 1000, int result_ms = 0) {
        start<When>(who, t_ms, [=] { return new When(who, tag, action, condition, timeout_ms, result_ms); }, out);
    }
    void whenever(Node* who, std::int64_t t_ms, const std::string& tag, sl::Node action, sl::Node condition,
                  Whenever** out = nullptr, int timeout_ms = 1000, int result_ms = 0) {
        start<Whenever>(who, t_ms,
            [=] { return new Whenever(who, tag, action, condition, timeout_ms, result_ms); }, out);
    }

    /** Appelée avant la simulation, pour y programmer une panne ou une relance. */
    std::function<void(SimExecutor&)> before_run;

    /** bob s'arrête à stop_ms ; un nouveau bob, qui ne sait rien, le remplace à back_ms. */
    void restartBob(std::int64_t stop_ms, std::int64_t back_ms) {
        Node* again = &add("bob", [this](Agent* a) {
            a->languages().add(sl::language());
            a->addBehaviour(new Guard(a, sim, 0));
        });
        nodes_late.insert(again);
        before_run = [this, again, stop_ms, back_ms](SimExecutor& s) {
            s.kill(*bob, at(stop_ms));
            s.schedule(at(back_ms), [&s, again] { s.add(*again); });
        };
    }
    std::set<Node*> nodes_late;   // ajoutés en cours de simulation

    Trace run(std::int64_t until_ms) {
        Trace trace;
        g_trace = &trace;
        {
            SimExecutor s(options());
            sim = &s;
            for (auto& n : nodes) if (!nodes_late.count(n.get())) s.add(*n);
            if (before_run) before_run(s);
            s.runUntil(at(until_ms));
            trace.push_back(std::to_string(until_ms) + " bilan gardees " + std::to_string(guard->pendingCount()));
            sim = nullptr;
        }
        g_trace = nullptr;
        return trace;
    }
};

// -- 1. Contenu -----------------------------------------------------------------------

static void test_content()
{
    std::cout << "\n--- 1. Contenu ---\n";
    const std::string text = requestWhenContent(act("ouvrir"), sl::atom("present", {sl::symbol("alice")}));
    same(text, "((action (agent-identifier :name bob) (ouvrir porte)) (present alice))",
         "contenu écrit en FIPA-SL : l'action, puis la condition");
    auto back = readRequestWhenContent(text);
    check(back && back->action == act("ouvrir") && back->condition.kind == sl::Node::Kind::Atom,
          "contenu relu : action et condition");
    if (back) same(requestWhenContent(back->action, back->condition), text, "réécrit à l'identique");

    back = readRequestWhenContent("((; (action bob (ouvrir porte)) (action bob (entrer salle))) (and jour (not pluie)))");
    check(back && back->action.kind == sl::Node::Kind::ActionSequence &&
          back->condition.kind == sl::Node::Kind::And, "suite d'actions et condition composée");

    auto refused = [](const std::string& content, const std::string& reason, const std::string& label) {
        std::string why;
        const bool read = readRequestWhenContent(content, &why).has_value();
        check(!read && why.find(reason) == 0, label + " : " + why);
    };
    refused("((action bob (ouvrir porte)) (present alice)", "syntax", "parenthèse manquante");
    refused("((action bob (ouvrir porte)))", "une action et une condition attendues", "une seule expression");
    refused("((present alice) (action bob (ouvrir porte)))", "la première expression n'est pas une action",
            "condition avant l'action");
    refused("((action bob (ouvrir porte)) (action bob (entrer salle)))",
            "la seconde expression n'est pas une formule", "deux actions");
    refused("((action bob (ouvrir porte)) jour nuit)", "une action et une condition attendues", "trois expressions");
    refused("", "syntax", "contenu vide");

    bool thrown = false;
    Node n("x");
    try { RequestWhenInitiator(&n, "x", "bob", sl::symbol("ouvrir"), fact("jour")); }
    catch (const std::invalid_argument&) { thrown = true; }
    check(thrown, "initiateur : une action est exigée");
    thrown = false;
    try { RequestWheneverInitiator(&n, "x", "bob", act("ouvrir"), sl::integer(3)); }
    catch (const std::invalid_argument&) { thrown = true; }
    check(thrown, "initiateur : la condition doit être une formule");
}

// -- 2. La condition devient vraie ------------------------------------------------------

static void test_condition()
{
    std::cout << "\n--- 2. La condition devient vraie ---\n";
    {
        World w;
        w.bob->at_ms(0, [&] { w.guard->setQuietly("jour"); });
        w.when(w.alice, 0, "deja", act("ouvrir"), fact("jour"));
        w.when(w.alice, 100, "true", act("mesurer"), sl::truth(true));
        const Trace t = w.run(1000);
        same(events(t, "deja"), "20 agree | 20 inform " + done_of(act("ouvrir")),
             "déjà vraie : AGREE puis INFORM, au même instant");
        same(events(t, "true"),
             "120 agree | 120 inform ((result " + sl::print(act("mesurer")) + " 42))",
             "condition true : vraie sans rien demander à l'application ; résultat avec valeur");
        same(events(t, "bob"), "10 fait (ouvrir porte) | 110 fait (mesurer porte)", "bob fait chaque action une fois");
        same(events(t, "bilan"), "1000 gardees 0", "plus aucune demande gardée");
    }
    {
        World w;   // sans période : seul conditionChanged() fait évaluer
        w.when(w.alice, 0, "tard", act("ouvrir"), fact("jour"));
        w.learn(3000, "nuit");
        w.learn(5000, "jour");
        w.learn(6000, "jour");
        const Trace t = w.run(10000);
        same(events(t, "tard"), "20 agree | 5010 inform " + done_of(act("ouvrir")),
             "vraie à 5000 ms : résultat reçu à 5010 ms exactement");
        same(events(t, "bob"), "5000 fait (ouvrir porte)", "l'action est faite une seule fois, à 5000 ms");
        check(w.guard->evaluations == 3, "condition évaluée 3 fois : acceptation et deux signaux ("
              + std::to_string(w.guard->evaluations) + ")");
    }
    {
        World w(500);   // période de 500 ms, comptée depuis l'acceptation (10 ms)
        w.when(w.alice, 0, "periode", act("ouvrir"), fact("jour"));
        w.bob->at_ms(1234, [&] { w.guard->setQuietly("jour"); });
        const Trace t = w.run(10000);
        same(events(t, "periode"), "20 agree | 1520 inform " + done_of(act("ouvrir")),
             "sans signal : vue à l'évaluation de 1510 ms");
        check(w.guard->evaluations == 4, "évaluée à 10, 510, 1010 et 1510 ms, plus après ("
              + std::to_string(w.guard->evaluations) + ")");
    }
    {
        World w;
        w.when(w.alice, 0, "long", wait_ms(700), fact("jour"));
        w.when(w.carol, 0, "court", act("ouvrir"), fact("jour"));
        w.learn(1000, "jour");
        const Trace t = w.run(5000);
        same(events(t, "long"), "20 agree | 1710 inform " + done_of(wait_ms(700)),
             "résultat donné plus tard par respond()");
        same(events(t, "court"), "20 agree | 1010 inform " + done_of(act("ouvrir")),
             "l'autre demande est servie pendant ce temps");
    }
}

// -- 3. Jamais vraie ----------------------------------------------------------------------

static void test_never()
{
    std::cout << "\n--- 3. Condition jamais vraie, délais ---\n";
    World w;
    w.when(w.alice, 0, "borne", act("ouvrir"), fact("jamais"), nullptr, 1000, 3000);
    w.when(w.alice, 0, "libre", act("ouvrir"), fact("jamais"));
    w.start<When>(w.alice, 0, [&] { return new When(w.alice, "personne", act("ouvrir"), fact("jour"), 400, 0, "nul"); });
    const Trace t = w.run(60000);
    same(events(t, "borne"), "20 agree | 3020 timeout", "délai du résultat : 3 s après l'AGREE");
    same(events(t, "libre"), "20 agree", "sans délai du résultat : la demande attend toujours");
    same(events(t, "personne"), "400 timeout", "agent absent : délai de la première réponse");
    same(events(t, "bob"), "", "aucune action faite");
    same(events(t, "bilan"), "60000 gardees 2", "bob garde les deux demandes, que personne n'a annulées");
}

// -- 4. Refus, incompris, échec -----------------------------------------------------------

static void test_refusals()
{
    std::cout << "\n--- 4. Refus, contenu incompris, échec ---\n";
    auto bad = [](World& w, const std::string& tag, const std::string& garbage, const std::string& language) {
        w.start<When>(w.alice, 0, [&w, tag, garbage, language] {
            auto* b = new When(w.alice, tag, act("ouvrir"), fact("jour"));
            b->garbage = garbage;
            b->language = language;
            return b;
        });
    };
    for (bool with_language : {true, false}) {
        World w(0, with_language);
        const std::string where = with_language ? " (langue enregistrée)" : " (aucune langue enregistrée)";
        w.when(w.mallory, 0, "refus", act("ouvrir"), sl::truth(true));
        w.when(w.alice, 0, "echec", act("casser"), sl::truth(true));
        bad(w, "syntaxe", "((action bob (ouvrir porte)) jour", "fipa-sl");
        bad(w, "forme", "((present alice))", "fipa-sl");
        bad(w, "langue", "", "scheme");
        bad(w, "sans-langue", "((action bob (ouvrir porte)) true)", "");
        const Trace t = w.run(1000);
        same(events(t, "refus"), "20 refuse unauthorised", "refus de l'application" + where);
        same(events(t, "echec"),
             "20 agree | 20 failure (" + sl::print(act("casser")) + " bloque)",
             "échec de l'action : AGREE puis FAILURE" + where);
        same(events(t, "syntaxe"),
             "20 not-understood (invalid-content syntax, ligne 1, colonne 34 : parenthèse fermante manquante)",
             "contenu mal formé" + where);
        same(events(t, "forme"), "20 not-understood (invalid-content une action et une condition attendues)",
             "contenu sans action" + where);
        same(events(t, "langue"), "20 not-understood (unsupported-language scheme)", "autre langue" + where);
        same(events(t, "sans-langue"), "20 agree | 20 inform ((done (action bob (ouvrir porte))))",
             "sans :language, le contenu est lu quand même" + where);
        same(events(t, "bilan"), "1000 gardees 0", "rien n'est gardé" + where);
    }
}

// -- 5. Annulation --------------------------------------------------------------------------

static void test_cancel()
{
    std::cout << "\n--- 5. Annulation ---\n";
    {
        World w;
        When *avant = nullptr, *pendant = nullptr, *apres = nullptr, *muet = nullptr;
        bool late = true;
        w.when(w.alice, 0, "avant", act("ouvrir"), fact("jour"), &avant);
        w.when(w.alice, 0, "pendant", act("veiller"), fact("nuit"), &pendant);
        w.when(w.alice, 0, "apres", act("ouvrir"), fact("nuit"), &apres);
        w.start<When>(w.alice, 0, [&] { return new When(w.alice, "muet", act("ouvrir"), fact("jour"), 300, 0, "nul"); },
                      &muet);
        w.learn(500, "nuit");
        w.alice->at_ms(1000, [&] { avant->cancel(); pendant->cancel(); late = apres->cancel(); });
        w.alice->at_ms(100, [&] { muet->cancel(); });
        w.learn(2000, "jour");
        const Trace t = w.run(5000);
        same(events(t, "avant"), "20 agree | 1020 annulation confirmee cancelled",
             "avant la condition : confirmée, sans demander à l'application");
        same(events(t, "pendant"), "20 agree | 1020 annulation confirmee cancelled",
             "pendant l'action : confirmée par confirmCancel()");
        same(events(t, "apres"), "20 agree | 510 inform " + done_of(act("ouvrir")), "résultat déjà reçu");
        check(!late, "cancel() après le résultat rend faux");
        same(events(t, "muet"), "400 timeout", "agent absent : délai de la réponse au CANCEL");
        same(events(t, "bob"),
             "500 fait (veiller porte) | 500 fait (ouvrir porte) | 1010 retire alice | 1010 arrete",
             "bob : la demande retirée n'est pas faite à 2000 ms");
        same(events(t, "bilan"), "5000 gardees 0", "plus aucune demande gardée");
    }
    {
        World w;
        When *q = nullptr, *croise = nullptr;
        w.when(w.alice, 0, "refusee", wait_ms(2000), sl::truth(true), &q);
        w.alice->at_ms(500, [&] { q->cancel(); });
        // Le CANCEL part à 3005 ms, le résultat à 3010 ms : ils se croisent.
        w.when(w.carol, 0, "croise", wait_ms(3000), sl::truth(true), &croise);
        w.carol->at_ms(3005, [&] { croise->cancel(); });
        const Trace t = w.run(6000);
        same(events(t, "refusee"), "20 agree | 520 annulation refusee | 2020 inform " + done_of(wait_ms(2000)),
             "annulation refusée : le résultat arrive quand même");
        same(events(t, "croise"), "20 agree | 3020 inform " + done_of(wait_ms(3000)),
             "le résultat croise le CANCEL : c'est lui qui compte");
        same(events(t, "bob"), "10 fait (attendre 2000) | 10 fait (attendre 3000) | 510 continue",
             "bob ne s'arrête pas");
    }
    {
        // Conversation mère : annuler la mère annule la demande.
        World w;
        When* q = nullptr;
        w.start<When>(w.alice, 0, [&] {
            auto* b = new When(w.alice, "fille", act("ouvrir"), fact("jour"));
            b->setParentConversation("but-1");
            return b;
        }, &q);
        std::string conv;
        bool all_ended = false;
        w.alice->at_ms(700, [&] {
            conv = q->conversationId();
            w.alice->subConversations()->cancel("but-1", [&] { all_ended = true; });
        });
        const Trace t = w.run(3000);
        same(events(t, "fille"), "20 agree | 720 annulation confirmee cancelled", "annulée avec sa conversation mère");
        check(conv.rfind("but-1/rqw-alice-", 0) == 0 && all_ended, "conversation fille '" + conv + "', fin signalée");
    }
}

// -- 6. Plusieurs demandes --------------------------------------------------------------------

static void test_concurrent()
{
    std::cout << "\n--- 6. Plusieurs demandes à la fois ---\n";
    World w;
    w.when(w.alice, 0, "a-jour", act("ouvrir", "porte"), fact("jour"));
    w.when(w.alice, 0, "a-nuit", act("ouvrir", "volet"), fact("nuit"));
    w.when(w.carol, 0, "c-jour", act("mesurer", "lumiere"), fact("jour"));
    w.when(w.carol, 5, "c-pluie", act("ouvrir", "parapluie"), fact("pluie"));
    std::size_t kept = 0;
    w.bob->at_ms(100, [&] { kept = w.guard->pendingCount(); });
    w.learn(1000, "nuit");
    w.learn(2000, "jour");
    const Trace t = w.run(5000);
    check(kept == 4, "quatre demandes gardées à la fois");
    same(events(t, "a-jour"), "20 agree | 2010 inform " + done_of(act("ouvrir", "porte")), "alice, jour");
    same(events(t, "a-nuit"), "20 agree | 1010 inform " + done_of(act("ouvrir", "volet")), "alice, nuit");
    same(events(t, "c-jour"), "20 agree | 2010 inform ((result " + sl::print(act("mesurer", "lumiere")) + " 42))",
         "carol, jour");
    same(events(t, "c-pluie"), "25 agree", "carol, pluie : toujours en attente");
    same(events(t, "bob"), "1000 fait (ouvrir volet) | 2000 fait (ouvrir porte) | 2000 fait (mesurer lumiere)",
         "chaque action à l'instant de sa condition, dans l'ordre d'arrivée des demandes");
    same(events(t, "bilan"), "5000 gardees 1", "une demande reste gardée");
}

// -- 7. REQUEST_WHENEVER ------------------------------------------------------------------------

static Trace whenever_scenario()
{
    World w;
    Whenever *v = nullptr, *lent = nullptr, *arret = nullptr;
    bool late = true;
    w.bob->at_ms(0, [&] { w.guard->setQuietly("nuit"); });
    w.whenever(w.alice, 0, "veille", act("ouvrir"), fact("jour"), &v);
    w.whenever(w.alice, 0, "deja", act("ouvrir", "volet"), fact("nuit"));
    w.whenever(w.carol, 0, "casse", act("casser"), fact("jour"));
    w.whenever(w.carol, 0, "lent", wait_ms(600), fact("jour"), &lent, 1000, 0);
    w.whenever(w.mallory, 0, "refus", act("ouvrir"), fact("jour"));
    w.learn(1000, "jour");
    w.learn(1500, "jour");            // toujours vraie : pas de nouvelle exécution
    w.learn(2000, "jour", false);
    w.learn(3000, "jour");
    w.learn(3100, "jour", false);     // retombe pendant l'action lente
    w.learn(3200, "jour");            // et revient : l'action lente est encore en cours
    w.carol->at_ms(3300, [&] { lent->cancel(); });   // pendant la seconde exécution lente
    w.learn(4000, "jour", false);
    w.alice->at_ms(4500, [&] { v->cancel(); });
    w.alice->at_ms(4600, [&] { late = v->cancel(); });
    w.learn(5000, "jour");
    // Une action que rien n'arrête, annulée pendant qu'elle tourne.
    w.whenever(w.carol, 6000, "arret", act("veiller"), fact("nuit"), &arret);
    w.carol->at_ms(6500, [&] { arret->cancel(); });
    Trace t = w.run(10000);
    t.push_back(std::string("10000 veille cancel apres ") + (late ? "oui" : "non"));
    return t;
}

static void test_whenever()
{
    std::cout << "\n--- 7. REQUEST_WHENEVER ---\n";
    const Trace t = whenever_scenario();
    if (std::getenv("GAGENT_TRACE")) std::cout << joined(t);
    const std::string d = done_of(act("ouvrir"));
    same(events(t, "veille"),
         "20 agree | 1010 inform " + d + " | 3010 inform " + d + " | 3210 inform " + d +
         " | 4520 annulation confirmee cancelled | 10000 cancel apres non",
         "refaite chaque fois que la condition redevient vraie, jusqu'à l'annulation");
    same(events(t, "deja"), "20 agree | 20 inform " + done_of(act("ouvrir", "volet")),
         "vraie à l'acceptation : faite une fois, pas refaite tant qu'elle reste vraie");
    same(events(t, "casse"), "20 agree | 1010 failure (" + sl::print(act("casser")) + " bloque)",
         "un échec finit la demande");
    same(events(t, "lent"),
         "20 agree | 1610 inform " + done_of(wait_ms(600)) + " | 3610 inform " + done_of(wait_ms(600)) +
         " | 3610 annulation confirmee cancelled",
         "annulée pendant l'action, que bob n'arrête pas ici : résultat, puis confirmation");
    same(events(t, "refus"), "20 refuse unauthorised", "refus");
    same(events(t, "arret"), "6020 agree | 6520 annulation confirmee cancelled",
         "annulée pendant l'action, arrêtée par confirmCancel()");
    check(events(t, "bob").find("5000") == std::string::npos, "après l'annulation, plus rien n'est fait à 5000 ms");
    same(events(t, "bilan"), "10000 gardees 1", "il ne reste que la demande 'deja'");
    const Trace again = whenever_scenario();
    check(!t.empty() && joined(t) == joined(again), "trace identique d'une exécution à l'autre ("
          + std::to_string(t.size()) + " événements)");
}

// -- 8. :reply-to, courtier ---------------------------------------------------------------------

/** Initiateur d'un PROXY qui note chaque étape. */
template <class Base>
struct ViaProxy : Base {
    std::string tag;
    ViaProxy(Agent* ag, std::string tag_, const ACLMessage& act, int result_timeout_ms = 10000)
        : Base(ag, "alice", "courtier", namedAgents({"bob"}), act, 1000, result_timeout_ms)
        , tag(std::move(tag_)) {}
    void handleAgree(const ACLMessage&) override { note(tag, "agree"); }
    void handleTargets(const std::vector<AgentIdentifier>& t) override {
        note(tag, "targets " + std::to_string(t.size()));
    }
    void handleReply(const std::string& target, const ACLMessage& r) override {
        note(tag, "reply " + target + " " + ACLMessage::performativeToString(r.getPerformative()) +
                      " " + r.getContent());
    }
    void handleBrokeringFailure(const std::string& target, const ACLMessage& m) override {
        note(tag, "brokering-failure " + target + " " + fipa::readReply(m).error.toString());
    }
    void handleAllReplies() override { note(tag, "fini"); }
    void handleTimeout() override    { note(tag, "timeout"); }
    void handleCancelConfirmed(const ACLMessage& m) override { note(tag, "annulation confirmee par " + m.getSender().name); }
    void handleCancelRefused(const ACLMessage&) override     { note(tag, "annulation refusee"); }
};
using Brokered  = ViaProxy<BrokeringInitiator>;
using Recruited = ViaProxy<RecruitingInitiator>;

static void test_reply_to_and_broker()
{
    std::cout << "\n--- 8. :reply-to, courtier ---\n";
    {
        World w;
        w.start<When>(w.alice, 0, [&] {
            auto* b = new When(w.alice, "designe", act("ouvrir"), fact("jour"), 300);
            b->reply_to = "dave";
            return b;
        });
        w.learn(1000, "jour");
        const Trace t = w.run(3000);
        same(events(t, "dave"), "20 agree de bob :  | 1010 inform de bob : " + done_of(act("ouvrir")),
             "dave, désigné par :reply-to, reçoit AGREE puis le résultat");
        same(events(t, "designe"), "300 timeout", "l'initiateur, non désigné, ne reçoit rien");
    }
    {
        World w;
        w.add("courtier", [](Agent* a) {
            a->languages().add(sl::language());
            ProxyParticipant::Options o;
            o.tick_ms = 0;
            o.sub_timeout_ms = 500;
            o.sub_result_timeout_ms = 5000;
            a->addBehaviour(new BrokeringParticipant(a, "courtier", o));
            a->addBehaviour(new RecruitingParticipant(a, "courtier", o));
        });
        auto acte = [](const std::string& thing) {
            ACLMessage m(P::REQUEST_WHEN);
            m.setContent(requestWhenContent(act("ouvrir", thing), fact("jour")));
            m.setLanguage(sl::FIPA_SL);
            m.setProtocol(FIPA_REQUEST_WHEN);
            return m;
        };
        w.start<Brokered>(w.alice, 0, [&] { return new Brokered(w.alice, "courtage", acte("porte")); });
        w.start<Recruited>(w.alice, 100, [&] { return new Recruited(w.alice, "recrutement", acte("volet")); });
        w.learn(2000, "jour");
        const Trace t = w.run(8000);
        same(events(t, "courtage"),
             "20 agree | 20 targets 1 | 2020 reply bob inform " + done_of(act("ouvrir")) + " | 2020 fini",
             "par un courtier : la demande est transmise, gardée, et le résultat relayé");
        same(events(t, "recrutement"),
             "120 agree | 120 targets 1 | 130 reply bob agree  | 2010 reply bob inform " +
             done_of(act("ouvrir", "volet")) + " | 2010 fini",
             "par un recruteur : bob répond directement à alice");
        same(events(t, "bob"), "2000 fait (ouvrir porte) | 2000 fait (ouvrir volet)",
             "bob fait les actions quand la condition est vraie");
        same(events(t, "bilan"), "8000 gardees 0", "plus aucune demande gardée");
    }
}

// -- 9. Courtier : durée, répétitions, annulation, abandon ----------------------------------------

/** Un acte REQUEST_WHEN ou REQUEST_WHENEVER pour bob. */
static ACLMessage guarded(P performative, const sl::Node& action, const sl::Node& condition)
{
    ACLMessage m(performative);
    m.setContent(requestWhenContent(action, condition));
    m.setLanguage(sl::FIPA_SL);
    m.setProtocol(FIPA_REQUEST_WHEN);
    return m;
}

/** Ajoute "courtier" (courtier et recruteur) au monde. */
static void add_broker(World& w, int condition_timeout_ms = 0)
{
    w.add("courtier", [condition_timeout_ms](Agent* a) {
        a->languages().add(sl::language());
        ProxyParticipant::Options o;
        o.tick_ms = 0;
        o.sub_timeout_ms = 500;
        o.sub_condition_timeout_ms = condition_timeout_ms;
        a->addBehaviour(new BrokeringParticipant(a, "courtier", o));
        a->addBehaviour(new RecruitingParticipant(a, "courtier", o));
        a->addBehaviour(new Collector(a, "courtier"));
    });
}

static void test_broker_guarded()
{
    std::cout << "\n--- 9. Courtier : durée, répétitions, annulation, abandon ---\n";
    {
        // La condition reste fausse 60 s : bien plus que les délais du courtier.
        World w;
        add_broker(w);
        w.start<Brokered>(w.alice, 0, [&] {
            return new Brokered(w.alice, "long", guarded(P::REQUEST_WHEN, act("ouvrir"), fact("jour")), 100000);
        });
        w.learn(60000, "jour");
        const Trace t = w.run(70000);
        same(events(t, "long"),
             "20 agree | 20 targets 1 | 60020 reply bob inform " + done_of(act("ouvrir")) + " | 60020 fini",
             "REQUEST_WHEN : pas de limite par défaut, le résultat est relayé après 60 s");
        same(events(t, "bob"), "60000 fait (ouvrir porte)", "l'action est faite une fois");
        same(events(t, "courtier"), "", "aucun message non réclamé chez le courtier");
    }
    {
        // REQUEST_WHENEVER : chaque exécution est relayée ; alice annule à 3 s.
        World w;
        add_broker(w);
        Brokered* b = nullptr;
        w.start<Brokered>(w.alice, 0, [&] {
            return new Brokered(w.alice, "repete", guarded(P::REQUEST_WHENEVER, act("ouvrir"), fact("jour")), 100000);
        }, &b);
        w.learn(1000, "jour");
        w.learn(1500, "jour", false);
        w.learn(2000, "jour");
        w.alice->at_ms(3000, [&] { note("repete", b->cancel() ? "cancel" : "cancel impossible"); });
        w.learn(3500, "jour", false);
        w.learn(4000, "jour");
        const Trace t = w.run(6000);
        const std::string inform = "reply bob inform " + done_of(act("ouvrir"));
        same(events(t, "repete"),
             "20 agree | 20 targets 1 | 1020 " + inform + " | 2020 " + inform +
             " | 3000 cancel | 3040 annulation confirmee par courtier",
             "REQUEST_WHENEVER : chaque INFORM est relayé, puis le CANCEL d'alice est confirmé");
        same(events(t, "bob"), "1000 fait (ouvrir porte) | 2000 fait (ouvrir porte) | 3020 retire courtier",
             "le CANCEL est transmis à bob : la demande n'est plus gardée, l'action n'est plus refaite");
        same(events(t, "bilan"), "6000 gardees 0", "plus aucune demande gardée");
        same(events(t, "courtier"), "", "aucun message non réclamé chez le courtier");
    }
    {
        // Le courtier abandonne au bout de 2 s : il envoie CANCEL à bob.
        World w;
        add_broker(w, 2000);
        w.start<Brokered>(w.alice, 0, [&] {
            return new Brokered(w.alice, "abandon", guarded(P::REQUEST_WHEN, act("ouvrir"), fact("jour")), 100000);
        });
        w.learn(5000, "jour");
        const Trace t = w.run(8000);
        same(events(t, "abandon"),
             "20 agree | 20 targets 1 | 2060 brokering-failure bob (failure-brokering bob timeout) | 2060 fini",
             "délai du courtier : failure-brokering, une fois le CANCEL confirmé par bob");
        same(events(t, "bob"), "2040 retire courtier",
             "bob a reçu le CANCEL : il ne garde plus la demande et ne fait pas l'action");
        same(events(t, "bilan"), "8000 gardees 0", "plus aucune demande gardée");
        same(events(t, "courtier"), "", "aucun message non réclamé chez le courtier");
    }
    {
        // Abandon pendant l'action, que bob n'arrête pas : le CANCEL est
        // refusé, le courtier attend de nouveau, et le résultat est relayé.
        World w;
        add_broker(w, 2000);
        w.start<Brokered>(w.alice, 0, [&] {
            return new Brokered(w.alice, "tard", guarded(P::REQUEST_WHEN, wait_ms(1000), fact("jour")), 100000);
        });
        w.learn(1500, "jour");
        const Trace t = w.run(8000);
        same(events(t, "tard"),
             "20 agree | 20 targets 1 | 2520 reply bob inform " + done_of(wait_ms(1000)) + " | 2520 fini",
             "abandon refusé par bob (action en cours) : le résultat arrive et il est relayé");
        same(events(t, "bob"), "1500 fait (attendre 1000) | 2040 continue", "bob continue l'action");
    }
    {
        // Par un recruteur, alice suit elle-même le REQUEST_WHENEVER.
        World w;
        add_broker(w);
        Recruited* r = nullptr;
        w.start<Recruited>(w.alice, 0, [&] {
            return new Recruited(w.alice, "direct", guarded(P::REQUEST_WHENEVER, act("ouvrir"), fact("jour")), 100000);
        }, &r);
        w.learn(1000, "jour");
        w.learn(1500, "jour", false);
        w.learn(2000, "jour");
        w.alice->at_ms(3000, [&] { note("direct", r->cancel() ? "cancel" : "cancel impossible"); });
        const Trace t = w.run(5000);
        const std::string inform = "reply bob inform " + done_of(act("ouvrir"));
        same(events(t, "direct"),
             "20 agree | 20 targets 1 | 30 reply bob agree  | 1010 " + inform + " | 2010 " + inform +
             " | 3000 cancel | 3020 annulation confirmee par bob",
             "par un recruteur : chaque INFORM arrive, la conversation dure jusqu'au CANCEL");
        same(events(t, "bilan"), "5000 gardees 0", "plus aucune demande gardée");
    }
}

// -- 9 ter. Abandon : un seul CANCEL, conversation inconnue du participant ---------------------

static void test_give_up()
{
    std::cout << "\n--- 9 ter. Abandon : un seul CANCEL par conversation ---\n";
    {
        // bob s'arrête à 100 ms et repart de zéro à 150 ms : il ne connaît plus
        // la demande. À son délai (520 ms), alice envoie CANCEL ; le nouveau
        // bob répond FAILURE (unknown-conversation) : la conversation finit.
        World w;
        When* b = nullptr;
        w.start<When>(w.alice, 0, [&] {
            auto* x = new When(w.alice, "relance", act("ouvrir"), fact("jour"), 300, 500);
            x->setCancelOnTimeout(true);
            return x;
        }, &b);
        w.restartBob(100, 150);
        const Trace t = w.run(20000);
        same(events(t, "relance"), "20 agree | 540 timeout",
             "participant relancé : un CANCEL, FAILURE (unknown-conversation), puis fin tout de suite");
        check(b && b->done(), "l'initiateur a fini");
    }
    {
        // bob n'arrête pas son action : l'abandon est refusé. Il n'y en a pas
        // d'autre : alice attend encore un délai de résultat, puis finit.
        World w;
        When* b = nullptr;
        w.start<When>(w.alice, 0, [&] {
            auto* x = new When(w.alice, "refus", wait_ms(60000), fact("jour"), 300, 500);
            x->setCancelOnTimeout(true);
            return x;
        }, &b);
        w.learn(100, "jour");
        const Trace t = w.run(20000);
        same(events(t, "refus"), "20 agree | 540 annulation refusee | 1040 timeout",
             "abandon refusé : un seul CANCEL, encore un délai de résultat, puis fin");
        same(events(t, "bob"), "100 fait (attendre 60000) | 530 continue", "bob n'a reçu qu'un CANCEL");
        check(b && b->done(), "l'initiateur a fini");
    }
    {
        // Sans demander l'abandon : cancel() vers un participant qui ne connaît
        // pas la conversation finit aussi tout de suite.
        World w;
        When* b = nullptr;
        w.start<When>(w.alice, 0, [&] {
            return new When(w.alice, "oubli", act("ouvrir"), fact("jour"), 300, 0);
        }, &b);
        w.restartBob(100, 150);
        w.alice->at_ms(1000, [&] { b->cancel(); });
        const Trace t = w.run(20000);
        same(events(t, "oubli"), "20 agree | 1020 annulation refusee",
             "cancel() : FAILURE (unknown-conversation) rapporté une fois");
        check(b && b->done(), "et la conversation finit, sans attendre un résultat qui ne viendra pas");
    }
    {
        // Courtier sans limite de durée : bob relancé ne connaît plus la
        // demande ; quand alice annule, le courtier ne reste pas en attente.
        World w;
        add_broker(w);
        Brokered* b = nullptr;
        w.start<Brokered>(w.alice, 0, [&] {
            return new Brokered(w.alice, "courtage", guarded(P::REQUEST_WHEN, act("ouvrir"), fact("jour")), 100000);
        }, &b);
        w.restartBob(1000, 1100);
        w.alice->at_ms(3000, [&] { note("courtage", b->cancel() ? "cancel" : "cancel impossible"); });
        const Trace t = w.run(20000);
        same(events(t, "courtage"),
             "20 agree | 20 targets 1 | 3000 cancel | 3040 annulation confirmee par courtier",
             "courtier sans limite : l'annulation aboutit, bob ne gardant rien");
        check(b && b->done(), "la conversation par courtier a fini");
        same(events(t, "courtier"), "", "aucun message non réclamé chez le courtier");
    }
    {
        // L'acteur de l'action peut être nommé par le nom de l'agent comme par
        // celui de la file que le participant écoute.
        struct Door : RequestWhenParticipant {
            Door(Agent* a) : RequestWhenParticipant(a, "porte-bob", 0) {}
            bool conditionHolds(const ACLMessage&, const sl::Node&) override { return true; }
            void performAction(const ACLMessage& req, const sl::Node& action) override {
                respond(req.getConversationId(), informDone(action));
            }
        };
        Trace trace;
        g_trace = &trace;
        {
            Node bob("bob", [](Agent* a) { a->languages().add(sl::language()); a->addBehaviour(new Door(a)); });
            Node alice("alice");
            auto ask = [&](const std::string& tag, const std::string& actor) {
                alice.at_ms(0, [&alice, tag, actor] {
                    alice.addBehaviour(new When(&alice, tag, act("ouvrir", "porte", actor), fact("jour"),
                                                1000, 0, "porte-bob"));
                });
            };
            ask("par-agent", "bob");
            ask("par-file", "porte-bob");
            ask("par-autre", "carol");
            SimExecutor s(options());
            s.add(bob); s.add(alice);
            s.runUntil(at(2000));
        }
        g_trace = nullptr;
        check(events(trace, "par-agent").rfind("20 agree | 20 inform", 0) == 0
                  && events(trace, "par-file").rfind("20 agree | 20 inform", 0) == 0,
              "acteur nommé par l'agent ou par la file : accepté (" + events(trace, "par-agent") + ")");
        same(events(trace, "par-autre"), "20 refuse (unexpected-actor carol)", "un autre agent : toujours REFUSE");
    }
}

// -- 9 bis. Acteur de l'action, fin de vie, INFORM sans AGREE ----------------------------------

static void test_lifetime()
{
    std::cout << "\n--- 9 bis. Acteur de l'action, :reply-by, INFORM sans AGREE ---\n";
    {
        World w;
        w.when(w.alice, 0, "autre", act("ouvrir", "porte", "carol"), fact("jour"));
        w.when(w.carol, 0, "global", act("ouvrir", "porte", "bob@ailleurs"), sl::truth(true));
        w.start<When>(w.mallory, 0, [&] {
            return new When(w.mallory, "suite", sl::actionSequence(act("ouvrir"), act("ouvrir", "porte", "dave")),
                            fact("jour"));
        });
        w.learn(500, "jour");
        const Trace t = w.run(2000);
        same(events(t, "autre"), "20 refuse (unexpected-actor carol)",
             "l'action est celle d'un autre agent : REFUSE");
        same(events(t, "global"), "20 agree | 20 inform " + done_of(act("ouvrir", "porte", "bob@ailleurs")),
             "le nom global de l'agent est accepté");
        same(events(t, "suite"), "20 refuse (unexpected-actor dave)",
             "suite d'actions : un acteur étranger suffit à refuser");
        same(events(t, "bob"), "10 fait (ouvrir porte)", "seule l'action de bob est faite");
    }
    {
        // Demande gardée 2 s au plus ; la condition ne devient vraie qu'à 3 s.
        World w;
        w.start<When>(w.alice, 0, [&] {
            auto* b = new When(w.alice, "bornee", act("ouvrir"), fact("jour"), 300);
            b->reply_by = "+00000000T000002000";
            return b;
        });
        w.start<When>(w.carol, 0, [&] {
            auto* b = new When(w.carol, "a-temps", act("mesurer"), fact("nuit"), 300);
            b->reply_by = "+00000000T000002000";
            return b;
        });
        w.learn(1000, "nuit");
        w.learn(3000, "jour");
        std::size_t kept = 99;
        w.bob->at_ms(2500, [&] { kept = w.guard->pendingCount(); });
        const Trace t = w.run(5000);
        same(events(t, "bob"), "1000 fait (mesurer porte) | 2010 expire alice",
             ":reply-by passé avant la condition : la demande n'est plus gardée, l'action n'est pas faite");
        check(kept == 0, "plus aucune demande gardée après l'échéance");
        same(events(t, "bornee"), "20 agree | 2020 failure (expired)",
             "l'initiateur a reçu l'AGREE, puis FAILURE (expired) à l'abandon ; :reply-by, plus long que 300 ms, est son délai");
        check(events(t, "a-temps").find("1010 inform") != std::string::npos,
              "une condition vraie avant l'échéance : l'action est faite");
    }
    {
        // :reply-by plus court que la réponse : l'initiateur en tire son délai.
        World w;
        w.start<When>(w.alice, 0, [&] {
            auto* b = new When(w.alice, "court", act("ouvrir"), fact("jour"), 5000, 0, "personne");
            b->reply_by = "+00000000T000000200";
            return b;
        });
        const Trace t = w.run(1000);
        same(events(t, "court"), "200 timeout", ":reply-by donné : c'est le délai de la première réponse");
    }
    {
        // Un participant qui envoie INFORM sans AGREE avant lui.
        struct Terse : Behaviour {
            ACLMessage req;
            Terse(Agent* a) : Behaviour(a) { listen("terse"); }
            void onStart() override { claim(messaging::MessageTemplate::forPerformatives({P::REQUEST_WHENEVER})); }
            void inform() {
                ACLMessage r = req.createReply(P::INFORM);
                r.setSender(AgentIdentifier{"terse"});
                r.setContent("fait");
                this_agent->transport().send(req.getSender().name, r);
            }
            void action() override {
                if (auto m = receive()) { req = *m; inform(); blockUntil(at(2000)); return; }
                if (ms(now()) == 2000) inform();
                block();
            }
            bool done() override { return false; }
        };
        World w;
        w.add("terse", [](Agent* a) { a->addBehaviour(new Terse(a)); });
        w.start<Whenever>(w.alice, 0, [&] {
            return new Whenever(w.alice, "sans-agree", act("ouvrir", "porte", "terse"), fact("jour"), 1000, 0, "terse");
        });
        const Trace t = w.run(5000);
        same(events(t, "sans-agree"), "20 inform fait | 2010 inform fait",
             "REQUEST_WHENEVER : un INFORM sans AGREE lève le délai de la première réponse");
    }
    {
        // CANCEL sans demande gardée : jamais vue, bob le dit ; déjà finie, il se tait.
        World w;
        w.start<When>(w.alice, 0, [&] { return new When(w.alice, "finie", act("ouvrir"), fact("jour")); });
        w.learn(100, "jour");
        auto cancel = [&](const std::string& conv) {
            ACLMessage c(P::CANCEL);
            c.setSender(AgentIdentifier{"dave"});
            c.addReceiver(AgentIdentifier{"bob"});
            c.setProtocol(FIPA_REQUEST_WHEN);
            c.setConversationId(conv);
            w.dave->transport().send("bob", c);
        };
        std::string done_conv;
        w.bob->at_ms(50, [&] { done_conv = w.guard->lastConversation; });
        w.dave->at_ms(500, [&] { cancel("jamais-vue"); });
        w.dave->at_ms(600, [&] { cancel(done_conv); });
        const Trace t = w.run(2000);
        check(!done_conv.empty(), "la conversation d'alice est connue de bob");
        same(events(t, "dave"), "520 failure de bob : (unknown-conversation)",
             "CANCEL d'une conversation jamais vue : FAILURE ; d'une conversation finie : pas de réponse");
    }
}

// -- 10. Temps réel -----------------------------------------------------------------------------

static void test_threads()
{
    std::cout << "\n--- 10. Autres threads, temps réel ---\n";
    constexpr int N = 60;

    /** (pret) devient vraie par un autre thread ; les actions répondent depuis des threads. */
    struct ThreadedGuard : RequestWhenParticipant {
        std::atomic<bool> ready{false};
        std::atomic<int>  withdrawn{0};
        std::mutex m;
        std::vector<std::thread> threads;
        explicit ThreadedGuard(Agent* a) : RequestWhenParticipant(a, "bob", 0) {}
        bool conditionHolds(const ACLMessage&, const sl::Node& c) override {
            return c.kind == sl::Node::Kind::True || (c.text == "pret" && ready);
        }
        void spawn(std::function<void()> fn) {
            std::lock_guard<std::mutex> lk(m);
            threads.emplace_back(std::move(fn));
        }
        void performAction(const ACLMessage& req, const sl::Node& action) override {
            if (action.children[1].text == "veiller") return;
            spawn([this, conv = req.getConversationId(), action] { respond(conv, informDone(action)); });
        }
        bool handleCancel(const ACLMessage& c) override {
            spawn([this, conv = c.getConversationId()] { confirmCancel(conv); });
            return true;
        }
        void handleWithdrawn(const ACLMessage&) override { ++withdrawn; }
    };
    struct Quick : RequestWhenInitiator {
        std::atomic<int>&informs, &cancels, &agrees;
        Quick(Agent* a, sl::Node action, sl::Node condition, std::atomic<int>& i, std::atomic<int>& k,
              std::atomic<int>& g)
            : RequestWhenInitiator(a, "alice", "bob", std::move(action), std::move(condition), "", 20000)
            , informs(i), cancels(k), agrees(g) {}
        void handleAgree(const ACLMessage&) override { ++agrees; }
        void handleInform(const ACLMessage&) override { ++informs; }
        void handleCancelConfirmed(const ACLMessage&) override { ++cancels; }
    };

    std::atomic<int> informs{0}, cancels{0}, agrees{0};
    std::vector<Quick*> to_cancel;
    ThreadedGuard* g = nullptr;
    auto bus = std::make_shared<MockBus>();
    Node bob("bob", [&](Agent* a) { g = new ThreadedGuard(a); a->addBehaviour(g); });
    Node alice("alice", [&](Agent* a) {
        for (int i = 0; i < N; ++i) {
            Quick* q = nullptr;
            switch (i % 3) {
            case 0:  q = new Quick(a, act("ouvrir"), fact("pret"), informs, cancels, agrees); break;
            case 1:  q = new Quick(a, act("ouvrir"), fact("jamais"), informs, cancels, agrees); break;
            default: q = new Quick(a, act("veiller"), sl::truth(true), informs, cancels, agrees); break;
            }
            if (i % 3) to_cancel.push_back(q);
            a->addBehaviour(q);
        }
    });
    bob.setTransport(std::make_shared<MockTransport>(bus));
    alice.setTransport(std::make_shared<MockTransport>(bus));

    RealExecutor eb, ea;
    eb.add(bob);   bob.setup();
    ea.add(alice); alice.setup();
    const auto t0 = std::chrono::steady_clock::now();
    std::thread tb([&] { eb.run(); });
    std::thread ta([&] { ea.run(); });
    std::thread canceller([&] { for (auto* q : to_cancel) q->cancel(); });
    // La condition devient vraie quand toutes les demandes sont gardées ou
    // annulées ; le signal est répété, comme le ferait un capteur.
    std::thread sensor([&] {
        while (agrees < N && std::chrono::steady_clock::now() - t0 < 15s) std::this_thread::sleep_for(1ms);
        g->ready = true;
        for (int i = 0; i < 20; ++i) g->conditionChanged();
    });
    ta.join();          // finit quand toutes les demandes ont leur issue
    canceller.join();
    sensor.join();
    // Chaque demande est retirée avant l'envoi de sa dernière réponse.
    const std::size_t left = g->pendingCount();
    eb.stop();
    tb.join();
    for (auto& t : g->threads) t.join();
    const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now() - t0).count();
    check(agrees == N && informs == N / 3 && cancels == 2 * N / 3,
          std::to_string(informs.load()) + " résultats et " + std::to_string(cancels.load()) +
          " annulations confirmées, attendu " + std::to_string(N / 3) + " et " + std::to_string(2 * N / 3));
    check(g->withdrawn == N / 3, std::to_string(g->withdrawn.load()) + " demandes retirées avant leur condition");
    check(left == 0, "plus aucune demande gardée");
    check(took < 15000, "aucun réveil perdu (" + std::to_string(took) + " ms)");
}

int main()
{
    std::cout << "=== Request-When ===\n";
    test_content();
    test_condition();
    test_never();
    test_refusals();
    test_cancel();
    test_concurrent();
    test_whenever();
    test_reply_to_and_broker();
    test_broker_guarded();
    test_give_up();
    test_lifetime();
    test_threads();
    std::cout << "\nRésultat : " << g_ok << " OK, " << g_fail << " FAIL\n";
    return g_fail > 0 ? 1 : 0;
}
