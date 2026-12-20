/*
 * test_deferred_reply.cpp - Réponse différée et annulation (Request, Contract Net)
 *
 * Simulation (10 ms par trajet, instants virtuels exacts) :
 *   Request :
 *     1. une demande de 60 s est différée, une autre est servie entre-temps,
 *        l'annulation à 10 s est confirmée, aucune réponse tardive
 *     2. délais séparés : pas d'AGREE ; AGREE puis pas de résultat ;
 *        réponse au CANCEL
 *     3. annulation refusée (défaut) : le résultat arrive quand même
 *     4. le résultat croise le CANCEL, ou finit malgré lui : handleInform()
 *     5. réponse déposée avant le retour de decide() ; REQUEST en double ;
 *        différée sans conversation-id
 *     6. trace JSON identique d'un lancement à l'autre
 *   Contract Net :
 *     7. le gagnant diffère : résultat, annulation confirmée, refusée
 *     8. annulation avant le choix d'une offre
 * Temps réel (RealExecutor, MockTransport) :
 *     9. respond(), confirmCancel() et cancel() depuis d'autres threads
 */

#include <gagent/core/Agent.hpp>
#include <gagent/core/Executor.hpp>
#include <gagent/messaging/MockTransport.hpp>
#include <gagent/protocols/ContractNet.hpp>
#include <gagent/protocols/Request.hpp>
#include <gagent/utils/Logger.hpp>

#include <atomic>
#include <chrono>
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
    std::cout << "  [" << (cond ? "OK  " : "FAIL") << "] " << label << "\n";
    cond ? g_ok++ : g_fail++;
}
static void same(const std::string& got, const std::string& want, const std::string& label)
{
    check(got == want, label + (got == want ? "" : " : obtenu '" + got + "', attendu '" + want + "'"));
}
static std::int64_t ms(time::TimePoint t) { return time::toMicros(t) / 1000; }
static time::TimePoint at(std::int64_t t) { return time::fromMicros(t * 1000); }

class Node : public Agent {
public:
    using Setup = std::function<void(Agent*)>;
    Node(std::string name, Setup s) : s_(std::move(s)) { setAgentName(name); }
    void setup() override { s_(this); }
private:
    Setup s_;
};

static SimExecutor::Options options(LinkModel link = {laws::constant(10ms)})
{
    SimExecutor::Options o;
    o.seed = 7;
    o.default_link = link;
    return o;
}

// -- Request ------------------------------------------------------------------

/** Note chaque rappel : "nom:contenu@instant ". */
struct Asker : RequestInitiator {
    std::string log;
    Asker(Agent* a, const std::string& content, int agree_ms = 5000, int result_ms = 120000,
          const std::string& target = "worker")
        : RequestInitiator(a, "boss", target, content, "", agree_ms, result_ms) {}
    void note(const std::string& k, const std::string& c = "") {
        log += k + (c.empty() ? "" : ":" + c) + "@" + std::to_string(ms(now())) + " ";
    }
    void handleAgree        (const ACLMessage&)   override { note("agree"); }
    void handleInform       (const ACLMessage& m) override { note("inform", m.getContent()); }
    void handleRefuse       (const ACLMessage& m) override { note("refuse", m.getContent()); }
    void handleFailure      (const ACLMessage& m) override { note("failure", m.getContent()); }
    void handleTimeout      ()                    override { note("timeout"); }
    void handleCancelConfirmed(const ACLMessage& m) override { note("cancelled", m.getContent()); }
    void handleCancelRefused  (const ACLMessage&)   override { note("cancel-refused"); }
};

enum class OnCancel { Refuse, Confirm, ConfirmLater, FinishAnyway };

/** "long <ms>" : différée ; "never" : différée sans fin ; "fast" : différée,
 *  répondue dans decide() ; autre : réponse immédiate. */
struct Worker : RequestParticipant {
    SimExecutor& sim; OnCancel on_cancel;
    int cancels = 0, late = 0, started = 0;
    Worker(Agent* a, SimExecutor& s, OnCancel c = OnCancel::Refuse)
        : RequestParticipant(a, "worker", 0), sim(s), on_cancel(c) {}

    static ACLMessage result(const std::string& c) {
        ACLMessage r(Perf::INFORM); r.setContent(c); return r;
    }
    Decision decide(const ACLMessage& q) override {
        const auto& c = q.getContent();
        if (c == "fast") { respond(q.getConversationId(), result("fast-done")); return Decision::Defer; }
        return c.rfind("long", 0) == 0 || c == "never" ? Decision::Defer : Decision::Reply;
    }
    ACLMessage handleRequest(const ACLMessage& q) override {
        ACLMessage r = q.createReply(Perf::INFORM); r.setContent("short-done"); return r;
    }
    void handleDeferred(const ACLMessage& q) override {
        ++started;
        if (q.getContent().rfind("long ", 0) != 0) return;
        const std::string conv = q.getConversationId();
        sim.schedule(sim.now() + std::chrono::milliseconds(std::stoi(q.getContent().substr(5))),
                     [this, conv] { if (!respond(conv, result("long-done"))) ++late; });
    }
    bool handleCancel(const ACLMessage& c) override {
        ++cancels;
        const std::string conv = c.getConversationId();
        switch (on_cancel) {
        case OnCancel::Refuse:       return false;
        case OnCancel::Confirm:      return confirmCancel(conv);
        case OnCancel::ConfirmLater:
            sim.schedule(sim.now() + 500ms, [this, conv] { confirmCancel(conv, "arrêté"); });
            return true;
        case OnCancel::FinishAnyway: return respond(conv, result("déjà fini"));
        }
        return false;
    }
};

struct RequestRun { std::string log; int cancels = 0, late = 0, started = 0; std::size_t pending = 0; };

static RequestRun ask(const std::string& content, OnCancel mode, int cancel_at = -1,
                      int agree_ms = 5000, int result_ms = 120000,
                      const std::string& target = "worker", int cancel_ms = -1)
{
    Worker* w = nullptr; Asker* q = nullptr;
    SimExecutor* simp = nullptr;
    Node nw("worker", [&](Agent* a) { w = new Worker(a, *simp, mode); a->addBehaviour(w); });
    Node nb("boss",   [&](Agent* a) { q = new Asker(a, content, agree_ms, result_ms, target);
                                       q->setCancelTimeout(cancel_ms); a->addBehaviour(q); });
    SimExecutor sim(options());
    simp = &sim;
    sim.add(nw); sim.add(nb);
    if (cancel_at >= 0) sim.schedule(at(cancel_at), [&] { q->cancel(); });
    sim.runUntil(at(300'000));
    return {q->log, w->cancels, w->late, w->started, w->pendingCount()};
}

/** Le scénario 1, avec des délais tirés au hasard ou fixes. */
static std::string main_scenario(LinkModel link, int& late, int& cancels)
{
    Worker* w = nullptr; Asker *big = nullptr, *small = nullptr;
    SimExecutor* simp = nullptr;
    Node nw("worker", [&](Agent* a) { w = new Worker(a, *simp, OnCancel::Confirm); a->addBehaviour(w); });
    Node nb("boss",   [&](Agent* a) {
        big = new Asker(a, "long 60000"); small = new Asker(a, "short");
        a->addBehaviour(big); a->addBehaviour(small);
    });
    SimExecutor sim(options(link));
    simp = &sim;
    sim.add(nw); sim.add(nb);
    sim.schedule(at(10'000), [&] { big->cancel(); });
    sim.runUntil(at(200'000));
    late = w->late; cancels = w->cancels;
    return big->log + "| " + small->log;
}

static void test_request()
{
    std::cout << "\n--- 1. Différée, annulée ---\n";
    int late = 0, cancels = 0;
    same(main_scenario({laws::constant(10ms)}, late, cancels),
         "agree@20 cancelled:cancelled@10020 | inform:short-done@20 ",
         "l'agent sert une autre demande ; annulation à 10 s confirmée à 10,02 s");
    check(cancels == 1 && late == 1, "handleCancel() appelé une fois ; la réponse tardive est refusée par respond()");
    same(ask("long 1000", OnCancel::Refuse).log, "agree@20 inform:long-done@1020 ",
         "sans annulation, le résultat arrive à la fin du travail");
    same(ask("never", OnCancel::ConfirmLater, 100).log, "agree@20 cancelled:arrêté@620 ",
         "confirmation différée de 500 ms");

    std::cout << "\n--- 2. Délais séparés ---\n";
    same(ask("x", OnCancel::Refuse, -1, 400, 9000, "ghost").log, "timeout@400 ",
         "pas d'AGREE : échéance au délai d'accord");
    auto mute = ask("never", OnCancel::Refuse, -1, 400, 9000);
    same(mute.log, "agree@20 timeout@9020 ", "AGREE puis silence : échéance au délai de résultat");
    check(mute.pending == 1, "la demande sans réponse reste en attente chez le participant");
    same(ask("x", OnCancel::Refuse, 100, 400, 9000, "ghost").log, "timeout@500 ",
         "CANCEL sans réponse : échéance 400 ms après son envoi");
    same(ask("never", OnCancel::ConfirmLater, 100, 400, 9000).log, "agree@20 timeout@500 ",
         "arrêt en 500 ms, délai d'accord de 400 ms : jugé muet");
    same(ask("never", OnCancel::ConfirmLater, 100, 400, 9000, "worker", 2000).log,
         "agree@20 cancelled:arrêté@620 ", "délai d'annulation de 2 s : l'arrêt est confirmé");
    same(ask("x", OnCancel::Refuse, 100, 400, 9000, "ghost", 2000).log, "timeout@2100 ",
         "agent muet : échéance 2 s après le CANCEL");
    same(ask("x", OnCancel::Refuse, -1, 400, 9000, "ghost", 2000).log, "timeout@400 ",
         "le délai d'accord reste celui de timeout_ms");

    std::cout << "\n--- 3. Annulation refusée ---\n";
    auto no = ask("long 1000", OnCancel::Refuse, 100);
    same(no.log, "agree@20 cancel-refused@120 inform:long-done@1020 ", "refus, puis le résultat");
    check(no.cancels == 1 && no.pending == 0, "rien ne reste en attente");

    std::cout << "\n--- 4. Croisements ---\n";
    auto cross = ask("long 1000", OnCancel::Confirm, 1015);   // résultat parti à 1010
    same(cross.log, "agree@20 inform:long-done@1020 ", "le résultat a croisé le CANCEL : c'est un résultat");
    check(cross.cancels == 0, "handleCancel() n'est pas appelé pour une demande finie");
    same(ask("long 1000", OnCancel::FinishAnyway, 100).log, "agree@20 inform:déjà fini@120 ",
         "respond() après le CANCEL : un résultat, pas une confirmation");
    same(ask("short", OnCancel::Confirm, 15).log, "inform:short-done@20 ",
         "demande immédiate : le CANCEL arrive trop tard");

    std::cout << "\n--- 5. Cas limites ---\n";
    auto fast = ask("fast", OnCancel::Refuse);
    same(fast.log, "agree@20 inform:fast-done@20 ", "réponse déposée dans decide() : AGREE part d'abord");
    {
        Worker* w = nullptr; SimExecutor* simp = nullptr;
        std::vector<std::string> got;
        struct Sink : Behaviour {
            std::vector<std::string>& g;
            Sink(Agent* a, std::vector<std::string>& v) : Behaviour(a), g(v) {}
            void action() override {
                while (auto m = receiveUnclaimed()) g.push_back(ACLMessage::performativeToString(m->getPerformative()));
                block();
            }
            bool done() override { return false; }
        };
        Node nw("worker", [&](Agent* a) { w = new Worker(a, *simp); a->addBehaviour(w); });
        Node nb("boss",   [&](Agent* a) { a->addBehaviour(new Sink(a, got)); });
        SimExecutor sim(options());
        simp = &sim;
        sim.add(nw); sim.add(nb);
        auto post = [&](const std::string& conv) {
            ACLMessage q(Perf::REQUEST);
            q.setSender(AgentIdentifier{"boss"}); q.addReceiver(AgentIdentifier{"worker"});
            q.setContent("long 1000"); q.setProtocol("fipa-request"); q.setConversationId(conv);
            sim.simTransport().send("worker", q);
        };
        post("c1"); post("c1"); post("");
        sim.runUntil(at(5000));
        check(w->started == 1, "REQUEST en double : le travail n'est lancé qu'une fois");
        check(got == std::vector<std::string>({"agree", "refuse", "inform"}),
              "un AGREE, un résultat ; sans conversation-id : REFUSE");
        check(w->pendingCount() == 0, "rien ne reste en attente");
    }

    std::cout << "\n--- 6. Reproductibilité ---\n";
    std::string traces[2];
    for (auto& t : traces) {
        std::ostringstream out;
        Logger::getInstance().setJsonSink(&out);
        main_scenario({laws::uniform(1ms, 50ms)}, late, cancels);
        Logger::getInstance().setJsonSink(nullptr);
        t = out.str();
    }
    check(!traces[0].empty() && traces[0] == traces[1],
          "trace JSON identique (" + std::to_string(traces[0].size()) + " octets)");
}

// -- Contract Net --------------------------------------------------------------

struct Buyer : ContractNetInitiator {
    std::string log;
    static ACLMessage cfp() { ACLMessage m(Perf::CFP); m.setContent("tâche"); return m; }
    Buyer(Agent* a, std::vector<std::string> accept, int proposal_ms, int result_ms)
        : ContractNetInitiator(a, "buyer", cfp(),
                               {AgentIdentifier{"p1"}, AgentIdentifier{"p2"}, AgentIdentifier{"p3"}},
                               proposal_ms, result_ms), accept_(std::move(accept)) {}
    std::vector<std::string> selectProposals(const std::vector<ACLMessage>& p) override {
        log += "offers" + std::to_string(p.size()) + "@" + std::to_string(ms(now())) + " ";
        return accept_;
    }
    void note(const char* k, const ACLMessage& m) {
        log += std::string(k) + ":" + m.getSender().name + "@" + std::to_string(ms(now())) + " ";
    }
    void handleInform         (const ACLMessage& m) override { note("inform", m); }
    void handleFailure        (const ACLMessage& m) override { note("failure", m); }
    void handleRefuse         (const ACLMessage& m) override { note("refuse", m); }
    void handleCancelConfirmed(const ACLMessage& m) override { note("cancelled", m); }
    void handleCancelRefused  (const ACLMessage& m) override { note("cancel-refused", m); }
private:
    std::vector<std::string> accept_;
};

/** Diffère sa tâche de <work> ms ; p3 refuse tout CFP. */
struct Seller : ContractNetParticipant {
    SimExecutor& sim; std::string me; int work; bool can_cancel;
    int executed = 0, late = 0;
    Seller(Agent* a, SimExecutor& s, const std::string& n, int w, bool c)
        : ContractNetParticipant(a, n), sim(s), me(n), work(w), can_cancel(c) {}
    ACLMessage prepareProposal(const ACLMessage&) override {
        return ACLMessage(me == "p3" ? Perf::REFUSE : Perf::PROPOSE);
    }
    Decision decide(const ACLMessage&) override { return work > 0 ? Decision::Defer : Decision::Reply; }
    void handleDeferred(const ACLMessage& m) override {
        const std::string conv = m.getConversationId();
        sim.schedule(sim.now() + std::chrono::milliseconds(work),
                     [this, conv] { if (!respond(conv, ACLMessage(Perf::INFORM))) ++late; });
    }
    ACLMessage executeTask(const ACLMessage&) override { ++executed; return ACLMessage(Perf::INFORM); }
    bool handleCancel(const ACLMessage& c) override {
        return can_cancel && confirmCancel(c.getConversationId());
    }
};

static std::string trade(std::vector<std::string> accept, int work, bool can_cancel, int cancel_at,
                         bool* all_done = nullptr, int proposal_ms = 2000)
{
    Buyer* b = nullptr; std::vector<Seller*> sellers; SimExecutor* simp = nullptr;
    auto seller = [&](const std::string& n) {
        return [&, n](Agent* a) { sellers.push_back(new Seller(a, *simp, n, work, can_cancel)); a->addBehaviour(sellers.back()); };
    };
    Node p1("p1", seller("p1")), p2("p2", seller("p2")), p3("p3", seller("p3"));
    Node nb("buyer", [&](Agent* a) { b = new Buyer(a, accept, proposal_ms, 20000); a->addBehaviour(b); });
    SimExecutor sim(options());
    simp = &sim;
    sim.add(p1); sim.add(p2); sim.add(p3); sim.add(nb);
    if (cancel_at >= 0) sim.schedule(at(cancel_at), [&] { b->cancel(); });
    sim.runUntil(at(60'000));
    if (all_done) {
        *all_done = b->done();
        for (auto* s : sellers) *all_done = *all_done && s->done();
    }
    return b->log;
}

static void test_contract_net()
{
    std::cout << "\n--- 7. Contract Net, tâche différée ---\n";
    bool done = false;
    same(trade({"p1"}, 0, false, -1), "refuse:p3@20 offers2@20 inform:p1@40 ", "tâche immédiate : comme avant");
    same(trade({"p1"}, 5000, true, -1, &done), "refuse:p3@20 offers2@20 inform:p1@5040 ", "le gagnant diffère de 5 s");
    check(done, "tous les behaviours se terminent");
    same(trade({"p1"}, 5000, true, 1000, &done), "refuse:p3@20 offers2@20 cancelled:p1@1020 ", "annulation confirmée");
    check(done, "tous les behaviours se terminent");
    same(trade({"p1", "p2"}, 5000, true, 1000), "refuse:p3@20 offers2@20 cancelled:p1@1020 cancelled:p2@1020 ",
         "deux gagnants, deux annulations");
    same(trade({"p1"}, 5000, false, 1000, &done), "refuse:p3@20 offers2@20 cancel-refused:p1@1020 inform:p1@5040 ",
         "annulation refusée : le résultat arrive");
    check(done, "tous les behaviours se terminent");
    same(trade({"p1"}, 1000, true, 1035), "refuse:p3@20 offers2@20 inform:p1@1040 ", "le résultat a croisé le CANCEL");

    std::cout << "\n--- 8. Annulation avant le choix ---\n";
    // CFP reçus à 10 ms ; CANCEL envoyé à 15 ms, reçu à 25 ms.
    same(trade({"p1"}, 5000, true, 15, &done), "refuse:p3@20 cancelled:p1@35 cancelled:p2@35 ",
         "les offres ont croisé le CANCEL : ignorées, aucune attribution");
    check(done, "tous les behaviours se terminent");
    same(trade({"p1"}, 5000, true, 0), "", "annulé avant l'envoi : rien ne part");
}

// -- :reply-to et CANCEL ---------------------------------------------------------

/** Note tout message que personne ne réclame : "perf:expéditeur:contenu@instant ". */
struct Ear : Behaviour {
    std::string log;
    Ear(Agent* a, const std::string& name) : Behaviour(a) { listen(name); }
    void action() override {
        while (auto m = receiveUnclaimed())
            log += ACLMessage::performativeToString(m->getPerformative()) + ":" + m->getSender().name +
                   ":" + m->getContent() + "@" + std::to_string(ms(now())) + " ";
        block();
    }
    bool done() override { return false; }
};

static void test_cancel_reply_to()
{
    std::cout << "\n--- 9. :reply-to : la réponse à un CANCEL revient à celui qui annule ---\n";
    {
        // Request : les réponses vont à carol, la confirmation du CANCEL à boss.
        struct Designating : Asker {
            using Asker::Asker;
            void prepareRequest(ACLMessage& r) override { r.addReplyTo(AgentIdentifier{"carol"}); }
        };
        for (OnCancel mode : {OnCancel::Confirm, OnCancel::ConfirmLater, OnCancel::Refuse}) {
            Worker* w = nullptr; Designating* q = nullptr; Ear* ear = nullptr;
            SimExecutor* simp = nullptr;
            Node nw("worker", [&](Agent* a) { a->addBehaviour(w = new Worker(a, *simp, mode)); });
            Node nc("carol",  [&](Agent* a) { a->addBehaviour(ear = new Ear(a, "carol")); });
            Node nb("boss",   [&](Agent* a) { a->addBehaviour(q = new Designating(a, "never", 5000, 2000)); });
            SimExecutor sim(options());
            simp = &sim;
            sim.add(nw); sim.add(nc); sim.add(nb);
            sim.schedule(at(1000), [&] { q->cancel(); });
            sim.runUntil(at(20'000));
            if (mode == OnCancel::Confirm)
                same(q->log, "cancelled:cancelled@1020 ", "Request : la confirmation revient à l'initiateur");
            else if (mode == OnCancel::ConfirmLater)
                same(q->log, "cancelled:arrêté@1520 ", "Request : la confirmation différée aussi");
            else
                same(q->log, "cancel-refused@1020 timeout@3020 ", "Request : le refus du CANCEL aussi");
            same(ear->log, "agree:worker:@20 ", "carol, désignée par :reply-to, ne reçoit que l'AGREE");
        }
    }
    {
        // Contract Net : boss lance un CFP dont les réponses vont à carol,
        // puis annule, avant et après l'attribution.
        for (bool accepted : {false, true}) {
            Seller* seller = nullptr; Ear *boss = nullptr, *carol = nullptr;
            SimExecutor* simp = nullptr;
            Node p1("p1", [&](Agent* a) { a->addBehaviour(seller = new Seller(a, *simp, "p1", 5000, true)); });
            Node nc("carol", [&](Agent* a) { a->addBehaviour(carol = new Ear(a, "carol")); });
            Node nb("boss",  [&](Agent* a) { a->addBehaviour(boss = new Ear(a, "boss")); });
            SimExecutor sim(options());
            simp = &sim;
            sim.add(p1); sim.add(nc); sim.add(nb);
            auto send = [&](Perf p, bool reply_to) {
                ACLMessage m(p);
                m.setSender(AgentIdentifier{"boss"});
                m.addReceiver(AgentIdentifier{"p1"});
                m.setConversationId("cnp-boss-1");
                m.setProtocol("fipa-contract-net");
                m.setReplyWith(p == Perf::CANCEL ? "annule" : "");
                if (reply_to) m.addReplyTo(AgentIdentifier{"carol"});
                nb.transport().send("p1", m);
            };
            sim.schedule(at(0), [&] { send(Perf::CFP, true); });
            if (accepted) sim.schedule(at(100), [&] { send(Perf::ACCEPT_PROPOSAL, false); });
            sim.schedule(at(1000), [&] { send(Perf::CANCEL, false); });
            sim.runUntil(at(20'000));
            same(boss->log, "inform:p1:cancelled@1020 ",
                 accepted ? "Contract Net, tâche en cours : la confirmation revient à celui qui annule"
                          : "Contract Net, avant l'attribution : la confirmation revient à celui qui annule");
            same(carol->log, "propose:p1:@20 ", "carol, désignée par le CFP, ne reçoit que l'offre");
            check(seller->done(), "le participant a fini");
        }
    }
}

// -- :reply-by -------------------------------------------------------------------

static void test_reply_by()
{
    std::cout << "\n--- 9 bis. :reply-by : échéance d'une demande différée ---\n";
    struct Dated : Asker {
        std::string by;
        Dated(Agent* a, const std::string& content, std::string by_, int agree_ms, int result_ms)
            : Asker(a, content, agree_ms, result_ms), by(std::move(by_)) {}
        void prepareRequest(ACLMessage& r) override { r.setReplyBy(by); }
    };
    struct Noting : Worker {
        std::string expired;
        using Worker::Worker;
        void handleExpired(const ACLMessage& q) override {
            expired += q.getContent() + "@" + std::to_string(ms(now())) + " ";
        }
    };
    auto run = [](const std::string& content, const std::string& by, int agree_ms, std::string& expired,
                  int& late, std::size_t& pending) {
        Noting* w = nullptr; Dated* q = nullptr; SimExecutor* simp = nullptr;
        Node nw("worker", [&](Agent* a) { a->addBehaviour(w = new Noting(a, *simp)); });
        Node nb("boss",   [&](Agent* a) { a->addBehaviour(q = new Dated(a, content, by, agree_ms, 3000)); });
        SimExecutor sim(options());
        simp = &sim;
        sim.add(nw); sim.add(nb);
        sim.runUntil(at(60'000));
        expired = w->expired; late = w->late; pending = w->pendingCount();
        return q->log;
    };
    std::string expired; int late = 0; std::size_t pending = 9;
    // Travail de 5 s, réponse voulue sous 2 s : le participant abandonne à 2010 ms.
    same(run("long 5000", "+00000000T000002000", 5000, expired, late, pending), "agree@20 failure:(expired)@2020 ",
         "l'initiateur apprend l'abandon par FAILURE (expired), sans attendre son délai");
    same(expired, "long 5000@2010 ", "le participant abandonne la demande à l'échéance");
    check(late == 1 && pending == 0, "respond() après l'échéance rend faux ; plus rien n'est gardé");
    // Travail de 1 s : il finit avant l'échéance.
    same(run("long 1000", "+00000000T000002000", 5000, expired, late, pending), "agree@20 inform:long-done@1020 ",
         "réponse avant l'échéance : rien ne change");
    check(expired.empty() && late == 0 && pending == 0, "aucun abandon");
    // :reply-by plus court que le délai d'AGREE donné : il le remplace.
    Asker* q = nullptr;
    struct Short : Asker {
        using Asker::Asker;
        void prepareRequest(ACLMessage& r) override { r.setReplyBy("+00000000T000000300"); }
    };
    Node nb("boss", [&](Agent* a) { a->addBehaviour(q = new Short(a, "x", 5000, 5000, "personne")); });
    SimExecutor sim(options());
    sim.add(nb);
    sim.runUntil(at(10'000));
    same(q->log, "timeout@300 ", "initiateur : :reply-by est le délai de la première réponse");
}

// -- Temps réel -----------------------------------------------------------------

static void test_threads()
{
    std::cout << "\n--- 10. Autres threads, temps réel ---\n";
    constexpr int N = 60;

    struct ThreadedWorker : RequestParticipant {
        std::vector<std::thread> threads;
        explicit ThreadedWorker(Agent* a) : RequestParticipant(a, "worker", 0) {}
        Decision decide(const ACLMessage&) override { return Decision::Defer; }
        void handleDeferred(const ACLMessage& q) override {
            if (q.getContent() == "never") return;
            threads.emplace_back([this, conv = q.getConversationId()] {
                ACLMessage r(Perf::INFORM); r.setContent("ok");
                respond(conv, r);
            });
        }
        bool handleCancel(const ACLMessage& c) override {
            threads.emplace_back([this, conv = c.getConversationId()] { confirmCancel(conv); });
            return true;
        }
    };
    struct Quick : RequestInitiator {
        std::atomic<int>&informs, &cancels, &agrees;
        Quick(Agent* a, const std::string& c, std::atomic<int>& i, std::atomic<int>& k, std::atomic<int>& g)
            : RequestInitiator(a, "boss", "worker", c, "", 20000), informs(i), cancels(k), agrees(g) {}
        void handleAgree(const ACLMessage&) override { ++agrees; }
        void handleInform(const ACLMessage&) override { ++informs; }
        void handleCancelConfirmed(const ACLMessage&) override { ++cancels; }
    };

    std::atomic<int> informs{0}, cancels{0}, agrees{0};
    std::vector<Quick*> to_cancel;
    ThreadedWorker* w = nullptr;
    auto bus = std::make_shared<MockBus>();
    Node worker("worker", [&](Agent* a) { w = new ThreadedWorker(a); a->addBehaviour(w); });
    Node boss("boss", [&](Agent* a) {
        for (int i = 0; i < N; ++i) {
            auto* q = new Quick(a, i % 2 ? "never" : "work", informs, cancels, agrees);
            if (i % 2) to_cancel.push_back(q);
            a->addBehaviour(q);
        }
    });
    worker.setTransport(std::make_shared<MockTransport>(bus));
    boss.setTransport(std::make_shared<MockTransport>(bus));

    RealExecutor ew, eb;
    ew.add(worker); worker.setup();
    eb.add(boss);   boss.setup();
    const auto t0 = std::chrono::steady_clock::now();
    std::thread tw([&] { ew.run(); });
    std::thread canceller([&] { for (auto* q : to_cancel) q->cancel(); });
    std::thread tb([&] { eb.run(); });
    tb.join();          // finit quand toutes les demandes ont leur issue
    canceller.join();
    ew.stop();
    tw.join();
    for (auto& t : w->threads) t.join();
    const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now() - t0).count();
    check(informs == N / 2 && cancels == N / 2 && agrees == N,
          std::to_string(informs.load()) + " résultats et " + std::to_string(cancels.load()) +
          " annulations confirmées, attendu " + std::to_string(N / 2) + " de chaque");
    check(took < 15000, "aucun réveil perdu (" + std::to_string(took) + " ms)");
}

int main()
{
    std::cout << "=== test_deferred_reply ===\n";
    test_request();
    test_contract_net();
    test_cancel_reply_to();
    test_reply_by();
    test_threads();
    std::cout << "\n=== " << g_ok << " OK, " << g_fail << " FAIL ===\n";
    return g_fail == 0 ? 0 : 1;
}
