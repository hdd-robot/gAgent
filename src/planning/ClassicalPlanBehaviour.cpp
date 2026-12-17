/*
 * ClassicalPlanBehaviour.cpp - PlannerBehaviour sur S-Planner.
 * Voir include/gagent/planning/ClassicalPlanBehaviour.hpp.
 */

#include <gagent/planning/ClassicalPlanBehaviour.hpp>

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace gagent {
namespace planning {

namespace {

/** Un plan calculé : son état de départ, et son ordre partiel s'il sert. */
struct Computed {
    std::vector<std::string>              start;
    std::vector<std::vector<std::size_t>> before;
};

std::vector<std::string> sorted(std::vector<std::string> v)
{
    std::sort(v.begin(), v.end());
    v.erase(std::unique(v.begin(), v.end()), v.end());
    return v;
}

} // namespace

ClassicalPlanBehaviour::ClassicalPlanBehaviour(Agent* agent, std::shared_ptr<const PddlPlanner> planner,
                                               std::vector<std::string> goal, PlannerOptions options,
                                               PddlPlanner::SolveOptions solve)
    : PlannerBehaviour(agent, std::move(options)),
      planner_(std::move(planner)),
      solve_(std::move(solve))
{
    if (!planner_) throw std::invalid_argument("ClassicalPlanBehaviour : planificateur absent");
    if (!goal.empty()) goal_ = std::move(goal);
    if (this->options().plan_time_limit_ms) solve_.time_limit_ms = this->options().plan_time_limit_ms;
}

ClassicalPlanBehaviour::~ClassicalPlanBehaviour() = default;

Query ClassicalPlanBehaviour::query(std::vector<std::string> state) const
{
    Query q;
    q.state = std::move(state);
    q.goal  = goal_;
    return q;
}

PlannerCapabilities ClassicalPlanBehaviour::capabilities() const
{
    PlannerCapabilities c;
    c.any_start        = true;
    c.concurrent_steps = true;
    return c;
}

std::function<PlanAttempt()> ClassicalPlanBehaviour::makePlanJob(bool)
{
    const Query q = query(observed_);
    const PddlPlanner::SolveOptions so = solve_;
    std::shared_ptr<const PddlPlanner> planner = planner_;
    const bool partial = options().max_concurrent > 1 && options().mode == PlanningMode::Offline;
    return [planner, q, so, partial]() {
        PddlPlanner::Plan p = planner->solve(q, so);
        PlanAttempt a;
        if (p.solved()) {
            a.ok      = true;
            a.steps   = p.steps;
            a.payload = std::make_shared<const Computed>(Computed{
                *q.state, partial ? deorder(*planner, q, p.steps) : std::vector<std::vector<std::size_t>>{}});
        } else {
            a.reason = p.status;
        }
        return a;
    };
}

void ClassicalPlanBehaviour::planAdopted(const PlanAttempt& a)
{
    const auto c = std::static_pointer_cast<const Computed>(a.payload);
    start_  = c->start;
    before_ = c->before;
}

std::vector<std::size_t> ClassicalPlanBehaviour::predecessors(std::size_t step) const
{
    return step < before_.size() ? before_[step] : PlannerBehaviour::predecessors(step);
}

void ClassicalPlanBehaviour::observeWorld(std::size_t)
{
    observed_ = observedFacts() ? *observedFacts() : observe();
}

bool ClassicalPlanBehaviour::sameState(const std::vector<std::string>& expected,
                                       const std::vector<std::string>& observed) const
{
    return sorted(expected) == sorted(observed);
}

bool ClassicalPlanBehaviour::deviates(std::size_t)
{
    // Les étapes faites, dans l'ordre du plan : toute suite permise par
    // l'ordre partiel mène au même état.
    std::vector<std::string> made;
    for (std::size_t i : executedSteps()) made.push_back(currentPlan()[i]);
    const PddlPlanner::Check c = planner_->validate(made, query(start_));
    if (c.error != "none" && c.error != "goal-not-reached")
        return true;   // le plan ne se rejoue pas : rien d'attendu de sûr
    return !sameState(c.state, observed_);
}

bool ClassicalPlanBehaviour::goalReached()
{
    return planner_->validate({}, query(observed_)).valid;
}

StepStatus ClassicalPlanBehaviour::executeStep(const std::string& action)
{
    return execute(action);
}

} // namespace planning
} // namespace gagent
