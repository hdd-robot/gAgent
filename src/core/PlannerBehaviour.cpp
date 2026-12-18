/*
 * PlannerBehaviour.cpp - Behaviour générique : observer, planifier,
 * exécuter, replanifier. Voir include/gagent/core/PlannerBehaviour.hpp.
 */

#include <gagent/core/PlannerBehaviour.hpp>
#include <gagent/utils/Logger.hpp>

#include <algorithm>
#include <chrono>
#include <exception>
#include <mutex>
#include <set>
#include <stdexcept>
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
    enum class Phase { Start, Observing, Planning, Executing, Done };
    enum class Step  { Todo, Running, Finished };
    enum class After { Start, StepDone, StepFailed };   // suite d'une observation

    PlannerOptions options;
    Phase          phase = Phase::Start;
    PlanOutcome    outcome = PlanOutcome::Running;
    std::string    reason;

    std::vector<std::string> plan;
    std::vector<Step>                     steps;     // une par action du plan
    std::vector<std::vector<std::size_t>> before;    // prédécesseurs
    std::vector<std::vector<std::string>> needs;     // ressources
    std::size_t    executed = 0;
    std::size_t    running = 0;
    std::size_t    current = 0;                      // étape lancée (currentStep)
    std::optional<std::size_t> failed;               // première étape ratée
    unsigned       replans = 0;
    unsigned       plans = 0;     // calculs lancés (traces)

    std::shared_ptr<AsyncResult<PlanAttempt>> job;
    time::TimePoint job_started{};

    std::atomic<bool> cancel_requested{false};

    // Écrits depuis n'importe quel thread
    std::mutex mtx;
    struct Result { std::optional<std::size_t> step; bool ok; };   // sans indice : la seule en cours
    std::vector<Result>                     results;
    bool                                    awaiting = false;      // une observation est demandée
    std::optional<std::vector<std::string>> delivered;

    // Observation en cours ; thread de l'agent
    After                                   after = After::Start;
    bool                                    obs_pending = false;
    std::optional<std::vector<std::string>> facts;

    bool concurrent() const
    {
        return options.max_concurrent > 1 && options.mode == PlanningMode::Offline;
    }

    /** Prochaine étape à lancer : la première du plan qui soit prête. */
    std::optional<std::size_t> nextStep() const
    {
        if (failed || running >= (concurrent() ? options.max_concurrent : 1)) return std::nullopt;
        std::set<std::string> held;
        for (std::size_t i = 0; running > 0 && i < steps.size(); ++i)
            if (steps[i] == Step::Running) held.insert(needs[i].begin(), needs[i].end());
        for (std::size_t i = 0; i < steps.size(); ++i) {
            if (steps[i] != Step::Todo) continue;
            if (std::all_of(before[i].begin(), before[i].end(),
                            [&](std::size_t p) { return steps[p] == Step::Finished; }) &&
                std::none_of(needs[i].begin(), needs[i].end(),
                             [&](const std::string& n) { return held.count(n) > 0; }))
                return i;
        }
        return std::nullopt;
    }

    std::vector<std::size_t> indices(Step state) const
    {
        std::vector<std::size_t> v;
        for (std::size_t i = 0; i < steps.size(); ++i)
            if (steps[i] == state) v.push_back(i);
        return v;
    }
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
    {
        std::lock_guard<std::mutex> lk(impl_->mtx);
        impl_->results.push_back({std::nullopt, ok});
    }
    restart();
}

void PlannerBehaviour::stepFinished(std::size_t step, bool ok)
{
    {
        std::lock_guard<std::mutex> lk(impl_->mtx);
        impl_->results.push_back({step, ok});
    }
    restart();
}

void PlannerBehaviour::worldObserved(std::vector<std::string> facts)
{
    {
        std::lock_guard<std::mutex> lk(impl_->mtx);
        if (!impl_->awaiting) return;
        impl_->delivered = std::move(facts);
    }
    restart();
}

void PlannerBehaviour::observationPending() { impl_->obs_pending = true; }
bool PlannerBehaviour::observationIsPending() const { return impl_->obs_pending; }
const std::vector<std::string>* PlannerBehaviour::observedFacts() const
{
    return impl_->facts ? &*impl_->facts : nullptr;
}
std::size_t PlannerBehaviour::currentStep() const { return impl_->current; }
std::vector<std::size_t> PlannerBehaviour::executedSteps() const { return impl_->indices(Impl::Step::Finished); }
std::vector<std::size_t> PlannerBehaviour::runningSteps() const { return impl_->indices(Impl::Step::Running); }

std::vector<std::size_t> PlannerBehaviour::predecessors(std::size_t step) const
{
    if (step == 0) return {};
    return {step - 1};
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
    // Arrêté avant la fin (par un composite) : le plan finit annulé, le calcul
    // éventuel est abandonné et les étapes en cours reçoivent cancelStep().
    if (impl_->phase != Impl::Phase::Done) {
        impl_->cancel_requested.store(true);
        finishPlan(PlanOutcome::Cancelled, "arrêté avant la fin");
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
        if (d.options.max_concurrent > 1 && !caps.concurrent_steps) {
            finishPlan(PlanOutcome::Failed, "étapes simultanées non prises en charge par ce planificateur");
            return;
        }
        d.after = Impl::After::Start;
        observe();
        return;
    }

    case Impl::Phase::Observing: {
        {
            std::lock_guard<std::mutex> lk(d.mtx);
            if (d.delivered) {
                d.facts = std::move(d.delivered);
                d.delivered.reset();
            }
        }
        if (!d.facts) { block(); return; }
        observe();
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
        d.steps.assign(d.plan.size(), Impl::Step::Todo);
        d.executed = 0;
        d.failed.reset();
        const double secs = std::chrono::duration<double>(now() - d.job_started).count();
        LOG_JSON("plan_ready",
                 {"agent", this_agent ? this_agent->getAgentId().getAgentName() : ""},
                 {"label", d.options.label},
                 {"steps", std::to_string(d.plan.size())},
                 {"seconds", std::to_string(secs)});
        if (!guarded([&] { planAdopted(a); orderSteps(); }, err)) {
            finishPlan(PlanOutcome::Failed, "plan : " + err);
            return;
        }
        if (d.plan.empty()) { d.after = Impl::After::StepDone; observe(); return; }
        d.phase = Impl::Phase::Executing;
        return;   // l'étape suivante au prochain tour
    }

    case Impl::Phase::Executing: {
        std::vector<Impl::Result> results;
        {
            std::lock_guard<std::mutex> lk(d.mtx);
            results.swap(d.results);
        }
        for (const auto& r : results) {
            if (d.phase != Impl::Phase::Executing) return;
            if (d.running == 0) break;
            if (r.step) {
                if (*r.step < d.steps.size() && d.steps[*r.step] == Impl::Step::Running)
                    stepEnded(*r.step, r.ok);
            } else if (d.running == 1) {
                stepEnded(runningSteps().front(), r.ok);
            } else {
                finishPlan(PlanOutcome::Failed,
                           "stepFinished(ok) sans indice alors que plusieurs étapes sont en cours");
            }
        }
        if (!results.empty()) return;   // la suite au prochain tour

        if (const auto step = d.nextStep()) { launchStep(*step); return; }
        if (d.running == 0) {
            finishPlan(PlanOutcome::Failed, "aucune étape ne peut partir : ordre du plan impossible");
            return;
        }
        block();   // un stepFinished() arrivé entre-temps annule ce blocage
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

void PlannerBehaviour::orderSteps()
{
    Impl& d = *impl_;
    const std::size_t n = d.plan.size();
    d.before.assign(n, {});
    d.needs.assign(n, {});
    for (std::size_t i = 0; i < n; ++i) {
        if (!d.concurrent()) {
            if (i > 0) d.before[i] = {i - 1};
            continue;
        }
        d.before[i] = predecessors(i);
        d.needs[i]  = resources(d.plan[i]);
        for (std::size_t p : d.before[i])
            if (p >= n || p == i)
                throw std::logic_error("prédécesseur impossible de l'étape " + std::to_string(i) +
                                       " : " + std::to_string(p));
    }
}

void PlannerBehaviour::launchStep(std::size_t step)
{
    Impl& d = *impl_;
    const std::string action = d.plan[step];
    LOG_JSON("step_start",
             {"agent", this_agent ? this_agent->getAgentId().getAgentName() : ""},
             {"label", d.options.label},
             {"index", std::to_string(step)},
             {"action", action});
    if (d.running == 0) {   // fins en retard d'une étape précédente
        std::lock_guard<std::mutex> lk(d.mtx);
        d.results.clear();
    }
    d.steps[step] = Impl::Step::Running;
    ++d.running;
    d.current = step;
    StepStatus st = StepStatus::Failed;
    std::string err;
    if (!guarded([&] { st = executeStep(action); }, err)) {
        d.steps[step] = Impl::Step::Todo;
        --d.running;
        finishPlan(PlanOutcome::Failed, "exécution de " + action + " : " + err);
        return;
    }
    if (st != StepStatus::Pending) { stepEnded(step, st == StepStatus::Done); return; }
    // Rien d'autre à lancer : attendre. Une fin déjà annoncée pendant
    // executeStep() est traitée au prochain tour.
    if (!d.nextStep()) {
        std::lock_guard<std::mutex> lk(d.mtx);
        if (d.results.empty()) block();
    }
}

/** Une étape est finie ; la suite attend que plus aucune ne soit en cours. */
void PlannerBehaviour::stepEnded(std::size_t step, bool ok)
{
    Impl& d = *impl_;
    LOG_JSON("step_end",
             {"agent", this_agent ? this_agent->getAgentId().getAgentName() : ""},
             {"label", d.options.label},
             {"index", std::to_string(step)},
             {"ok", ok ? "true" : "false"});
    d.steps[step] = ok ? Impl::Step::Finished : Impl::Step::Todo;
    --d.running;
    if (ok) ++d.executed;
    const bool first_failure = !ok && !d.failed;
    if (first_failure) d.failed = step;

    if (d.running > 0) {
        if (first_failure && d.options.sibling == PlannerOptions::OnSiblingFailure::CancelAll) {
            std::string err;
            for (std::size_t i : runningSteps())
                if (!guarded([&] { cancelStep(i); }, err)) {
                    finishPlan(PlanOutcome::Failed, "arrêt de l'étape " + std::to_string(i) + " : " + err);
                    return;
                }
        }
        return;
    }
    if (d.failed && d.options.replan == ReplanPolicy::Never) {
        finishPlan(PlanOutcome::Failed, "étape " + std::to_string(*d.failed) + " (" +
                                            d.plan[*d.failed] + ") échouée");
        return;
    }
    d.after = d.failed ? Impl::After::StepFailed : Impl::After::StepDone;
    observe();
}

/** Observe le monde ; la suite est afterObservation(), tout de suite ou à la réponse. */
void PlannerBehaviour::observe()
{
    Impl& d = *impl_;
    {
        std::lock_guard<std::mutex> lk(d.mtx);
        d.awaiting = true;
        d.delivered.reset();
    }
    d.obs_pending = false;
    std::string err;
    const bool ok = guarded([&] { observeWorld(d.executed); }, err);
    d.facts.reset();
    if (ok && d.obs_pending) {
        d.phase = Impl::Phase::Observing;
        std::lock_guard<std::mutex> lk(d.mtx);
        if (!d.delivered) block();
        return;
    }
    {
        std::lock_guard<std::mutex> lk(d.mtx);
        d.awaiting = false;
        d.delivered.reset();
    }
    if (!ok) { finishPlan(PlanOutcome::Failed, "observation : " + err); return; }
    afterObservation();
}

void PlannerBehaviour::afterObservation()
{
    Impl& d = *impl_;
    switch (d.after) {
    case Impl::After::Start: {
        std::string err;
        bool reached = false;
        if (!guarded([&] { reached = goalReached(); }, err)) {
            finishPlan(PlanOutcome::Failed, "observation : " + err);
            return;
        }
        if (reached) { finishPlan(PlanOutcome::Succeeded, "déjà atteint"); return; }
        startPlanning(false, false);
        return;
    }
    case Impl::After::StepFailed: startPlanning(true, true); return;
    case Impl::After::StepDone:   afterStep();               return;
    }
}

void PlannerBehaviour::afterStep()
{
    Impl& d = *impl_;
    std::string err;
    bool deviation = false;
    if (!guarded([&] { deviation = deviates(d.executed); }, err)) {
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
    std::string err;
    for (std::size_t i : runningSteps()) guarded([&] { cancelStep(i); }, err);
    LOG_JSON("plan_end",
             {"agent", this_agent ? this_agent->getAgentId().getAgentName() : ""},
             {"label", d.options.label},
             {"outcome", outcomeName(outcome)},
             {"reason", reason},
             {"executed", std::to_string(d.executed)},
             {"replans", std::to_string(d.replans)});
    guarded([&] { onPlanEnd(outcome, reason); }, err);
}

} // namespace gagent
