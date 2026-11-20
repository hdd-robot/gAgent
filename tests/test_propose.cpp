/*
 * test_propose.cpp — Protocole FIPA Propose avec annulation (étape E3)
 *
 * Simulation (SimExecutor + SimTransport), agents « alice » (initiatrice)
 * et « bob » (répondant) :
 *   1. acceptation          5. annulation avant la réponse : confirmée
 *   2. refus                6. annulation qui croise une acceptation : refusée,
 *   3. offre perdue : échéance à t = timeout       l'acceptation est signalée
 *   4. décision différée après une délibération de 300 ms (runAsync)
 *   7. 1 000 offres, 10 % de perte dans chaque sens : chaque offre se
 *      termine (acceptée ou échéance), taux d'acceptation ≈ 0,9² = 0,81
 */

#include <gagent/core/Agent.hpp>
#include <gagent/core/Behaviour.hpp>
#include <gagent/core/Executor.hpp>
#include <gagent/protocols/Propose.hpp>

#include <cmath>
#include <functional>
#include <iostream>
#include <memory>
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
    using Factory = std::function<void(Agent*)>;
    Node(std::string name, Factory f) : f_(std::move(f)) { setAgentName(name); }
    void setup() override { f_(this); }
private:
    Factory f_;
};

/** Initiatrice qui note l'issue et ses instants. */
class Offer : public ProposeInitiator {
public:
    Offer(Agent* ag, const std::string& content, int timeout_ms,
          int cancel_at_ms = -1)
        : ProposeInitiator(ag, "alice", "bob", content, "", timeout_ms)
        , cancel_at_ms_(cancel_at_ms) {}

    void handleAccept(const ACLMessage&) override { accepted_seen = true; accept_at = ms(now()); }
    void handleReject(const ACLMessage&) override { reject_at = ms(now()); }
    void handleTimeout() override { timeout_at = ms(now()); }
    void handleCancelConfirmed(const ACLMessage&) override { cancel_done_at = ms(now()); }
    void handleCancelRefused(const ACLMessage&) override { cancel_done_at = ms(now()); }

    void action() override {
        if (cancel_at_ms_ >= 0 && !cancel_sent_) {
            auto t = time::fromMicros(cancel_at_ms_ * 1000LL);
            if (now() >= t) { cancel(); cancel_sent_ = true; }
        }
        ProposeInitiator::action();
        // Se réveiller aussi pour envoyer le CANCEL à l'instant voulu.
        if (!done() && cancel_at_ms_ >= 0 && !cancel_sent_)
            blockUntil(std::min(time::fromMicros(cancel_at_ms_ * 1000LL),
                                sched_.block_until.value_or(time::TimePoint::max())));
    }

    bool         accepted_seen = false;
    std::int64_t accept_at = -1, reject_at = -1, timeout_at = -1, cancel_done_at = -1;
private:
    int  cancel_at_ms_;
    bool cancel_sent_ = false;
};

/** Répondant : accepte si le contenu contient « ok », diffère si « later ». */
class Bob : public ProposeResponder {
public:
    explicit Bob(Agent* ag) : ProposeResponder(ag, "bob") {}
    Decision evaluateProposal(const ACLMessage& p) override {
        ++proposals;
        const auto& c = p.getContent();
        if (c.find("later") != std::string::npos) { deferred.push_back(p.getConversationId()); return Decision::Defer; }
        return c.find("ok") != std::string::npos ? Decision::Accept : Decision::Reject;
    }
    int proposals = 0;
    std::vector<std::string> deferred;
};

/** Délibération de 300 ms (runAsync, durée simulée), puis acceptation. */
class Deliberate : public Behaviour {
public:
    Deliberate(Agent* ag, Bob* bob) : Behaviour(ag), bob_(bob) {}
    void action() override {
        if (!job_ && !bob_->deferred.empty()) {
            conv_ = bob_->deferred.front();
            AsyncOptions o; o.sim_duration = laws::constant(300ms); o.label = "délibération";
            job_ = runAsync([] { return true; }, o);
        }
        if (job_ && job_->ready()) { bob_->respond(conv_, job_->get()); done_ = true; return; }
        block(10ms);
    }
    bool done() override { return done_; }
private:
    Bob* bob_;
    std::shared_ptr<AsyncResult<bool>> job_;
    std::string conv_;
    bool done_ = false;
};

struct Scenario {
    Offer* offer = nullptr;
    Bob*   bob   = nullptr;
};

static Scenario play(const std::string& content, int timeout_ms, int cancel_at_ms,
                     LinkModel link, bool with_deliberation = false,
                     std::function<void(SimTransport&)> tune = nullptr)
{
    // Les agents vivent jusqu'à la fin du programme : les pointeurs restent valides.
    Scenario sc;
    SimExecutor::Options o; o.seed = 11; o.default_link = link;
    auto* sim = new SimExecutor(o);
    if (tune) tune(sim->simTransport());
    auto* bob = new Node("bob", [&](Agent* a) {
        sc.bob = new Bob(a);
        a->addBehaviour(sc.bob);
        if (with_deliberation) a->addBehaviour(new Deliberate(a, sc.bob));
    });
    auto* alice = new Node("alice", [&](Agent* a) {
        sc.offer = new Offer(a, content, timeout_ms, cancel_at_ms);
        a->addBehaviour(sc.offer);
    });
    sim->add(*bob);
    sim->add(*alice);
    sim->runUntil(time::fromMicros(10'000'000));
    return sc;
}

int main()
{
    std::cout << "=== test_propose ===\n";
    LinkModel d10; d10.delay = laws::constant(10ms);

    std::cout << "\n--- 1-2. Acceptation, refus ---\n";
    {
        auto a = play("transfert ok", 1000, -1, d10);
        check(a.offer->outcome() == ProposeInitiator::Outcome::Accepted && a.offer->accept_at == 20,
              "offre acceptée, réponse reçue à 20 ms (10 ms par trajet)");
        auto r = play("transfert", 1000, -1, d10);
        check(r.offer->outcome() == ProposeInitiator::Outcome::Rejected && r.offer->reject_at == 20,
              "offre refusée, réponse reçue à 20 ms");
    }

    std::cout << "\n--- 3. Offre perdue ---\n";
    {
        LinkModel lossy = d10; lossy.loss = 1.0;
        auto s = play("transfert ok", 500, -1, lossy);
        check(s.offer->outcome() == ProposeInitiator::Outcome::TimedOut && s.offer->timeout_at == 500,
              "aucune réponse : échéance à exactement 500 ms (temps virtuel)");
        check(s.bob->proposals == 0, "le répondant n'a rien reçu");
    }

    std::cout << "\n--- 4. Décision différée (délibération de 300 ms) ---\n";
    {
        auto s = play("transfert later", 2000, -1, d10, true);
        check(s.offer->outcome() == ProposeInitiator::Outcome::Accepted,
              "offre acceptée après délibération");
        check(s.offer->accept_at == 10 + 300 + 10,
              "réponse à 320 ms = 10 (aller) + 300 (délibération) + 10 (retour) ; obtenu " +
              std::to_string(s.offer->accept_at));
    }

    std::cout << "\n--- 5. Annulation avant la réponse ---\n";
    {
        auto s = play("transfert later", 2000, 100, d10);   // bob diffère et ne répond jamais
        check(s.offer->outcome() == ProposeInitiator::Outcome::Cancelled && s.offer->cancel_done_at == 120,
              "CANCEL envoyé à 100 ms, confirmé (INFORM) à 120 ms");
        check(s.bob->pendingCount() == 0, "l'offre annulée ne reste pas en attente chez le répondant");
    }

    std::cout << "\n--- 6. Annulation qui croise une acceptation ---\n";
    {
        LinkModel d50; d50.delay = laws::constant(50ms);
        // PROPOSE à 0 → bob à 50, ACCEPT → alice à 100 ; CANCEL à 60 → bob à 110.
        auto s = play("transfert ok", 2000, 60, d50);
        check(s.offer->accepted_seen && s.offer->accept_at == 100,
              "l'acceptation, partie avant le CANCEL, est signalée à 100 ms");
        check(s.offer->outcome() == ProposeInitiator::Outcome::CancelRefused && s.offer->cancel_done_at == 160,
              "le CANCEL est refusé (offre déjà acceptée), réponse à 160 ms");
    }

    std::cout << "\n--- 7. 1 000 offres, 10 % de perte dans chaque sens ---\n";
    {
        SimExecutor::Options o; o.seed = 5;
        o.default_link.delay = laws::uniform(5ms, 15ms);
        o.default_link.loss  = 0.1;
        SimExecutor sim(o);
        std::vector<Offer*> offers;
        Bob* bob = nullptr;
        Node nb("bob",   [&](Agent* a) { bob = new Bob(a); a->addBehaviour(bob); });
        Node na("alice", [&](Agent* a) {
            for (int i = 0; i < 1000; ++i) { offers.push_back(new Offer(a, "ok-" + std::to_string(i), 200)); a->addBehaviour(offers.back()); }
        });
        sim.add(nb);
        sim.add(na);
        sim.runUntil(time::fromMicros(5'000'000));

        int accepted = 0, timed_out = 0, other = 0;
        for (auto* of : offers) {
            switch (of->outcome()) {
            case ProposeInitiator::Outcome::Accepted: ++accepted;  break;
            case ProposeInitiator::Outcome::TimedOut: ++timed_out; break;
            default: ++other;
            }
        }
        double rate  = accepted / 1000.0;
        double sigma = std::sqrt(0.81 * 0.19 / 1000.0);
        check(accepted + timed_out == 1000 && other == 0,
              "chaque offre se termine : " + std::to_string(accepted) + " acceptées, " +
              std::to_string(timed_out) + " échéances");
        check(std::fabs(rate - 0.81) < 4 * sigma,
              "taux d'acceptation " + std::to_string(rate) + " ≈ 0,81 (à moins de 4 σ)");
        check(bob->proposals + (int)sim.simTransport().stats().dropped >= 1000,
              "les offres non reçues par bob ont été perdues en route");
    }

    std::cout << "\n=== " << g_ok << " OK, " << g_fail << " FAIL ===\n";
    return g_fail == 0 ? 0 : 1;
}
