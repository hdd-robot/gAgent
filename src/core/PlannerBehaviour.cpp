/*
 * PlannerBehaviour.cpp - Behaviour générique : observer, planifier,
 * exécuter, replanifier. Voir include/gagent/core/PlannerBehaviour.hpp.
 */

#include <gagent/core/PlannerBehaviour.hpp>
#include <gagent/utils/Logger.hpp>

#include <chrono>
#include <exception>
#include <utility>

namespace gagent {

namespace {

const char* outcomeName(PlanOutcome o)
{
    switch (o) {
    case PlanOutcome::Running:   return "running";
    case PlanOutcome::Succeeded: return "succeeded";
    case PlanOutcome::Failed:    return "failed";
    case PlanOutcome::Cancelled: return "cancelled";
    }
    return "running";
}

const char* modeName(PlanningMode m)
{
    return m == PlanningMode::Online ? "online" : "offline";
}

} // namespace

struct PlannerBehaviour::Impl {
    enum class Phase { Start, Planning, Executing, WaitingStep, Done };

    PlannerOptions options;
    Phase          phase = Phase::Start;
    PlanOutcome    outcome = PlanOutcome::Running;
    std::string    reason;

    std::vector<std::string> plan;
    std::size_t    executed = 0;
    unsigned       replans = 0;
    unsigned       plans = 0;     // calculs lancés (traces)

    std::shared_ptr<AsyncResult<PlanAttempt>> job;
    time::TimePoint job_started{};

    std::atomic<bool> cancel_requested{false};
    std::atomic<int>  step_result{-1};    // -1 : rien ; 0 : échec ; 1 : fait
};

PlannerBehaviour::PlannerBehaviour(Agent* agent, PlannerOptions options)
    : Behaviour(agent), impl_(std::make_unique<Impl>())
{
    impl_->options = std::move(options);
}

PlannerBehaviour::~PlannerBehaviour() = default;

PlanOutcome PlannerBehaviour::outcome() const { return impl_->outcome; }
const std::string& PlannerBehaviour::failureReason() const { return impl_->reason; }
const std::vector<std::string>& PlannerBehaviour::currentPlan() const { return impl_->plan; }
std::size_t PlannerBehaviour::executed() const { return impl_->executed; }
unsigned PlannerBehaviour::replans() const { return impl_->replans; }
const PlannerOptions& PlannerBehaviour::options() const { return impl_->options; }

bool PlannerBehaviour::done() { return impl_->phase == Impl::Phase::Done; }

int PlannerBehaviour::exitValue()
{
    switch (impl_->outcome) {
    case PlanOutcome::Succeeded: return 0;
    case PlanOutcome::Failed:    return 1;
    case PlanOutcome::Cancelled: return 2;
    case PlanOutcome::Running:   return -1;
    }
    return -1;
}

void PlannerBehaviour::stepFinished(bool ok)
{
    impl_->step_result.store(ok ? 1 : 0);
    restart();
}

void PlannerBehaviour::cancel()
{
    impl_->cancel_requested.store(true);
    cancelPlanning();
    restart();
}

void PlannerBehaviour::onStart()
{
    LOG_JSON("plan_start",
             {"agent", this_agent ? this_agent->getAgentId().getAgentName() : ""},
             {"label", impl_->options.label},
             {"mode",  modeName(impl_->options.mode)});
}

void PlannerBehaviour::onEnd()
{
    // Retiré avant la fin (agent arrêté) : le calcul éventuel est abandonné.
    if (impl_->phase != Impl::Phase::Done) {
        impl_->cancel_requested.store(true);
        cancelPlanning();
    }
}

// -- Déroulé ---------------------------------------------------------------------

namespace {

/** Appelle f ; une exception de l'application devient la raison d'un échec. */
template <class F>
bool guarded(F f, std::string& error)
{
    try {
        f();
        return true;
    } catch (const std::exception& e) {
        error = e.what();
    } catch (...) {
        error = "exception inconnue";
    }
    return false;
}

} // namespace

void PlannerBehaviour::action()
{
    Impl& d = *impl_;
    if (d.phase == Impl::Phase::Done) return;

    if (d.cancel_requested.load() && d.phase != Impl::Phase::Done) {
        finishPlan(PlanOutcome::Cancelled, "cancel");
        return;
    }

    switch (d.phase) {
    case Impl::Phase::Start: {
        const PlannerCapabilities caps = capabilities();
        if (d.options.mode == PlanningMode::Online && !caps.any_start) {
            finishPlan(PlanOutcome::Failed, "mode Online non pris en charge par ce planificateur");
            return;
        }
        if (d.options.replan != ReplanPolicy::Never && !caps.any_start) {
            finishPlan(PlanOutcome::Failed, "replanification non prise en charge par ce planificateur");
            return;
        }
        std::string err;
        bool reached = false;
        if (!guarded([&] { observeWorld(0); reached = goalReached(); }, err)) {
            finishPlan(PlanOutcome::Failed, "observation : " + err);
            return;
        }
        if (reached) { finishPlan(PlanOutcome::Succeeded, "déjà atteint"); return; }
        startPlanning(false, false);
        return;
    }

    case Impl::Phase::Planning: {
        if (!d.job || !d.job->ready()) { block(); return; }
        PlanAttempt a;
        std::string err;
        if (!guarded([&] { a = d.job->get(); }, err)) {
            d.job.reset();
            finishPlan(PlanOutcome::Failed, "planification : " + err);
            return;
        }
        d.job.reset();
        if (!a.ok) {
            finishPlan(a.reason == "cancelled" ? PlanOutcome::Cancelled : PlanOutcome::Failed,
                       a.reason.empty() ? "pas de plan" : a.reason);
            return;
        }
        d.plan = a.steps;
        d.executed = 0;
        const double secs = std::chrono::duration<double>(now() - d.job_started).count();
        LOG_JSON("plan_ready",
                 {"agent", this_agent ? this_agent->getAgentId().getAgentName() : ""},
                 {"label", d.options.label},
                 {"steps", std::to_string(d.plan.size())},
                 {"seconds", std::to_string(secs)});
        if (!guarded([&] { planAdopted(a); }, err)) {
            finishPlan(PlanOutcome::Failed, "plan : " + err);
            return;
        }
        if (d.plan.empty()) { afterStep(); return; }
        d.phase = Impl::Phase::Executing;
        return;   // l'étape suivante au prochain tour
    }

    case Impl::Phase::Executing: {
        const std::string& step = d.plan[d.executed];
        LOG_JSON("step_start",
                 {"agent", this_agent ? this_agent->getAgentId().getAgentName() : ""},
                 {"label", d.options.label},
                 {"index", std::to_string(d.executed)},
                 {"action", step});
        d.step_result.store(-1);
        StepStatus st = StepStatus::Failed;
        std::string err;
        if (!guarded([&] { st = executeStep(step); }, err)) {
            finishPlan(PlanOutcome::Failed, "exécution de " + step + " : " + err);
            return;
        }
        if (st == StepStatus::Pending) {
            d.phase = Impl::Phase::WaitingStep;
            // stepFinished() a pu être appelé pendant executeStep().
            if (d.step_result.load() < 0) block();
            return;
        }
        stepEnded(st == StepStatus::Done);
        return;
    }

    case Impl::Phase::WaitingStep: {
        const int r = d.step_result.exchange(-1);
        if (r < 0) { block(); return; }
        stepEnded(r == 1);
        return;
    }

    case Impl::Phase::Done:
        return;
    }
}

void PlannerBehaviour::startPlanning(bool replanning, bool counted)
{
    Impl& d = *impl_;
    if (counted) {
        if (d.replans >= d.options.max_replans) {
            finishPlan(PlanOutcome::Failed, "trop de replanifications (" +
                                                std::to_string(d.options.max_replans) + ")");
            return;
        }
        ++d.replans;
        LOG_JSON("plan_replan",
                 {"agent", this_agent ? this_agent->getAgentId().getAgentName() : ""},
                 {"label", d.options.label},
                 {"replan", std::to_string(d.replans)},
                 {"executed", std::to_string(d.executed)});
    }
    std::function<PlanAttempt()> job;
    std::string err;
    if (!guarded([&] { job = makePlanJob(replanning); }, err)) {
        finishPlan(PlanOutcome::Failed, "planification : " + err);
        return;
    }
    AsyncOptions o;
    o.sim_duration = d.options.sim_plan_duration;
    o.label        = d.options.label;
    ++d.plans;
    d.job_started = now();
    d.job   = runAsync(std::move(job), o);
    d.phase = Impl::Phase::Planning;
    block();
}

void PlannerBehaviour::stepEnded(bool ok)
{
    Impl& d = *impl_;
    LOG_JSON("step_end",
             {"agent", this_agent ? this_agent->getAgentId().getAgentName() : ""},
             {"label", d.options.label},
             {"index", std::to_string(d.executed)},
             {"ok", ok ? "true" : "false"});
    std::string err;
    if (!ok) {
        if (d.options.replan == ReplanPolicy::Never) {
            finishPlan(PlanOutcome::Failed, "étape " + std::to_string(d.executed) + " (" +
                                                d.plan[d.executed] + ") échouée");
            return;
        }
        if (!guarded([&] { observeWorld(d.executed); }, err)) {
            finishPlan(PlanOutcome::Failed, "observation : " + err);
            return;
        }
        startPlanning(true, true);
        return;
    }
    ++d.executed;
    afterStep();
}

void PlannerBehaviour::afterStep()
{
    Impl& d = *impl_;
    std::string err;
    bool deviation = false;
    if (!guarded([&] { observeWorld(d.executed); deviation = deviates(d.executed); }, err)) {
        finishPlan(PlanOutcome::Failed, "observation : " + err);
        return;
    }
    if (deviation) {
        LOG_JSON("plan_deviation",
                 {"agent", this_agent ? this_agent->getAgentId().getAgentName() : ""},
                 {"label", d.options.label},
                 {"executed", std::to_string(d.executed)});
        if (d.options.replan == ReplanPolicy::OnDeviation) { startPlanning(true, true); return; }
        if (d.options.replan == ReplanPolicy::Never) {
            finishPlan(PlanOutcome::Failed, "le monde diffère de l'état attendu après l'étape " +
                                                std::to_string(d.executed));
            return;
        }
        // OnFailure : on continue ; une étape qui échoue fera replanifier.
    }
    if (d.executed >= d.plan.size()) {
        bool reached = false;
        if (!guarded([&] { reached = goalReached(); }, err)) {
            finishPlan(PlanOutcome::Failed, "but : " + err);
            return;
        }
        if (reached) { finishPlan(PlanOutcome::Succeeded, ""); return; }
        if (d.options.replan == ReplanPolicy::Never) {
            finishPlan(PlanOutcome::Failed, "plan exécuté, but non atteint");
            return;
        }
        startPlanning(true, true);
        return;
    }
    if (d.options.mode == PlanningMode::Online) { startPlanning(true, false); return; }
    d.phase = Impl::Phase::Executing;
}

void PlannerBehaviour::finishPlan(PlanOutcome outcome, const std::string& reason)
{
    Impl& d = *impl_;
    if (d.phase == Impl::Phase::Done) return;
    d.phase   = Impl::Phase::Done;
    d.outcome = outcome;
    d.reason  = reason;
    if (outcome == PlanOutcome::Cancelled) cancelPlanning();
    LOG_JSON("plan_end",
             {"agent", this_agent ? this_agent->getAgentId().getAgentName() : ""},
             {"label", d.options.label},
             {"outcome", outcomeName(outcome)},
             {"reason", reason},
             {"executed", std::to_string(d.executed)},
             {"replans", std::to_string(d.replans)});
    std::string err;
    guarded([&] { onPlanEnd(outcome, reason); }, err);
}

} // namespace gagent
