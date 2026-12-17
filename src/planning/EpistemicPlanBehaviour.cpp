/*
 * EpistemicPlanBehaviour.cpp - PlannerBehaviour sur E-Planner.
 * Voir include/gagent/planning/EpistemicPlanBehaviour.hpp.
 */

#include <gagent/planning/EpistemicPlanBehaviour.hpp>

#include <stdexcept>
#include <utility>

namespace gagent {
namespace planning {

EpistemicPlanBehaviour::EpistemicPlanBehaviour(Agent* agent, std::shared_ptr<const EpistemicPlanner> planner,
                                               std::string self, EpistemicQuery start,
                                               PlannerOptions options, EpistemicPlanner::SolveOptions solve)
    : PlannerBehaviour(agent, std::move(options)),
      planner_(planner ? std::move(planner)
                       : throw std::invalid_argument("EpistemicPlanBehaviour : planificateur absent")),
      solve_(std::move(solve)),
      self_(std::move(self)),
      goal_(std::move(start.goal)),
      belief_(start.state ? *start.state : planner_->initialState()),
      expected_(belief_)
{
    if (this->options().plan_time_limit_ms) solve_.time_limit_ms = this->options().plan_time_limit_ms;
}

EpistemicPlanBehaviour::~EpistemicPlanBehaviour() = default;

PlannerCapabilities EpistemicPlanBehaviour::capabilities() const
{
    PlannerCapabilities c;
    c.any_start          = true;
    c.stepwise           = true;
    c.observation_update = true;
    return c;
}

std::function<PlanAttempt()> EpistemicPlanBehaviour::makePlanJob(bool)
{
    EpistemicQuery q;
    q.state = belief_;
    q.goal  = goal_;
    EpistemicPlanner::SolveOptions so = solve_;
    {
        std::lock_guard<std::mutex> lk(cancel_mtx_);
        cancel_ = EpistemicCancel();
        so.cancel = *cancel_;
    }
    std::shared_ptr<const EpistemicPlanner> planner = planner_;
    return [planner, q, so]() {
        EpistemicPlanner::Result r = planner->solve(q, so);
        PlanAttempt a;
        if (r.solved()) {
            a.ok      = true;
            a.steps   = r.plan;
            a.payload = std::make_shared<const EpistemicState>(*q.state);
        } else {
            a.reason = r.status;
            if (!r.stop.empty() && r.stop != r.status) a.reason += " (" + r.stop + ")";
        }
        return a;
    };
}

void EpistemicPlanBehaviour::cancelPlanning()
{
    std::lock_guard<std::mutex> lk(cancel_mtx_);
    if (cancel_) cancel_->cancel();
}

void EpistemicPlanBehaviour::planAdopted(const PlanAttempt& a)
{
    expected_ = *std::static_pointer_cast<const EpistemicState>(a.payload);
    applied_  = 0;
}

void EpistemicPlanBehaviour::observeWorld(std::size_t executed)
{
    // Reporter sur la croyance les étapes réussies depuis la dernière fois.
    const auto& plan = currentPlan();
    while (applied_ < executed && applied_ < plan.size()) {
        const std::string& action = plan[applied_];
        const std::optional<std::string> seen = observed(action);
        if (observationIsPending()) return;   // repris ici à l'arrivée de la réponse
        expected_ = planner_->apply(expected_, action);
        belief_ = seen ? planner_->progress(belief_, action, *seen, self_)
                       : planner_->apply(belief_, action);
        ++applied_;
    }
}

bool EpistemicPlanBehaviour::deviates(std::size_t)
{
    return belief_ != expected_;
}

bool EpistemicPlanBehaviour::goalReached()
{
    return goal_ ? planner_->holds(belief_, *goal_) : planner_->satisfiesGoal(belief_);
}

StepStatus EpistemicPlanBehaviour::executeStep(const std::string& action)
{
    return execute(action);
}

} // namespace planning
} // namespace gagent
