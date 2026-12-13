/*
 * EpistemicPlanBehaviour.hpp - PlannerBehaviour sur E-Planner (gagent_eplanner)
 *
 * Atteint un but sur la connaissance des agents ('([bob] (room-a))') : calcule
 * qui informer, de quoi et dans quel ordre, puis exécute les actions, en
 * général des messages ACL (inform) envoyés à d'autres agents gAgent.
 *
 * L'état est la croyance de cet agent ('self') sur le monde et sur les
 * autres : un EpistemicState. Après chaque action réussie, il est mis à jour
 * d'après ce que l'agent a observé (observed() : l'événement vu se produire,
 * progress()) ou, à défaut, comme le modèle le prévoit (apply()). Si la
 * croyance obtenue diffère de celle que le plan attendait (bisimulation),
 * l'agent replanifie depuis sa nouvelle croyance. Une action ratée ne
 * change pas la croyance.
 *
 *   class Organisatrice : public planning::EpistemicPlanBehaviour {
 *   public:
 *       Organisatrice(Agent* a, std::shared_ptr<const planning::EpistemicPlanner> ep)
 *           : EpistemicPlanBehaviour(a, ep, "alice") {}
 *   protected:
 *       StepStatus execute(const std::string& action) override {
 *           send(informPour(action));          // 'tell_alice_bob' -> inform à bob
 *           return StepStatus::Done;
 *       }
 *   };
 *
 * Une information reçue hors du plan (un message, une observation) se
 * reporte avec believe(), sur le thread de l'agent : la prochaine
 * comparaison verra l'écart.
 *
 * Capacités : any_start, stepwise, observation_update. Offline et Online.
 */

#ifndef GAGENT_PLANNING_EPISTEMICPLANBEHAVIOUR_HPP_
#define GAGENT_PLANNING_EPISTEMICPLANBEHAVIOUR_HPP_

#include <gagent/core/PlannerBehaviour.hpp>
#include <gagent/planning/EpistemicPlanner.hpp>

#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace gagent {
namespace planning {

class EpistemicPlanBehaviour : public PlannerBehaviour {
public:
    /**
     * 'self' : le nom EPDDL de cet agent (celui qui observe) ; 'start' : état
     * de départ et but ; absents : ceux du problème.
     */
    EpistemicPlanBehaviour(Agent* agent, std::shared_ptr<const EpistemicPlanner> planner,
                           std::string self, EpistemicQuery start = {},
                           PlannerOptions options = {}, EpistemicPlanner::SolveOptions solve = {});
    ~EpistemicPlanBehaviour() override;

    const EpistemicPlanner& planner() const { return *planner_; }
    const std::string& self() const { return self_; }
    /** La croyance courante de l'agent. */
    const EpistemicState& belief() const { return belief_; }

protected:
    /** Exécute une action du plan ('tell_alice_bob'), en général un message ACL. */
    virtual StepStatus execute(const std::string& action) = 0;
    /**
     * L'événement que l'agent a observé pendant l'action réussie : nom
     * instancié ('e-tell_alice') ou du domaine ('e-tell'). Absent (défaut) :
     * la croyance suit le modèle (apply).
     */
    virtual std::optional<std::string> observed(const std::string& action)
    {
        (void)action;
        return std::nullopt;
    }
    /** Remplace la croyance (information reçue hors du plan). */
    void believe(EpistemicState s) { belief_ = std::move(s); }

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
    std::shared_ptr<const EpistemicPlanner> planner_;
    EpistemicPlanner::SolveOptions          solve_;
    std::string                             self_;
    std::optional<std::string>              goal_;
    EpistemicState                          belief_;
    EpistemicState                          expected_;   // croyance prévue par le plan
    std::size_t                             applied_ = 0; // étapes du plan reportées sur la croyance
    std::mutex                              cancel_mtx_;
    std::optional<EpistemicCancel>          cancel_;
};

} // namespace planning
} // namespace gagent

#endif /* GAGENT_PLANNING_EPISTEMICPLANBEHAVIOUR_HPP_ */
