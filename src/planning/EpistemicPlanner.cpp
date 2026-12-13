/*
 * EpistemicPlanner.cpp - pont entre gAgent et E-Planner.
 * Voir include/gagent/planning/EpistemicPlanner.hpp.
 *
 * Aucune exception de E-Planner ne sort d'ici : elles deviennent
 * std::runtime_error (chargement, modèle incohérent) ou
 * std::invalid_argument (requête, formule, nom inconnu).
 */

#include <gagent/planning/EpistemicPlanner.hpp>

#include <eplanner/EPlanner.hpp>

#include <chrono>
#include <stdexcept>

namespace gagent {
namespace planning {

// -- Types internes -------------------------------------------------------------

struct EpistemicState::Impl {
    eplanner::State state;
    explicit Impl(eplanner::State s) : state(std::move(s)) {}
};

EpistemicState::EpistemicState(std::shared_ptr<const Impl> impl) : impl_(std::move(impl)) {}
std::size_t EpistemicState::worlds() const { return impl_->state.numWorlds(); }
std::size_t EpistemicState::designatedWorlds() const { return impl_->state.numDesignatedWorlds(); }
std::uint64_t EpistemicState::hash() const { return impl_->state.hash(); }

bool operator==(const EpistemicState& a, const EpistemicState& b)
{
    try {
        return a.impl()->state == b.impl()->state;
    } catch (const eplanner::Error&) {
        return false;   // états de deux planificateurs différents
    }
}

struct EpistemicCancel::Impl {
    eplanner::CancellationToken token;
};

EpistemicCancel::EpistemicCancel() : impl_(std::make_shared<Impl>()) {}
void EpistemicCancel::cancel() const { impl_->token.cancel(); }
bool EpistemicCancel::cancelled() const { return impl_->token.cancelled(); }

struct EpistemicPlanner::Impl {
    eplanner::EpistemicTask task;
    explicit Impl(eplanner::EpistemicTask t) : task(std::move(t)) {}
};

namespace {

std::string withCode(const eplanner::Error& e)
{
    std::string msg = e.what();
    if (!e.code().empty() && msg.find(e.code()) == std::string::npos)
        msg += " [" + e.code() + "]";
    return msg;
}

std::string withDiagnostics(const eplanner::Error& e)
{
    std::string msg = withCode(e);
    for (const auto& d : e.diagnostics())
        if (d.severity == eplanner::Severity::Error) msg += "\n  " + eplanner::toString(d);
    return msg;
}

/**
 * Appelle f. Une erreur d'usage ou de lecture (formule, état, nom) devient
 * std::invalid_argument ; une erreur de modèle ou un arrêt, std::runtime_error.
 */
template <class F>
auto guarded(F f)
{
    try {
        return f();
    } catch (const eplanner::UsageError& e) {
        throw std::invalid_argument("EPDDL : " + withCode(e));
    } catch (const eplanner::ParseError& e) {
        throw std::invalid_argument("EPDDL : " + withDiagnostics(e));
    } catch (const eplanner::AnalysisError& e) {
        throw std::invalid_argument("EPDDL : " + withDiagnostics(e));
    } catch (const eplanner::GroundingError& e) {
        throw std::invalid_argument("EPDDL : " + withDiagnostics(e));
    } catch (const eplanner::Error& e) {
        throw std::runtime_error("EPDDL : " + withCode(e));
    }
}

std::string stopName(eplanner::StopReason r)
{
    switch (r) {
    case eplanner::StopReason::TimeLimit:   return "time";
    case eplanner::StopReason::MemoryLimit: return "memory";
    case eplanner::StopReason::NodeLimit:   return "nodes";
    case eplanner::StopReason::Cancelled:   return "cancelled";
    }
    return "";
}

std::string statusName(eplanner::SearchStatus s)
{
    switch (s) {
    case eplanner::SearchStatus::Solved:       return "solved";
    case eplanner::SearchStatus::Unsolvable:   return "unsolvable";
    case eplanner::SearchStatus::LimitReached: return "limit-reached";
    case eplanner::SearchStatus::Cancelled:    return "cancelled";
    }
    return "limit-reached";
}

eplanner::LoadOptions toLoad(const EpistemicLoadOptions& o)
{
    eplanner::LoadOptions lo;
    lo.libraryDirs = o.library_dirs;
    if (o.time_limit_ms) lo.limits.time = std::chrono::milliseconds(*o.time_limit_ms);
    if (o.memory_limit_bytes) lo.limits.memoryBytes = *o.memory_limit_bytes;
    return lo;
}

eplanner::SearchOptions toSearch(const EpistemicPlanner::SolveOptions& o)
{
    eplanner::SearchOptions so;
    so.algorithm = o.algorithm;
    so.heuristic = o.heuristic;
    if (o.time_limit_ms) so.limits.time = std::chrono::milliseconds(*o.time_limit_ms);
    if (o.memory_limit_bytes) so.limits.memoryBytes = *o.memory_limit_bytes;
    so.maxExpansions = o.node_limit;
    if (o.cancel) so.limits.cancellation = o.cancel->impl()->token;
    return so;
}

EpistemicState wrap(eplanner::State s)
{
    return EpistemicState(std::make_shared<const EpistemicState::Impl>(std::move(s)));
}

std::vector<eplanner::ActionId> actionIds(const eplanner::EpistemicTask& t,
                                          const std::vector<std::string>& plan)
{
    std::vector<eplanner::ActionId> ids;
    ids.reserve(plan.size());
    for (const auto& a : plan) ids.push_back(t.actionId(a));
    return ids;
}

std::vector<std::string> names(const std::vector<eplanner::CatalogEntry>& entries)
{
    std::vector<std::string> out;
    for (const auto& e : entries) out.push_back(e.name);
    return out;
}

} // namespace

// -- EpistemicPlanner -----------------------------------------------------------

EpistemicPlanner::EpistemicPlanner(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
EpistemicPlanner::~EpistemicPlanner() = default;

namespace {

template <class F>
std::unique_ptr<EpistemicPlanner::Impl> load(F f)
{
    try {
        return std::make_unique<EpistemicPlanner::Impl>(f());
    } catch (const eplanner::StoppedError& e) {
        throw std::runtime_error("EPDDL : chargement arrêté (" + stopName(e.reason()) + ") : " +
                                 withCode(e));
    } catch (const eplanner::Error& e) {
        throw std::runtime_error("EPDDL : " + withDiagnostics(e));
    }
}

} // namespace

std::shared_ptr<EpistemicPlanner> EpistemicPlanner::fromFiles(const std::vector<std::string>& paths,
                                                              const EpistemicLoadOptions& options)
{
    auto impl = load([&] { return eplanner::EpistemicTask::fromFiles(paths, toLoad(options)); });
    return std::shared_ptr<EpistemicPlanner>(new EpistemicPlanner(std::move(impl)));
}

std::shared_ptr<EpistemicPlanner>
EpistemicPlanner::fromSources(const std::vector<EpistemicSource>& sources,
                              const EpistemicLoadOptions& options)
{
    std::vector<eplanner::Source> src;
    for (const auto& s : sources) src.push_back({s.name, s.text});
    auto impl = load([&] { return eplanner::EpistemicTask::fromSources(src, toLoad(options)); });
    return std::shared_ptr<EpistemicPlanner>(new EpistemicPlanner(std::move(impl)));
}

EpistemicPlanner::Result EpistemicPlanner::solve(const EpistemicQuery& query) const
{
    return solve(query, SolveOptions{});
}

EpistemicPlanner::Result EpistemicPlanner::solve(const EpistemicQuery& query,
                                                 const SolveOptions& options) const
{
    const auto& t = impl_->task;
    return guarded([&] {
        const eplanner::State from = query.state ? query.state->impl()->state : t.initialState();
        const eplanner::Formula goal = query.goal ? t.formula(*query.goal) : t.goal();
        Result out;
        // Déjà annulé : rien n'est calculé (le jeton n'est lu qu'en cours de recherche).
        if (options.cancel && options.cancel->cancelled()) {
            out.status = "cancelled";
            out.stop   = "cancelled";
            return out;
        }
        const auto r = t.solve(from, goal, toSearch(options));
        out.status = statusName(r.status);
        if (r.status == eplanner::SearchStatus::Cancelled) out.stop = "cancelled";
        else if (r.limit) out.stop = stopName(*r.limit);
        for (auto a : r.plan) out.plan.push_back(t.actionName(a));
        out.seconds  = r.stats.seconds;
        out.expanded = r.stats.expanded;
        return out;
    });
}

EpistemicPlanner::Check EpistemicPlanner::validate(const std::vector<std::string>& plan,
                                                   const EpistemicQuery& query) const
{
    const auto& t = impl_->task;
    return guarded([&] {
        const eplanner::State from = query.state ? query.state->impl()->state : t.initialState();
        const eplanner::Formula goal = query.goal ? t.formula(*query.goal) : t.goal();
        const auto r = t.validatePlan(from, actionIds(t, plan), goal);
        Check c;
        c.valid          = r.valid;
        c.failed_step    = r.failedStep ? static_cast<long>(*r.failedStep) : -1;
        c.world_atoms    = r.worldAtoms;
        c.false_subgoals = r.falseSubgoals;
        c.explanation    = r.explanation;
        return c;
    });
}

EpistemicState EpistemicPlanner::initialState() const
{
    return guarded([&] { return wrap(impl_->task.initialState()); });
}

EpistemicState EpistemicPlanner::state(const std::string& init) const
{
    // E-Planner lit un :init complet ; le contenu seul est accepté aussi.
    const auto debut = init.find_first_not_of(" \t\r\n");
    const bool complet = debut != std::string::npos && init.compare(debut, 6, "(:init") == 0;
    const std::string texte = complet ? init : "(:init " + init + ")";
    return guarded([&] { return wrap(impl_->task.stateFromSource({"state", texte})); });
}

bool EpistemicPlanner::holds(const EpistemicState& s, const std::string& formula) const
{
    const auto& t = impl_->task;
    return guarded([&] { return t.holds(s.impl()->state, t.formula(formula)); });
}

bool EpistemicPlanner::satisfiesGoal(const EpistemicState& s) const
{
    return guarded([&] { return impl_->task.satisfiesGoal(s.impl()->state); });
}

std::vector<std::string> EpistemicPlanner::applicableActions(const EpistemicState& s) const
{
    const auto& t = impl_->task;
    return guarded([&] {
        std::vector<std::string> out;
        for (auto a : t.applicableActions(s.impl()->state)) out.push_back(t.actionName(a));
        return out;
    });
}

EpistemicState EpistemicPlanner::apply(const EpistemicState& s, const std::string& action) const
{
    const auto& t = impl_->task;
    return guarded([&] { return wrap(t.apply(s.impl()->state, t.actionId(action))); });
}

std::vector<std::string> EpistemicPlanner::events(const std::string& action) const
{
    const auto& t = impl_->task;
    return guarded([&] {
        const auto a = t.actionId(action);
        std::vector<std::string> out;
        for (auto e : t.events(a)) out.push_back(t.eventName(a, e));
        return out;
    });
}

EpistemicState EpistemicPlanner::progress(const EpistemicState& s, const std::string& action,
                                          const std::string& observed,
                                          const std::string& observer) const
{
    const auto& t = impl_->task;
    return guarded([&] {
        const auto a = t.actionId(action);
        // Nom instancié ('e-tell_alice'), ou nom du domaine ('e-tell') s'il
        // ne désigne qu'un événement de l'action.
        std::optional<eplanner::EventId> exact, prefixe;
        int prefixes = 0;
        for (auto e : t.events(a)) {
            const std::string& nom = t.eventName(a, e);
            if (nom == observed) exact = e;
            else if (nom.compare(0, observed.size() + 1, observed + "_") == 0) { prefixe = e; ++prefixes; }
        }
        const auto ev = exact ? exact : (prefixes == 1 ? prefixe : std::nullopt);
        if (!ev)
            throw std::invalid_argument("EPDDL : l'action '" + action + "' n'a pas d'événement '" +
                                        observed + "'" + (prefixes > 1 ? " (nom ambigu)" : ""));
        return wrap(t.progress(s.impl()->state, a, *ev, t.agentId(observer)));
    });
}

std::string EpistemicPlanner::describe(const EpistemicState& s) const
{
    return guarded([&] { return impl_->task.describe(s.impl()->state); });
}

std::string EpistemicPlanner::goal() const
{
    return guarded([&] { return impl_->task.goal().toString(); });
}

std::vector<std::string> EpistemicPlanner::agents() const
{
    const auto& t = impl_->task;
    std::vector<std::string> out;
    for (std::size_t i = 0; i < t.numAgents(); ++i)
        out.push_back(t.agentName(eplanner::AgentId(static_cast<std::uint32_t>(i))));
    return out;
}

std::vector<std::string> EpistemicPlanner::actions() const
{
    const auto& t = impl_->task;
    std::vector<std::string> out;
    for (std::size_t i = 0; i < t.numActions(); ++i)
        out.push_back(t.actionName(eplanner::ActionId(static_cast<std::uint32_t>(i))));
    return out;
}

std::size_t EpistemicPlanner::atoms() const { return impl_->task.numAtoms(); }

std::vector<std::string> EpistemicPlanner::algorithms() { return names(eplanner::searchAlgorithms()); }
std::vector<std::string> EpistemicPlanner::heuristics() { return names(eplanner::heuristics()); }

} // namespace planning
} // namespace gagent
