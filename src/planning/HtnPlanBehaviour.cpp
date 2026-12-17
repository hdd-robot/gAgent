/*
 * HtnPlanBehaviour.cpp - PlannerBehaviour sur H-Planner.
 * Voir include/gagent/planning/HtnPlanBehaviour.hpp.
 */

#include <gagent/planning/HtnPlanBehaviour.hpp>

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace gagent {
namespace planning {

namespace {

/** Ce que rend un calcul : le plan et la requête d'où il part. */
struct Computed {
    HtnPlan  plan;
    HtnQuery query;
};

std::vector<std::string> sorted(std::vector<std::string> v)
{
    std::sort(v.begin(), v.end());
    v.erase(std::unique(v.begin(), v.end()), v.end());
    return v;
}

} // namespace

HtnPlanBehaviour::HtnPlanBehaviour(Agent* agent, std::shared_ptr<const HtnPlanner> planner,
                                   HtnQuery start, PlannerOptions options,
                                   HtnPlanner::SolveOptions solve)
    : PlannerBehaviour(agent, std::move(options)),
      planner_(std::move(planner)),
      solve_(std::move(solve)),
      network_(std::move(start.network))
{
    if (!planner_) throw std::invalid_argument("HtnPlanBehaviour : planificateur absent");
    if (this->options().plan_time_limit_ms) solve_.time_limit_ms = this->options().plan_time_limit_ms;
}

HtnPlanBehaviour::~HtnPlanBehaviour() = default;

HtnQuery HtnPlanBehaviour::tasks(std::vector<std::string> tasks)
{
    HtnQuery q;
    q.network = HtnNetwork::sequence(std::move(tasks));
    return q;
}

HtnNetwork HtnPlanBehaviour::remainingTasks() const
{
    if (!has_plan_) return {};
    return planner_->remaining(plan_, std::min(executed(), plan_.actions.size()), query_);
}

PlannerCapabilities HtnPlanBehaviour::capabilities() const
{
    PlannerCapabilities c;
    c.any_start       = true;
    c.keeps_intention = true;
    c.stepwise        = true;
    return c;
}

std::function<PlanAttempt()> HtnPlanBehaviour::makePlanJob(bool replanning)
{
    // Départ : le monde observé, avec les tâches de départ...
    HtnQuery fresh;
    fresh.state = observed_;
    fresh.ignore_unknown_facts = true;
    fresh.network = network_ ? *network_ : planner_->initialNetwork();
    // ... ou ce qui reste du plan courant (réparation).
    const bool repair = replanning && has_plan_;
    HtnQuery q = fresh;
    if (repair)
        q.network = planner_->remaining(plan_, std::min(executed(), plan_.actions.size()), query_);
    const bool fallback = repair && restart_if_stuck_;

    HtnPlanner::SolveOptions so = solve_;
    {
        std::lock_guard<std::mutex> lk(cancel_mtx_);
        cancel_ = HtnCancel();
        so.cancel = *cancel_;
    }
    std::shared_ptr<const HtnPlanner> planner = planner_;
    return [planner, q, fresh, fallback, so]() {
        HtnQuery used = q;
        HtnPlanner::Result r = planner->solve(q, so);
        if (fallback && r.status == "unsolvable") {
            used = fresh;
            r = planner->solve(fresh, so);
        }
        PlanAttempt a;
        if (r.solved() && r.plan) {
            a.ok    = true;
            a.steps = r.plan->steps();
            a.payload = std::make_shared<const Computed>(Computed{std::move(*r.plan), std::move(used)});
        } else {
            a.reason = r.status;
            if (!r.stop.empty() && r.stop != r.status) a.reason += " (" + r.stop + ")";
        }
        return a;
    };
}

void HtnPlanBehaviour::cancelPlanning()
{
    std::lock_guard<std::mutex> lk(cancel_mtx_);
    if (cancel_) cancel_->cancel();
}

void HtnPlanBehaviour::planAdopted(const PlanAttempt& a)
{
    const auto c = std::static_pointer_cast<const Computed>(a.payload);
    plan_     = c->plan;
    query_    = c->query;
    has_plan_ = true;
}

void HtnPlanBehaviour::observeWorld(std::size_t)
{
    observed_ = observedFacts() ? *observedFacts() : observe();
}

bool HtnPlanBehaviour::sameState(const std::vector<std::string>& expected,
                                 const std::vector<std::string>& observed) const
{
    return sorted(expected) == sorted(observed);
}

bool HtnPlanBehaviour::deviates(std::size_t executed)
{
    if (!has_plan_) return false;
    const auto expected = planner_->stateAfter(plan_, std::min(executed, plan_.actions.size()), query_);
    return !sameState(expected, observed_);
}

bool HtnPlanBehaviour::goalReached()
{
    if (has_plan_)
        return executed() >= plan_.actions.size() && !deviates(executed());
    // Avant tout plan : rien à faire s'il n'y a aucune tâche et que le but
    // d'état (s'il y en a un) est déjà vrai.
    const HtnNetwork net = network_ ? *network_ : planner_->initialNetwork();
    if (!net.empty()) return false;
    HtnQuery q;
    q.state = observed_;
    q.ignore_unknown_facts = true;
    return planner_->verifyActions({}, q).valid;
}

StepStatus HtnPlanBehaviour::executeStep(const std::string& action)
{
    const std::size_t k = executed();
    if (k >= plan_.actions.size() || plan_.actions[k].text() != action)
        throw std::logic_error("HtnPlanBehaviour : étape hors du plan courant : " + action);
    return execute(plan_.actions[k]);
}

} // namespace planning
} // namespace gagent
