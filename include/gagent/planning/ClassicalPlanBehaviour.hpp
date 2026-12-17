/*
 * ClassicalPlanBehaviour.hpp - PlannerBehaviour sur S-Planner (gagent_splanner)
 *
 * Atteint un but PDDL ('(on a b)') : calcule un plan, exécute les actions
 * une à une, compare le monde observé à l'état attendu (le plan rejoué
 * jusqu'à l'étape courante) et, en cas d'écart, replanifie depuis l'état
 * observé vers le même but.
 *
 * L'application dérive de cette classe et écrit observe() et execute() :
 *
 *   class Bras : public planning::ClassicalPlanBehaviour {
 *   public:
 *       Bras(Agent* a, std::shared_ptr<const planning::PddlPlanner> p)
 *           : ClassicalPlanBehaviour(a, p, {"(on a b)"}) {}
 *   protected:
 *       std::vector<std::string> observe() override { return camera(); }
 *       StepStatus execute(const std::string& action) override {
 *           commander(action);                // '(pickup b)' ; stepFinished(ok) à la fin
 *           return StepStatus::Pending;
 *       }
 *   };
 *
 * observe() rend TOUS les atomes vrais du monde, faits statiques compris
 * ('(road a b)') : en PDDL, un atome absent est faux. Redéfinir sameState()
 * pour comparer autrement (par exemple en ignorant des atomes non observables).
 *
 * Capacités : any_start. Offline et Online ; en Online, le plan est
 * recalculé en entier avant chaque action (S-Planner n'a pas d'API pas à
 * pas ici) : plus coûteux, mais robuste. S-Planner n'a pas d'annulation : un
 * calcul en cours au moment de cancel() va à son terme, son résultat est
 * ignoré (borner avec PlannerOptions::plan_time_limit_ms).
 */

#ifndef GAGENT_PLANNING_CLASSICALPLANBEHAVIOUR_HPP_
#define GAGENT_PLANNING_CLASSICALPLANBEHAVIOUR_HPP_

#include <gagent/core/PlannerBehaviour.hpp>
#include <gagent/planning/PddlPlanner.hpp>

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace gagent {
namespace planning {

class ClassicalPlanBehaviour : public PlannerBehaviour {
public:
    /** 'goal' : le but (littéraux PDDL, tous à satisfaire) ; vide : celui du problème. */
    ClassicalPlanBehaviour(Agent* agent, std::shared_ptr<const PddlPlanner> planner,
                           std::vector<std::string> goal = {}, PlannerOptions options = {},
                           PddlPlanner::SolveOptions solve = {});
    ~ClassicalPlanBehaviour() override;

    const PddlPlanner& planner() const { return *planner_; }
    /** Le dernier état observé. */
    const std::vector<std::string>& observedState() const { return observed_; }

protected:
    /** Les atomes vrais du monde, '(on a b)' ; les autres sont faux. */
    virtual std::vector<std::string> observe() = 0;
    /** Exécute une action du plan, '(pickup b)'. */
    virtual StepStatus execute(const std::string& action) = 0;
    /** Vrai si le monde observé est conforme à l'état attendu ; par défaut, mêmes atomes. */
    virtual bool sameState(const std::vector<std::string>& expected,
                           const std::vector<std::string>& observed) const;

    // PlannerBehaviour
    PlannerCapabilities capabilities() const override;
    std::function<PlanAttempt()> makePlanJob(bool replanning) override;
    void planAdopted(const PlanAttempt& plan) override;
    void observeWorld(std::size_t executed) override;
    bool deviates(std::size_t executed) override;
    bool goalReached() override;
    /** Ordre partiel du plan (deorder()) ; calculé si max_concurrent > 1. */
    std::vector<std::size_t> predecessors(std::size_t step) const override;
    StepStatus executeStep(const std::string& action) override;

private:
    Query query(std::vector<std::string> state) const;

    std::shared_ptr<const PddlPlanner>      planner_;
    PddlPlanner::SolveOptions               solve_;
    std::optional<std::vector<std::string>> goal_;
    std::vector<std::string>                start_;      // état de départ du plan courant
    std::vector<std::string>                observed_;
    std::vector<std::vector<std::size_t>>   before_;     // ordre partiel du plan courant
};

} // namespace planning
} // namespace gagent

#endif /* GAGENT_PLANNING_CLASSICALPLANBEHAVIOUR_HPP_ */
