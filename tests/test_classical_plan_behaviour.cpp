/*
 * test_classical_plan_behaviour.cpp - ClassicalPlanBehaviour (S-Planner)
 *
 * Un voyageur sur une ligne a - b - c - d (routes dans les deux sens), but
 * (at d), dans un monde simulé, en temps virtuel : un calcul dure 100 ms.
 *    1. nominal (Offline) : 3 déplacements, fin à 100 ms
 *    2. surprise : ramené en a après le premier pas ; replanification, succès
 *    3. surprise avec ReplanPolicy::Never : échec
 *    4. Online : un calcul avant chaque action
 *    5. but choisi ((at b)) : une seule action
 *    6. but déjà atteint : succès sans calcul
 *    7. but impossible (pas de route) : échec "unsolvable"
 *    8. annulation pendant le calcul : Cancelled
 *    9. action ratée (OnFailure) : replanification, succès
 */

#include <gagent/planning/ClassicalPlanBehaviour.hpp>

#include "plan_behaviour_harness.hpp"

#include <set>
#include <string>
#include <vector>

using namespace gagent;
using namespace gagent::planning;
using namespace harness;

static const char* kDomain = R"(
(define (domain line)
  (:requirements :strips)
  (:predicates (at ?x) (road ?x ?y))
  (:action move
    :parameters (?x ?y)
    :precondition (and (at ?x) (road ?x ?y))
    :effect (and (not (at ?x)) (at ?y))))
)";

static const char* kProblem = R"(
(define (problem trip) (:domain line)
  (:objects a b c d)
  (:init (at a) (road a b) (road b a) (road b c) (road c b) (road c d) (road d c))
  (:goal (at d)))
)";

static std::set<std::string> roads()
{
    return {"(road a b)", "(road b a)", "(road b c)", "(road c b)", "(road c d)", "(road d c)"};
}

/** Le voyageur : le monde est un ensemble d'atomes ; move x y le déplace. */
class Traveller : public ClassicalPlanBehaviour {
public:
    using Exec = std::function<StepStatus(Traveller&, const std::string&)>;

    Traveller(Agent* a, std::shared_ptr<const PddlPlanner> p, std::set<std::string>& w,
              PlannerOptions o, std::vector<std::string> goal = {}, Exec exec = {})
        : ClassicalPlanBehaviour(a, std::move(p), std::move(goal), std::move(o)),
          world(w), exec_(std::move(exec)) {}

    std::set<std::string>&   world;
    std::vector<std::string> done_actions;
    int                      plans = 0;
    std::int64_t             ended_at = -1;
    PlanOutcome              end = PlanOutcome::Running;
    std::string              reason;

    StepStatus perform(const std::string& action)
    {
        // '(move x y)'
        const std::string x = action.substr(6, 1), y = action.substr(8, 1);
        world.erase("(at " + x + ")");
        world.insert("(at " + y + ")");
        done_actions.push_back(action);
        return StepStatus::Done;
    }
    void teleport(const std::string& from, const std::string& to)
    {
        world.erase("(at " + from + ")");
        world.insert("(at " + to + ")");
    }

protected:
    std::vector<std::string> observe() override { return {world.begin(), world.end()}; }
    StepStatus execute(const std::string& action) override
    {
        return exec_ ? exec_(*this, action) : perform(action);
    }
    std::function<PlanAttempt()> makePlanJob(bool replanning) override
    {
        ++plans;
        return ClassicalPlanBehaviour::makePlanJob(replanning);
    }
    void onPlanEnd(PlanOutcome o, const std::string& r) override
    {
        end = o; reason = r; ended_at = ms(now());
    }

private:
    Exec exec_;
};

static std::set<std::string> start()
{
    auto w = roads();
    w.insert("(at a)");
    return w;
}

int main()
{
    std::shared_ptr<const PddlPlanner> pddl = PddlPlanner::fromStrings(kDomain, kProblem);
    using T = Traveller;

    std::cout << "\n--- 1. Nominal (Offline) ---\n";
    {
        auto w = start();
        T* t = nullptr;
        simulate<T>(t, [&](Agent* a) { return new T(a, pddl, w, opts()); });
        check(t->end == PlanOutcome::Succeeded && w.count("(at d)"), "but (at d) atteint");
        check(t->done_actions == std::vector<std::string>{"(move a b)", "(move b c)", "(move c d)"},
              "plan exécuté : (move a b) (move b c) (move c d)");
        check(t->plans == 1 && t->replans() == 0 && t->ended_at == 100, "un calcul, fin à 100 ms");
    }

    std::cout << "\n--- 2. Surprise : ramené en a ---\n";
    {
        auto w = start();
        T* t = nullptr;
        bool pushed = false;
        auto exec = [&pushed](T& self, const std::string& action) {
            StepStatus s = self.perform(action);
            if (!pushed) { pushed = true; self.teleport("b", "a"); }
            return s;
        };
        simulate<T>(t, [&](Agent* a) { return new T(a, pddl, w, opts(), {}, exec); });
        check(t->end == PlanOutcome::Succeeded && w.count("(at d)") && t->replans() == 1,
              "écart constaté, une replanification depuis a, succès");
        check(t->done_actions.size() == 4, "4 déplacements (1 perdu + 3)");
        check(t->ended_at == 200, "fin à 200 ms (deux calculs)");
    }

    std::cout << "\n--- 3. Surprise avec ReplanPolicy::Never ---\n";
    {
        auto w = start();
        T* t = nullptr;
        auto exec = [](T& self, const std::string& action) {
            StepStatus s = self.perform(action);
            if (action == "(move a b)") self.teleport("b", "a");
            return s;
        };
        simulate<T>(t, [&](Agent* a) {
            return new T(a, pddl, w, opts(PlanningMode::Offline, ReplanPolicy::Never), {}, exec); });
        check(t->end == PlanOutcome::Failed && contains(t->reason, "diffère"), "échec : " + t->reason);
    }

    std::cout << "\n--- 4. Online ---\n";
    {
        auto w = start();
        T* t = nullptr;
        simulate<T>(t, [&](Agent* a) { return new T(a, pddl, w, opts(PlanningMode::Online)); });
        check(t->end == PlanOutcome::Succeeded && t->plans == 3 && t->replans() == 0 && t->ended_at == 300,
              "3 calculs pour 3 actions, fin à 300 ms");
    }

    std::cout << "\n--- 5. But choisi ---\n";
    {
        auto w = start();
        T* t = nullptr;
        simulate<T>(t, [&](Agent* a) { return new T(a, pddl, w, opts(), {"(at b)"}); });
        check(t->end == PlanOutcome::Succeeded && t->done_actions == std::vector<std::string>{"(move a b)"},
              "but (at b) : une seule action");
    }

    std::cout << "\n--- 6. But déjà atteint ---\n";
    {
        auto w = roads();
        w.insert("(at d)");
        T* t = nullptr;
        simulate<T>(t, [&](Agent* a) { return new T(a, pddl, w, opts()); });
        check(t->end == PlanOutcome::Succeeded && t->plans == 0 && t->ended_at == 0,
              "succès immédiat, sans calcul");
    }

    std::cout << "\n--- 7. But impossible ---\n";
    {
        std::set<std::string> w{"(at a)", "(road a b)", "(road b a)"};   // c et d coupés
        T* t = nullptr;
        simulate<T>(t, [&](Agent* a) { return new T(a, pddl, w, opts()); });
        check(t->end == PlanOutcome::Failed && contains(t->reason, "unsolvable"), "échec : " + t->reason);
    }

    std::cout << "\n--- 8. Annulation pendant le calcul ---\n";
    {
        auto w = start();
        T* t = nullptr;
        PlannerOptions o = opts();
        o.sim_plan_duration = laws::constant(500ms);
        simulate<T>(t, [&](Agent* a) { return new T(a, pddl, w, o); }, {cancelAt100ms(t)});
        check(t->end == PlanOutcome::Cancelled && t->ended_at == 100 && t->done_actions.empty(),
              "Cancelled à 100 ms, aucune action");
    }

    std::cout << "\n--- 9. Action ratée (OnFailure) ---\n";
    {
        auto w = start();
        T* t = nullptr;
        int fails = 0;
        auto exec = [&fails](T& self, const std::string& action) {
            if (action == "(move b c)" && fails++ == 0) return StepStatus::Failed;
            return self.perform(action);
        };
        simulate<T>(t, [&](Agent* a) {
            return new T(a, pddl, w, opts(PlanningMode::Offline, ReplanPolicy::OnFailure), {}, exec); });
        check(t->end == PlanOutcome::Succeeded && t->replans() == 1 && w.count("(at d)"),
              "replanification depuis b, succès");
    }

    return summary();
}
