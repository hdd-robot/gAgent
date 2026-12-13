/*
 * test_epistemic_plan_behaviour.cpp - EpistemicPlanBehaviour (E-Planner)
 *
 * alice organise une réunion (tests/data/epddl/meeting-*) : bob et carol
 * doivent savoir qu'elle a lieu en salle A, dave ne doit pas savoir si c'est
 * en salle A. Temps virtuel : un calcul dure 100 ms.
 *    1. nominal : deux messages privés, croyance finale conforme au but
 *    2. observation explicite de l'événement (progress) : même issue
 *    3. message perdu (OnFailure) : replanification, succès
 *    4. information hors plan (believe) : bob prévient carol lui-même ;
 *       écart, replanification, plus rien à faire
 *    5. Online : un calcul avant chaque message
 *    6. but choisi ([bob] (room-a)) : un seul message
 *    7. but déjà atteint ((room-a)) : succès sans calcul
 *    8. observation qui contredit le modèle : échec expliqué
 *    9. annulation pendant le calcul : Cancelled
 */

#include <gagent/planning/EpistemicPlanBehaviour.hpp>

#include "plan_behaviour_harness.hpp"

#include <string>
#include <vector>

using namespace gagent;
using namespace gagent::planning;
using namespace harness;

static const std::string DIR = std::string(GAGENT_TEST_DATA) + "/epddl/";

class Organiser : public EpistemicPlanBehaviour {
public:
    using Exec = std::function<StepStatus(Organiser&, const std::string&)>;

    Organiser(Agent* a, std::shared_ptr<const EpistemicPlanner> ep, PlannerOptions o,
              EpistemicQuery start = {}, Exec exec = {})
        : EpistemicPlanBehaviour(a, std::move(ep), "alice", std::move(start), std::move(o)),
          exec_(std::move(exec)) {}

    std::vector<std::string> sent;
    int                      plans = 0;
    std::int64_t             ended_at = -1;
    PlanOutcome              end = PlanOutcome::Running;
    std::string              reason;
    /** Événement rapporté par observed() ; vide : aucun (apply). */
    std::string              seen;
    /** Action d'un autre agent à reporter sur la croyance après la première étape. */
    std::string              external;

    StepStatus perform(const std::string& action) { sent.push_back(action); return StepStatus::Done; }

protected:
    StepStatus execute(const std::string& action) override
    {
        return exec_ ? exec_(*this, action) : perform(action);
    }
    std::optional<std::string> observed(const std::string&) override
    {
        if (seen.empty()) return std::nullopt;
        return seen;
    }
    void observeWorld(std::size_t executed) override
    {
        EpistemicPlanBehaviour::observeWorld(executed);
        if (!external.empty() && executed == 1) {
            believe(planner().apply(belief(), external));
            external.clear();
        }
    }
    std::function<PlanAttempt()> makePlanJob(bool replanning) override
    {
        ++plans;
        return EpistemicPlanBehaviour::makePlanJob(replanning);
    }
    void onPlanEnd(PlanOutcome o, const std::string& r) override
    {
        end = o; reason = r; ended_at = ms(now());
    }

private:
    Exec exec_;
};

static bool twoPrivateMessages(const std::vector<std::string>& sent)
{
    return sent.size() == 2 && sent[0].rfind("tell_", 0) == 0 && sent[1].rfind("tell_", 0) == 0;
}

int main()
{
    EpistemicLoadOptions lo;
    lo.library_dirs = {DIR};
    std::shared_ptr<const EpistemicPlanner> ep =
        EpistemicPlanner::fromFiles({DIR + "meeting-domain.epddl", DIR + "meeting-problem.epddl"}, lo);
    using O = Organiser;

    std::cout << "\n--- 1. Nominal ---\n";
    {
        O* o = nullptr;
        simulate<O>(o, [&](Agent* a) { return new O(a, ep, opts()); });
        check(o->end == PlanOutcome::Succeeded && o->sent == std::vector<std::string>{"tell_alice_bob", "tell_alice_carol"},
              "succès : tell_alice_bob, tell_alice_carol");
        check(ep->satisfiesGoal(o->belief()) && ep->holds(o->belief(), "([bob] (room-a))") &&
                  !ep->holds(o->belief(), "([Kw. dave] (room-a))"),
              "croyance finale d'alice : bob sait, dave ne sait pas");
        check(o->plans == 1 && o->replans() == 0 && o->ended_at == 100, "un calcul, fin à 100 ms");
    }

    std::cout << "\n--- 2. Observation explicite (progress) ---\n";
    {
        O* o = nullptr;
        simulate<O>(o, [&](Agent* a) { auto* b = new O(a, ep, opts()); b->seen = "e-tell"; return b; });
        check(o->end == PlanOutcome::Succeeded && o->replans() == 0 && twoPrivateMessages(o->sent),
              "alice voit passer ses messages (e-tell) : croyance conforme, aucune replanification");
    }

    std::cout << "\n--- 3. Message perdu (OnFailure) ---\n";
    {
        O* o = nullptr;
        int lost = 0;
        auto exec = [&lost](O& self, const std::string& action) {
            if (lost++ == 0) return StepStatus::Failed;   // le premier message se perd
            return self.perform(action);
        };
        simulate<O>(o, [&](Agent* a) {
            return new O(a, ep, opts(PlanningMode::Offline, ReplanPolicy::OnFailure), {}, exec); });
        check(o->end == PlanOutcome::Succeeded && o->replans() == 1 && twoPrivateMessages(o->sent),
              "replanification, deux messages remis, succès");
    }

    std::cout << "\n--- 4. Information hors plan (believe) ---\n";
    {
        O* o = nullptr;
        simulate<O>(o, [&](Agent* a) {
            auto* b = new O(a, ep, opts());
            b->external = "tell_bob_carol";      // bob prévient carol
            return b;
        });
        check(o->end == PlanOutcome::Succeeded && o->replans() == 1 &&
                  o->sent == std::vector<std::string>{"tell_alice_bob"} && o->currentPlan().empty(),
              "écart, replanification : plan vide, un seul message envoyé par alice");
    }

    std::cout << "\n--- 5. Online ---\n";
    {
        O* o = nullptr;
        simulate<O>(o, [&](Agent* a) { return new O(a, ep, opts(PlanningMode::Online)); });
        check(o->end == PlanOutcome::Succeeded && o->plans == 2 && o->replans() == 0 &&
                  twoPrivateMessages(o->sent) && o->ended_at == 200,
              "deux calculs pour deux messages, fin à 200 ms");
    }

    std::cout << "\n--- 6. But choisi ---\n";
    {
        O* o = nullptr;
        EpistemicQuery q;
        q.goal = "([bob] (room-a))";
        simulate<O>(o, [&](Agent* a) { return new O(a, ep, opts(), q); });
        check(o->end == PlanOutcome::Succeeded && o->sent == std::vector<std::string>{"tell_alice_bob"},
              "([bob] (room-a)) : un seul message");
    }

    std::cout << "\n--- 7. But déjà atteint ---\n";
    {
        O* o = nullptr;
        EpistemicQuery q;
        q.goal = "(room-a)";
        simulate<O>(o, [&](Agent* a) { return new O(a, ep, opts(), q); });
        check(o->end == PlanOutcome::Succeeded && o->plans == 0 && o->sent.empty(), "succès sans calcul");
    }

    std::cout << "\n--- 8. Observation contradictoire ---\n";
    {
        O* o = nullptr;
        simulate<O>(o, [&](Agent* a) { auto* b = new O(a, ep, opts()); b->seen = "nil"; return b; });
        check(o->end == PlanOutcome::Failed && contains(o->reason, "observation"),
              "alice, qui envoie le message, prétend n'avoir rien vu : échec (" + o->reason + ")");
    }

    std::cout << "\n--- 9. Annulation pendant le calcul ---\n";
    {
        O* o = nullptr;
        PlannerOptions po = opts();
        po.sim_plan_duration = laws::constant(500ms);
        simulate<O>(o, [&](Agent* a) { return new O(a, ep, po); }, {cancelAt100ms(o)});
        check(o->end == PlanOutcome::Cancelled && o->ended_at == 100 && o->sent.empty(),
              "Cancelled à 100 ms, aucun message");
    }

    return summary();
}
