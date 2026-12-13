/*
 * HtnPlanBehaviour.hpp - PlannerBehaviour sur H-Planner (gagent_hplanner)
 *
 * Réalise des tâches abstraites ('(deliver box1 office)') : calcule le plan
 * et sa hiérarchie, exécute les actions une à une, compare le monde observé
 * à l'état attendu (stateAfter) et, en cas d'écart, replanifie ce qui reste
 * (remaining) en gardant la hiérarchie : une tâche non commencée garde
 * toutes ses méthodes.
 *
 * L'application dérive de cette classe et écrit observe() et execute() :
 *
 *   class Livreur : public planning::HtnPlanBehaviour {
 *   public:
 *       Livreur(Agent* a, std::shared_ptr<const planning::HtnPlanner> htn)
 *           : HtnPlanBehaviour(a, htn, tasks({"(deliver box1 office)"})) {}
 *   protected:
 *       std::vector<std::string> observe() override { return lireCapteurs(); }
 *       StepStatus execute(const planning::HtnPlan::Action& a) override {
 *           commanderMoteurs(a);              // stepFinished(ok) à la fin
 *           return StepStatus::Pending;
 *       }
 *   };
 *
 * observe() rend les faits vrais du monde, dans le vocabulaire du problème
 * instancié : ceux que rendent initialState() et stateAfter(). Un fait
 * inconnu du problème instancié (fait statique, fait inatteignable) est
 * ignoré par le calcul (ignore_unknown_facts) mais compterait comme un
 * écart : redéfinir sameState() pour comparer autrement.
 *
 * Capacités : any_start, keeps_intention, stepwise. Offline et Online.
 * En Online, avant chaque action : solve(état observé, remaining(plan, k)),
 * la hiérarchie est gardée à chaque pas.
 *
 * Réparation : après une surprise, le reste de la hiérarchie (remaining)
 * garde les méthodes déjà commencées et leurs actions restantes ; si le monde
 * les a rendues impossibles, le reste n'a pas de plan ("unsolvable"). Avec
 * restartIfStuck(true), le behaviour replanifie alors les tâches de départ
 * depuis l'état observé : correct seulement pour des tâches que l'on peut
 * reprendre sans dommage (livrer, aller quelque part), d'où le défaut false.
 *
 * Succès : toutes les actions du plan courant faites et le monde conforme à
 * l'état attendu (le but d'état du problème, s'il en a un, est atteint par
 * construction du plan).
 */

#ifndef GAGENT_PLANNING_HTNPLANBEHAVIOUR_HPP_
#define GAGENT_PLANNING_HTNPLANBEHAVIOUR_HPP_

#include <gagent/core/PlannerBehaviour.hpp>
#include <gagent/planning/HtnPlanner.hpp>

#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace gagent {
namespace planning {

class HtnPlanBehaviour : public PlannerBehaviour {
public:
    /**
     * 'start' : les tâches à réaliser (network ; absent : celles du
     * problème). Son état est ignoré : le départ est le monde observé.
     * 'solve' : algorithme, heuristique, limites (son champ cancel est
     * remplacé par celui du behaviour).
     */
    HtnPlanBehaviour(Agent* agent, std::shared_ptr<const HtnPlanner> planner,
                     HtnQuery start = {}, PlannerOptions options = {},
                     HtnPlanner::SolveOptions solve = {});
    ~HtnPlanBehaviour() override;

    /** Requête dont le réseau est la suite de ces tâches (ordre total). */
    static HtnQuery tasks(std::vector<std::string> tasks);

    const HtnPlanner& planner() const { return *planner_; }
    /** Le plan courant et sa hiérarchie (vide avant le premier calcul). */
    const HtnPlan& plan() const { return plan_; }
    /** Ce qui reste à faire du plan courant (vide avant le premier calcul). */
    HtnNetwork remainingTasks() const;
    /**
     * Si la réparation hiérarchique n'a pas de plan, replanifier les tâches
     * de départ depuis l'état observé. À fixer avant le démarrage.
     */
    void restartIfStuck(bool on) { restart_if_stuck_ = on; }
    /** Le dernier état observé. */
    const std::vector<std::string>& observedState() const { return observed_; }

protected:
    /** Les faits vrais du monde, '(robot-at hall)'. */
    virtual std::vector<std::string> observe() = 0;
    /** Exécute une action du plan. */
    virtual StepStatus execute(const HtnPlan::Action& action) = 0;
    /** Vrai si le monde observé est conforme à l'état attendu ; par défaut, mêmes faits. */
    virtual bool sameState(const std::vector<std::string>& expected,
                           const std::vector<std::string>& observed) const;

    // PlannerBehaviour
    PlannerCapabilities capabilities() const override;
    std::function<PlanAttempt()> makePlanJob(bool replanning) override;
    void cancelPlanning() override;
    void planAdopted(const PlanAttempt& plan) override;
    void observeWorld(std::size_t executed) override;
    bool deviates(std::size_t executed) override;
    bool goalReached() override;
    StepStatus executeStep(const std::string& action) override;

private:
    std::shared_ptr<const HtnPlanner> planner_;
    HtnPlanner::SolveOptions          solve_;
    std::optional<HtnNetwork>         network_;    // tâches demandées
    bool                              has_plan_ = false;
    bool                              restart_if_stuck_ = false;
    HtnQuery                          query_;      // départ du plan courant
    HtnPlan                           plan_;
    std::vector<std::string>          observed_;
    std::mutex                        cancel_mtx_;
    std::optional<HtnCancel>          cancel_;
};

} // namespace planning
} // namespace gagent

#endif /* GAGENT_PLANNING_HTNPLANBEHAVIOUR_HPP_ */
