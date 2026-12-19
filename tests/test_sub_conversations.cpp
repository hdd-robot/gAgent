/*
 * test_sub_conversations.cpp - Conversations filles : aiguillage, sous-
 * traitance et annulation en cascade
 *
 *   1. identifiants, transport, aiguillage par conversation mère
 *   2. Contract Net : le gagnant sous-traite, le résultat remonte,
 *      l'annulation descend (confirmée, refusée, sans réponse)
 *   3. trois niveaux : Contract Net, Request, Request
 *   4. un but et ses conversations des quatre protocoles ; deux buts à la fois
 *   5. emplois refusés ; abonnements de deux buts du même agent
 *   6. trace identique ; vrais threads
 * Simulation : 10 ms par trajet.
 */

#include <gagent/core/Agent.hpp>
#include <gagent/core/Executor.hpp>
#include <gagent/messaging/MockTransport.hpp>
#include <gagent/protocols/ContractNet.hpp>
#include <gagent/protocols/Propose.hpp>
#include <gagent/protocols/Request.hpp>
#include <gagent/protocols/SubscribeNotify.hpp>
#include <gagent/utils/Logger.hpp>

#include <atomic>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace gagent;
using namespace gagent::messaging;
using namespace gagent::protocols;
using namespace std::chrono_literals;
using Perf = ACLMessage::Performative;

static int g_ok = 0, g_fail = 0;
static void check(bool cond, const std::string& label)
{
    std::cout << "  [" << (cond ? "OK  " : "FAIL") << "] " << label << std::endl;
    cond ? g_ok++ : g_fail++;
}
static void same(const std::string& got, const std::string& want, const std::string& label)
{
    check(got == want, label + (got == want ? "" : " : obtenu '" + got + "', attendu '" + want + "'"));
}
static std::int64_t ms(time::TimePoint t) { return time::toMicros(t) / 1000; }
static time::TimePoint at(std::int64_t t) { return time::fromMicros(t * 1000); }

struct Node : Agent {
    std::function<void(Agent*)> s;
    Node(const std::string& name, std::function<void(Agent*)> f) : s(std::move(f)) { setAgentName(name); }
    void setup() override { s(this); }
};
static SimExecutor::Options options(LinkModel link = {laws::constant(10ms)})
{
    SimExecutor::Options o; o.seed = 3; o.default_link = link; return o;
}
static ACLMessage inform(const std::string& c) { ACLMessage m(Perf::INFORM); m.setContent(c); return m; }

struct Log {
    std::string text;
    void add(const std::string& who, const std::string& what, time::TimePoint t) {
        text += who + ":" + what + "@" + std::to_string(ms(t)) + " ";
    }
};

/** Demande dont chaque issue est notée ; 'result' reçoit le résultat. */
struct Ask : RequestInitiator {
    Log& log; std::string me;
    std::function<void(const std::string&)> result;
    Ask(Agent* a, Log& l, const std::string& name, const std::string& target, int timeout_ms = 60000,
        std::function<void(const std::string&)> r = nullptr)
        : RequestInitiator(a, name, target, "travail", "", timeout_ms), log(l), me(name), result(std::move(r)) {}
    void handleInform(const ACLMessage& m) override {
        log.add(me, "reçoit " + m.getContent(), now());
        if (result) result(m.getContent());
    }
    void handleTimeout() override { log.add(me, "échéance", now()); }
    void handleCancelConfirmed(const ACLMessage&) override { log.add(me, "annulé", now()); }
    void handleCancelRefused(const ACLMessage&) override { log.add(me, "refusé", now()); }
};

enum class Mode { Confirm, Refuse, Mute };

/** Travaille 5 s, ou confie le travail à 'next'. */
struct Worker : RequestParticipant {
    Log& log; SimExecutor& sim; std::string me, next; Mode mode;
    Worker(Agent* a, Log& l, SimExecutor& s, const std::string& n, const std::string& nx = "", Mode m = Mode::Confirm)
        : RequestParticipant(a, n, 0), log(l), sim(s), me(n), next(nx), mode(m) {}
    Decision decide(const ACLMessage&) override { return Decision::Defer; }
    void handleDeferred(const ACLMessage& q) override {
        const std::string conv = q.getConversationId();
        if (next.empty()) {
            sim.schedule(sim.now() + 5s, [this, conv] { respond(conv, inform("fait")); });
            return;
        }
        auto* sub = new Ask(this_agent, log, me, next, 60000,
                            [this, conv](const std::string& r) { respond(conv, inform(r)); });
        sub->setParentConversation(conv);
        this_agent->addBehaviour(sub);
    }
    bool handleCancel(const ACLMessage& c) override {
        if (!next.empty()) return cascadeCancel(c);
        log.add(me, "CANCEL", now());
        if (mode == Mode::Refuse) return false;
        if (mode == Mode::Confirm) confirmCancel(c.getConversationId());
        return true;
    }
};

/** Contractant ; p1 sous-traite à "b". */
struct Contractor : ContractNetParticipant {
    Log& log; std::string me; int sub_timeout;
    Contractor(Agent* a, Log& l, const std::string& n, int t) : ContractNetParticipant(a, n), log(l), me(n), sub_timeout(t) {}
    ACLMessage prepareProposal(const ACLMessage&) override { return ACLMessage(Perf::PROPOSE); }
    ACLMessage executeTask(const ACLMessage&) override { return inform("?"); }
    Decision decide(const ACLMessage&) override { return Decision::Defer; }
    void handleDeferred(const ACLMessage& acc) override {
        const std::string conv = acc.getConversationId();
        auto* sub = new Ask(this_agent, log, me, "b", sub_timeout,
                            [this, conv](const std::string& r) { respond(conv, inform(r)); });
        sub->setParentConversation(conv);
        this_agent->addBehaviour(sub);
    }
    bool handleCancel(const ACLMessage& c) override { return cascadeCancel(c); }
};

struct Client : ContractNetInitiator {
    Log& log;
    static ACLMessage cfp() { ACLMessage m(Perf::CFP); m.setContent("tâche"); return m; }
    Client(Agent* a, Log& l) : ContractNetInitiator(a, "client", cfp(),
        {AgentIdentifier{"p1"}, AgentIdentifier{"p2"}, AgentIdentifier{"p3"}}, 2000, 60000), log(l) {}
    std::vector<std::string> selectProposals(const std::vector<ACLMessage>&) override { return {"p1"}; }
    void handleInform(const ACLMessage& m) override { log.add("client", "reçoit " + m.getContent(), now()); }
    void handleCancelConfirmed(const ACLMessage&) override { log.add("client", "annulé", now()); }
    void handleCancelRefused(const ACLMessage&) override { log.add("client", "refusé", now()); }
};

/** Client -> p1 (sur trois offres) -> b [-> c]. */
static std::string subcontract(int cancel_at, Mode mode = Mode::Confirm, bool third = false,
                               int sub_timeout = 60000, LinkModel link = {laws::constant(10ms)})
{
    Log log; SimExecutor* simp = nullptr; Client* cl = nullptr;
    std::vector<Agent*> contractors;
    auto contractor = [&](const std::string& n) {
        return [&, n](Agent* a) { contractors.push_back(a); a->addBehaviour(new Contractor(a, log, n, sub_timeout)); };
    };
    Node p1("p1", contractor("p1")), p2("p2", contractor("p2")), p3("p3", contractor("p3"));
    Node b("b", [&](Agent* a) { a->addBehaviour(new Worker(a, log, *simp, "b", third ? "c" : "", mode)); });
    Node c("c", [&](Agent* a) { a->addBehaviour(new Worker(a, log, *simp, "c", "", mode)); });
    Node n("client", [&](Agent* a) { cl = new Client(a, log); a->addBehaviour(cl); });
    SimExecutor sim(options(link));
    simp = &sim;
    for (Agent* a : std::initializer_list<Agent*>{&p1, &p2, &p3, &b, &c, &n}) sim.add(*a);
    if (cancel_at >= 0) sim.schedule(at(cancel_at), [&] { cl->cancel(); });
    sim.runUntil(at(100'000));
    for (Agent* a : contractors)
        if (a->subConversations()->count(cl->conversationId())) log.text += "RESTE ";
    if (!cl->done()) log.text += "PAS FINI ";
    return log.text;
}

// -- 4. Un but -----------------------------------------------------------------

struct Topic : SubscribeParticipant {
    using SubscribeParticipant::SubscribeParticipant;
};
struct Offer : ProposeInitiator {
    Log& log;
    Offer(Agent* a, Log& l, const std::string& n) : ProposeInitiator(a, n, "server", "offre", "", 60000), log(l) {}
    void handleCancelConfirmed(const ACLMessage&) override { log.add("offre", "annulé", now()); }
    void handleCancelRefused(const ACLMessage&) override { log.add("offre", "refusé", now()); }
};
struct Undecided : ProposeResponder {
    using ProposeResponder::ProposeResponder;
    Decision evaluateProposal(const ACLMessage&) override { return Decision::Defer; }
    bool handleCancel(const ACLMessage&, Status) override { return true; }
};

/** Lit tout ce qui touche à un but, hors conversations déjà réclamées. */
struct Goal : Behaviour {
    std::string root, got;
    Goal(Agent* a, const std::string& r) : Behaviour(a), root(r) {
        listen("boss");
        claim(MessageTemplate::conversationTree(root));
    }
    void action() override { while (auto m = receive()) got += m->getContent() + " "; block(); }
    bool done() override { return false; }
};

static ACLMessage msg(Perf p, const std::string& conv, const std::string& content, const std::string& proto = "")
{
    ACLMessage m(p);
    m.setSender(AgentIdentifier{"x"}); m.setConversationId(conv); m.setContent(content);
    if (!proto.empty()) m.setProtocol(proto);
    return m;
}

static void test_routing()
{
    std::cout << "\n--- 1. Identifiants et aiguillage ---\n";
    check(childConversationId("a-1", "b-2") == "a-1/b-2" && isBelowConversation("a-1/b-2", "a-1") &&
          isBelowConversation("a-1/b-2/c-3", "a-1") && !isBelowConversation("a-12/b-2", "a-1") &&
          !isBelowConversation("a-1", "a-1") && !isBelowConversation("a-1/b", ""), "a-1/b-2 est sous a-1, a-12/b-2 non");
    ACLMessage m = msg(Perf::INFORM, "cnp-client-12-1/req-p1-34-2/req-b-5-9", "ok");
    auto back = ACLMessage::parse(m.toString());
    check(back && back->getConversationId() == m.getConversationId(), "identifiant gardé par le transport");

    auto mb = std::make_shared<Mailbox>(nullptr, "boss");
    const auto g1 = mb->openInbox(), g2 = mb->openInbox(), deep = mb->openInbox(), exact = mb->openInbox(),
               part = mb->openInbox(), any = mb->openInbox();
    mb->addRule(any, MessageTemplate::forPerformatives({Perf::INFORM, Perf::REQUEST}));
    mb->addRule(g1, MessageTemplate::conversationTree("g-1"));
    mb->addRule(g2, MessageTemplate::conversationTree("g-2"));
    mb->addRule(deep, MessageTemplate::conversationTree("g-1/h-3"));
    mb->addRule(exact, MessageTemplate::conversation("g-1/r-4"));
    mb->addRule(part, MessageTemplate::forProtocol("fipa-request", {Perf::REQUEST}));
    auto to = [&](const ACLMessage& x, Mailbox::InboxId id) {
        mb->push(x);
        return mb->tryTake(id).has_value() && mb->pendingTotal() == 0;
    };
    check(to(msg(Perf::INFORM, "g-1", "", "fipa-request"), g1) && to(msg(Perf::INFORM, "g-1/r-1", "", "fipa-request"), g1) &&
          to(msg(Perf::INFORM, "g-2/r-1", ""), g2), "chaque but reçoit ses réponses, pas celles de l'autre");
    check(to(msg(Perf::INFORM, "g-1/r-4", ""), exact), "la conversation exacte l'emporte");
    check(to(msg(Perf::INFORM, "g-1/h-3/r-9", ""), deep), "la mère la plus proche l'emporte");
    check(to(msg(Perf::REQUEST, "g-1/r-7", "", "fipa-request"), part), "une REQUEST du but va au participant");
    check(to(msg(Perf::INFORM, "g-12/r-1", ""), any), "g-12 n'est pas sous g-1");
}

static void test_goal()
{
    std::cout << "\n--- 4. Un but, quatre protocoles ---\n";
    Log log; SimExecutor* simp = nullptr; Agent* boss = nullptr; Goal *one = nullptr, *two = nullptr;
    std::string ra, rb; int ended = 0, left = -1; std::int64_t ended_at = -1;
    Topic* topic = nullptr;
    Node server("server", [&](Agent* a) {
        a->addBehaviour(new Worker(a, log, *simp, "server"));
        a->addBehaviour(topic = new Topic(a, "server"));
        a->addBehaviour(new Undecided(a, "server"));
    });
    struct Call : ContractNetInitiator {   // personne ne répond à ce CFP
        Call(Agent* a) : ContractNetInitiator(a, "boss", ACLMessage(Perf::CFP), {AgentIdentifier{"absent"}}, 1000, 1000) {}
        std::vector<std::string> selectProposals(const std::vector<ACLMessage>&) override { return {}; }
    };
    Node nb("boss", [&](Agent* a) {
        boss = a;
        ra = makeConversationId(a, "goal", "boss");
        rb = makeConversationId(a, "goal", "boss");
        a->addBehaviour(one = new Goal(a, ra));
        a->addBehaviour(two = new Goal(a, rb));
        auto add = [&](auto* b, const std::string& root) { b->setParentConversation(root); a->addBehaviour(b); };
        add(new Ask(a, log, "boss", "server"), ra);
        add(new SubscribeInitiator(a, "boss", "server", "t"), ra);
        add(new SubscribeInitiator(a, "boss", "server", "t"), rb);
        add(new Offer(a, log, "boss"), ra);
        add(new Call(a), ra);
        add(new Ask(a, log, "autre", "server"), rb);
    });
    SimExecutor sim(options());
    simp = &sim;
    sim.add(server); sim.add(nb);
    std::size_t subs = 0, cancelled = 0;
    sim.schedule(at(90), [&] {
        subs = topic->subscriberCount();
        sim.simTransport().send("boss", msg(Perf::INFORM, ra + "/note", "note-1"));
        sim.simTransport().send("boss", msg(Perf::INFORM, rb + "/note", "note-2"));
    });
    sim.schedule(at(110), [&] {
        cancelled = boss->subConversations()->cancel(ra, [&] { ++ended; ended_at = ms(sim.now()); left = int(boss->subConversations()->count(rb)); });
    });
    sim.runUntil(at(20'000));
    check(subs == 2, "deux buts du même agent : deux abonnements, aucun n'efface l'autre");
    same(one->got + "| " + two->got, "note-1 | note-2 ", "messages libres : chacun à son but");
    check(cancelled == 4 && topic->subscriberCount() == 1, "quatre conversations annulées ; l'abonnement de l'autre but reste");
    same(log.text, "server:CANCEL@120 boss:annulé@130 offre:annulé@130 autre:reçoit fait@5020 ",
         "Request et Propose confirmés ; la demande de l'autre but aboutit");
    // L'abonnement finit à la confirmation de son CANCEL ; la dernière est le CFP sans réponse.
    check(ended == 1 && ended_at == 1110 && left == 2,
          "prévenu une fois, quand la dernière est finie (" + std::to_string(ended_at) + " ms) ; l'autre but continue");
    bool now_called = false;
    check(boss->subConversations()->cancel("inconnu", [&] { now_called = true; }) == 0 && now_called,
          "rien à annuler : prévenu tout de suite");
}

static void test_misuse()
{
    std::cout << "\n--- 5. Emplois refusés ---\n";
    Log log;
    Node n("n", [](Agent*) {});
    auto throws = [](auto f) { try { f(); } catch (const std::logic_error&) { return true; } return false; };
    Ask a(&n, log, "n", "x");
    a.setParentConversation("g-1");
    check(throws([&] { a.setParentConversation("g-2"); }), "deux mères");
    Ask b(&n, log, "n", "x");
    check(throws([&] { b.setParentConversation(""); }), "mère vide");
    {
        Ask gone(&n, log, "n", "x");
        gone.setParentConversation("g-1");
        check(n.subConversations()->count("g-1") == 2, "inscrite dès setParentConversation()");
    }
    check(n.subConversations()->count("g-1") == 1, "détruite avant de partir : oubliée");
}

static void test_threads()
{
    std::cout << "\n--- 6. Trace et vrais threads ---\n";
    auto trace = [] {
        std::ostringstream out;
        Logger::getInstance().setJsonSink(&out);
        subcontract(1000, Mode::Confirm, true, 60000, {laws::uniform(1ms, 50ms)});
        Logger::getInstance().setJsonSink(nullptr);
        return out.str();
    };
    const auto t1 = trace(), t2 = trace();
    check(!t1.empty() && t1 == t2, "trace JSON identique (" + std::to_string(t1.size()) + " octets)");

    struct Middle : RequestParticipant {
        explicit Middle(Agent* a) : RequestParticipant(a, "mid", 0) {}
        Decision decide(const ACLMessage&) override { return Decision::Defer; }
        void handleDeferred(const ACLMessage& q) override {
            auto* s = new RequestInitiator(this_agent, "mid", "end", "x", "", 20000);
            s->setParentConversation(q.getConversationId());
            this_agent->addBehaviour(s);
        }
        bool handleCancel(const ACLMessage& c) override { return cascadeCancel(c); }
    };
    struct End : RequestParticipant {
        std::atomic<int>& cancels;
        End(Agent* a, std::atomic<int>& c) : RequestParticipant(a, "end", 0), cancels(c) {}
        Decision decide(const ACLMessage&) override { return Decision::Defer; }
        bool handleCancel(const ACLMessage& c) override { ++cancels; return confirmCancel(c.getConversationId()); }
    };
    struct Quick : RequestInitiator {
        std::atomic<int>& ok;
        Quick(Agent* a, std::atomic<int>& o) : RequestInitiator(a, "boss", "mid", "x", "", 20000), ok(o) {}
        void handleAgree(const ACLMessage&) override { cancel(); }
        void handleCancelConfirmed(const ACLMessage&) override { ++ok; }
    };
    constexpr int N = 40;
    std::atomic<int> cancels{0}, ok{0};
    auto bus = std::make_shared<MockBus>();
    Node end("end", [&](Agent* a) { a->addBehaviour(new End(a, cancels)); });
    Node mid("mid", [&](Agent* a) { a->addBehaviour(new Middle(a)); });
    Node boss("boss", [&](Agent* a) { for (int i = 0; i < N; ++i) a->addBehaviour(new Quick(a, ok)); });
    RealExecutor ee, em, eb;
    for (Agent* a : std::initializer_list<Agent*>{&end, &mid, &boss}) a->setTransport(std::make_shared<MockTransport>(bus));
    ee.add(end); end.setup(); em.add(mid); mid.setup(); eb.add(boss); boss.setup();
    std::thread te([&] { ee.run(); }), tm([&] { em.run(); }), tb([&] { eb.run(); });
    tb.join();
    em.stop(); ee.stop(); tm.join(); te.join();
    check(ok == N && cancels == N, std::to_string(ok.load()) + " annulations descendues et confirmées sur " + std::to_string(N));
}

int main()
{
    std::cout << "=== test_sub_conversations ===\n";
    test_routing();

    std::cout << "\n--- 2. Contract Net, sous-traitance ---\n";
    // Attribution reçue par p1 à 30 ms, sous-demande reçue par b à 40 ms.
    same(subcontract(-1), "p1:reçoit fait@5050 client:reçoit fait@5060 ", "le résultat du sous-traitant remonte");
    same(subcontract(1000), "b:CANCEL@1020 p1:annulé@1030 client:annulé@1040 ", "l'annulation descend, la confirmation remonte");
    same(subcontract(1000, Mode::Refuse), "b:CANCEL@1020 p1:refusé@1030 p1:reçoit fait@5050 client:reçoit fait@5060 ",
         "le sous-traitant refuse : son résultat remonte quand même");
    same(subcontract(1000, Mode::Mute, false, 300), "p1:échéance@350 client:annulé@1020 ",
         "sous-demande déjà échue : annulation confirmée tout de suite");
    same(subcontract(1000, Mode::Mute, false, 1500), "b:CANCEL@1020 p1:échéance@2510 client:annulé@2520 ",
         "sous-traitant muet : confirmée à l'échéance de la sous-demande");

    std::cout << "\n--- 3. Trois niveaux ---\n";
    same(subcontract(-1, Mode::Confirm, true), "b:reçoit fait@5060 p1:reçoit fait@5070 client:reçoit fait@5080 ", "résultat");
    same(subcontract(1000, Mode::Confirm, true), "c:CANCEL@1030 b:annulé@1040 p1:annulé@1050 client:annulé@1060 ",
         "annulation jusqu'au dernier");

    test_goal();
    test_misuse();
    test_threads();
    std::cout << "\n=== " << g_ok << " OK, " << g_fail << " FAIL ===\n";
    return g_fail == 0 ? 0 : 1;
}
