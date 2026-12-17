/*
 * HtnPlanner.cpp - pont entre gAgent et H-Planner.
 * Voir include/gagent/planning/HtnPlanner.hpp.
 *
 * Ce fichier est le seul compilé en C++20 (exigé par les en-têtes de
 * H-Planner) ; l'en-tête public reste en C++17. Aucune exception de
 * H-Planner ne sort d'ici : elles deviennent std::runtime_error (chargement)
 * ou std::invalid_argument (requête).
 */

#include <gagent/planning/HtnPlanner.hpp>

#include <hplanner/HPlanner.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <system_error>

namespace gagent {
namespace planning {

struct HtnCancel::Impl {
    hplanner::CancellationToken token;
};

HtnCancel::HtnCancel() : impl_(std::make_shared<Impl>()) {}
void HtnCancel::cancel() const { impl_->token.cancel(); }
bool HtnCancel::cancelled() const { return impl_->token.cancelled(); }

struct HtnPlanner::Impl {
    hplanner::HtnTask task;
    explicit Impl(hplanner::HtnTask t) : task(std::move(t)) {}
};

namespace {

std::string withCode(const hplanner::Error& e)
{
    std::string msg = e.what();
    if (!e.code().empty() && msg.find(e.code()) == std::string::npos)
        msg += " [" + e.code() + "]";
    return msg;
}

/** Appelle f ; une UsageError de H-Planner devient std::invalid_argument. */
template <class F>
auto usage(F f)
{
    try {
        return f();
    } catch (const hplanner::UsageError& e) {
        throw std::invalid_argument("HTN : " + withCode(e));
    } catch (const hplanner::Error& e) {
        throw std::runtime_error("HTN : " + withCode(e));
    }
}

/** 'at hall' -> '(at hall)'. */
std::string paren(const std::string& s)
{
    if (!s.empty() && s.front() == '(') return s;
    return "(" + s + ")";
}

std::string joinText(const std::string& name, const std::vector<std::string>& args)
{
    std::string s = "(" + name;
    for (const auto& a : args) s += " " + a;
    return s + ")";
}

hplanner::State toState(const hplanner::HtnTask& t, const std::vector<std::string>& facts,
                        bool ignore_unknown)
{
    hplanner::State s;
    for (const auto& f : facts) {
        auto id = t.findFact(f);
        if (!id) {
            if (ignore_unknown) continue;
            throw std::invalid_argument(
                "HTN : fait inconnu '" + f + "' : faute de frappe, fait statique fixé par le "
                "problème, ou fait qu'aucune méthode ne peut atteindre depuis l'état et les "
                "tâches du problème (H-Planner n'instancie que ceux-là)");
        }
        s.facts.push_back(*id);
    }
    std::sort(s.facts.begin(), s.facts.end());
    s.facts.erase(std::unique(s.facts.begin(), s.facts.end()), s.facts.end());
    return s;
}

std::vector<std::string> fromState(const hplanner::HtnTask& t, const hplanner::State& s)
{
    std::vector<std::string> out;
    out.reserve(s.facts.size());
    for (auto f : s.facts) out.push_back(paren(t.factName(f)));
    return out;
}

hplanner::Network toNetwork(const hplanner::HtnTask& t, const HtnNetwork& n)
{
    hplanner::Network tn;
    for (const auto& name : n.tasks) {
        auto id = t.findTask(name);
        if (!id) throw std::invalid_argument("HTN : tâche inconnue '" + name + "'");
        tn.tasks.push_back(*id);
    }
    for (const auto& [before, after] : n.ordering) {
        if (before >= n.tasks.size() || after >= n.tasks.size())
            throw std::invalid_argument("HTN : ordre sur une position qui n'existe pas");
        hplanner::NetworkOrdering o;
        o.before = static_cast<std::uint32_t>(before);
        o.after  = static_cast<std::uint32_t>(after);
        tn.ordering.push_back(o);
    }
    return tn;
}

HtnNetwork fromNetwork(const hplanner::HtnTask& t, const hplanner::Network& tn)
{
    HtnNetwork n;
    for (auto id : tn.tasks) n.tasks.push_back(paren(t.taskName(id)));
    for (const auto& o : tn.ordering) n.ordering.emplace_back(o.before, o.after);
    return n;
}

HtnPlan fromPlan(const hplanner::Plan& p)
{
    HtnPlan out;
    for (const auto& a : p.actions)
        out.actions.push_back({a.id, a.name, a.arguments});
    for (auto r : p.roots) out.roots.push_back(r);
    for (const auto& d : p.decompositions) {
        HtnPlan::Decomposition x;
        x.id = d.id;
        x.task = d.task;
        x.arguments = d.arguments;
        x.method = d.method;
        x.children.assign(d.children.begin(), d.children.end());
        out.decompositions.push_back(std::move(x));
    }
    return out;
}

hplanner::Plan toPlan(const HtnPlan& p)
{
    hplanner::Plan out;
    for (const auto& a : p.actions)
        out.actions.push_back({static_cast<std::uint32_t>(a.id), a.name, a.arguments});
    for (auto r : p.roots) out.roots.push_back(static_cast<std::uint32_t>(r));
    for (const auto& d : p.decompositions) {
        hplanner::PlanDecomposition x;
        x.id = static_cast<std::uint32_t>(d.id);
        x.task = d.task;
        x.arguments = d.arguments;
        x.method = d.method;
        for (auto c : d.children) x.children.push_back(static_cast<std::uint32_t>(c));
        out.decompositions.push_back(std::move(x));
    }
    return out;
}

/** Point de départ d'une requête, en valeurs de H-Planner. */
struct Start {
    hplanner::State   state;
    hplanner::Network network;
    bool              custom = false;   // différent de celui du problème
};

Start start(const hplanner::HtnTask& t, const HtnQuery& q)
{
    Start s;
    s.custom  = q.state.has_value() || q.network.has_value();
    s.state   = q.state ? toState(t, *q.state, q.ignore_unknown_facts) : t.initialState();
    s.network = q.network ? toNetwork(t, *q.network) : t.initialNetwork();
    return s;
}

std::string statusName(hplanner::SearchStatus s)
{
    switch (s) {
    case hplanner::SearchStatus::Solved:       return "solved";
    case hplanner::SearchStatus::Unsolvable:   return "unsolvable";
    case hplanner::SearchStatus::LimitReached: return "limit-reached";
    case hplanner::SearchStatus::Cancelled:    return "cancelled";
    }
    return "limit-reached";
}

std::string stopName(hplanner::StopReason r)
{
    switch (r) {
    case hplanner::StopReason::TimeLimit:   return "time";
    case hplanner::StopReason::MemoryLimit: return "memory";
    case hplanner::StopReason::NodeLimit:   return "nodes";
    case hplanner::StopReason::Cancelled:   return "cancelled";
    }
    return "";
}

hplanner::SearchOptions toOptions(const HtnPlanner::SolveOptions& o)
{
    hplanner::SearchOptions s;
    s.algorithm = o.algorithm;
    s.heuristic = o.heuristic;
    s.weight    = o.weight;
    if (o.time_limit_ms) s.timeLimit = std::chrono::milliseconds(*o.time_limit_ms);
    s.memoryLimit  = o.memory_limit_bytes;
    s.nodeLimit    = o.node_limit;
    s.partialOrder = o.partial_order;
    if (o.cancel) s.cancellation = o.cancel->impl()->token;
    return s;
}

HtnPlanner::Result fromResult(const hplanner::SearchResult& r)
{
    HtnPlanner::Result out;
    out.status = statusName(r.status);
    if (r.stop) out.stop = stopName(*r.stop);
    if (r.plan) out.plan = fromPlan(*r.plan);
    out.cost     = r.cost;
    out.seconds  = r.stats.seconds;
    out.expanded = r.stats.expanded;
    return out;
}

HtnPlanner::Check fromCheck(const hplanner::PlanCheck& c)
{
    HtnPlanner::Check out;
    out.valid   = c.valid;
    out.code    = c.code;
    out.message = c.message;
    return out;
}

} // namespace

// -- HtnNetwork, HtnPlan -------------------------------------------------------

HtnNetwork HtnNetwork::sequence(std::vector<std::string> tasks)
{
    HtnNetwork n;
    n.tasks = std::move(tasks);
    // Ordre fermé par transitivité, comme les réseaux que rend H-Planner.
    for (std::size_t i = 0; i < n.tasks.size(); ++i)
        for (std::size_t j = i + 1; j < n.tasks.size(); ++j)
            n.ordering.emplace_back(i, j);
    return n;
}

std::string HtnPlan::Action::text() const { return joinText(name, arguments); }
std::string HtnPlan::Decomposition::text() const { return joinText(task, arguments); }

std::vector<std::string> HtnPlan::steps() const
{
    std::vector<std::string> out;
    out.reserve(actions.size());
    for (const auto& a : actions) out.push_back(a.text());
    return out;
}

std::string HtnPlan::toIpc() const { return toPlan(*this).toIpc(); }

// -- HtnPlanner ----------------------------------------------------------------

HtnPlanner::HtnPlanner(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
HtnPlanner::~HtnPlanner() = default;

namespace {

/** Dossier temporaire privé, effacé à la destruction. */
class TempDir {
public:
    TempDir() {
        std::string tpl = (std::filesystem::temp_directory_path() / "gagent-hddl-XXXXXX").string();
        if (!::mkdtemp(tpl.data()))
            throw std::runtime_error("HDDL : dossier temporaire impossible à créer");
        path_ = tpl;
    }
    ~TempDir() { std::error_code ec; std::filesystem::remove_all(path_, ec); }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    std::string write(const std::string& name, const std::string& text) const {
        const auto p = path_ / name;
        std::ofstream out(p, std::ios::binary);
        out << text;
        if (!out.flush()) throw std::runtime_error("HDDL : écriture impossible de " + p.string());
        return p.string();
    }
private:
    std::filesystem::path path_;
};

/** H-Planner récent : fromStrings ; sinon, par des fichiers temporaires. */
template <class Task>
Task taskFromStrings(const std::string& domain, const std::string& problem,
                     const hplanner::LoadOptions& lo)
{
    if constexpr (requires { Task::fromStrings(std::string_view{}, std::string_view{}, lo); }) {
        return Task::fromStrings(domain, problem, lo);
    } else {
        TempDir dir;
        return Task::fromFiles(dir.write("domain.hddl", domain), dir.write("problem.hddl", problem), lo);
    }
}

/** Charge par load(options) ; les erreurs de H-Planner deviennent std::runtime_error. */
template <class Load>
hplanner::HtnTask loadWith(const HtnLoadOptions& options, Load load)
{
    hplanner::LoadOptions lo;
    if (options.time_limit_ms) lo.timeLimit = std::chrono::milliseconds(*options.time_limit_ms);
    lo.memoryLimit = options.memory_limit_bytes;
    try {
        return load(lo);
    } catch (const hplanner::StoppedError& e) {
        throw std::runtime_error("HDDL : chargement arrêté (" + stopName(e.reason()) + ") : " +
                                 withCode(e));
    } catch (const hplanner::Error& e) {
        std::string msg = "HDDL : " + withCode(e);
        for (const auto& d : e.diagnostics())
            if (d.severity == hplanner::Severity::Error) msg += "\n  " + hplanner::toString(d);
        throw std::runtime_error(msg);
    }
}

} // namespace

std::shared_ptr<HtnPlanner> HtnPlanner::fromFiles(const std::string& domain_path,
                                                  const std::string& problem_path,
                                                  const HtnLoadOptions& options)
{
    auto task = loadWith(options, [&](const hplanner::LoadOptions& lo) {
        return hplanner::HtnTask::fromFiles(domain_path, problem_path, lo);
    });
    return std::shared_ptr<HtnPlanner>(new HtnPlanner(std::make_unique<Impl>(std::move(task))));
}

std::shared_ptr<HtnPlanner> HtnPlanner::fromStrings(const std::string& domain_hddl,
                                                    const std::string& problem_hddl,
                                                    const HtnLoadOptions& options)
{
    auto task = loadWith(options, [&](const hplanner::LoadOptions& lo) {
        return taskFromStrings<hplanner::HtnTask>(domain_hddl, problem_hddl, lo);
    });
    return std::shared_ptr<HtnPlanner>(new HtnPlanner(std::make_unique<Impl>(std::move(task))));
}

HtnPlanner::Result HtnPlanner::solve(const HtnQuery& query) const
{
    return solve(query, SolveOptions{});
}

HtnPlanner::Result HtnPlanner::solve(const HtnQuery& query, const SolveOptions& options) const
{
    const auto& t = impl_->task;
    return usage([&] {
        const Start s = start(t, query);
        // H-Planner ne lit le jeton qu'à intervalles réguliers : une petite
        // recherche finirait avant. Déjà annulé : rien n'est calculé.
        if (options.cancel && options.cancel->cancelled()) {
            Result r;
            r.status = "cancelled";
            r.stop   = "cancelled";
            return r;
        }
        const auto opts = toOptions(options);
        return fromResult(s.custom ? t.solve(s.state, s.network, opts) : t.solve(opts));
    });
}

HtnPlanner::Check HtnPlanner::verify(const HtnPlan& plan, const HtnQuery& query) const
{
    const auto& t = impl_->task;
    return usage([&] {
        const Start s = start(t, query);
        const auto p = toPlan(plan);
        return fromCheck(s.custom ? t.verify(s.state, s.network, p) : t.verify(p));
    });
}

HtnPlanner::Check HtnPlanner::verifyText(const std::string& ipc_plan) const
{
    return usage([&] { return fromCheck(impl_->task.verify(ipc_plan)); });
}

HtnPlanner::Check HtnPlanner::verifyActions(const std::vector<std::string>& actions,
                                            const HtnQuery& query) const
{
    const auto& t = impl_->task;
    return usage([&] {
        // Le réseau de départ est la suite d'actions elle-même : chaque action
        // est une racine du plan, sans décomposition. H-Planner vérifie alors
        // l'exécution et le but d'état, pas les méthodes.
        hplanner::State s0 =
            query.state ? toState(t, *query.state, query.ignore_unknown_facts) : t.initialState();
        hplanner::Network tn;
        hplanner::Plan p;
        for (std::size_t i = 0; i < actions.size(); ++i) {
            auto id = t.findTask(actions[i]);
            if (!id) {
                Check c;
                c.code    = "unknown-action";
                c.message = "step " + std::to_string(i) + " : action inconnue '" + actions[i] + "'";
                return c;
            }
            tn.tasks.push_back(*id);
            for (std::size_t j = 0; j < i; ++j)
                tn.ordering.push_back({static_cast<std::uint32_t>(j), static_cast<std::uint32_t>(i)});
            // Nom et arguments tels que H-Planner les écrit.
            std::istringstream words(t.taskName(*id));
            hplanner::PlanAction a;
            a.id = static_cast<std::uint32_t>(i);
            std::string w;
            words >> a.name;
            if (!a.name.empty() && a.name.front() == '(') a.name.erase(0, 1);
            while (words >> w) {
                if (!w.empty() && w.back() == ')') w.pop_back();
                a.arguments.push_back(w);
            }
            p.actions.push_back(std::move(a));
            p.roots.push_back(static_cast<std::uint32_t>(i));
        }
        return fromCheck(t.verify(s0, tn, p));
    });
}

std::vector<std::string> HtnPlanner::stateAfter(const HtnPlan& plan, std::size_t executed,
                                                const HtnQuery& query) const
{
    const auto& t = impl_->task;
    return usage([&] {
        if (executed > plan.actions.size())
            throw std::invalid_argument("HTN : le plan n'a que " +
                                        std::to_string(plan.actions.size()) + " actions");
        if (!query.state) return fromState(t, t.stateAfter(toPlan(plan), executed));
        // Depuis un autre état : appliquer les actions une à une.
        hplanner::State s = toState(t, *query.state, query.ignore_unknown_facts);
        for (std::size_t i = 0; i < executed; ++i) {
            const auto& a = plan.actions[i];
            auto id = t.findTask(a.text());
            if (!id) throw std::invalid_argument("HTN : action inconnue '" + a.text() + "'");
            hplanner::Network tn;
            tn.tasks.push_back(*id);
            const auto next = t.successors(s, tn);
            if (next.empty())
                throw std::invalid_argument("HTN : l'action " + std::to_string(i) + " '" +
                                            a.text() + "' n'est pas applicable");
            s = t.apply(s, tn, next.front()).first;
        }
        return fromState(t, s);
    });
}

HtnNetwork HtnPlanner::remaining(const HtnPlan& plan, std::size_t executed,
                                 const HtnQuery& query) const
{
    const auto& t = impl_->task;
    return usage([&] {
        const Start s = start(t, query);
        const auto p = toPlan(plan);
        return fromNetwork(t, s.custom ? t.remaining(s.state, s.network, p, executed)
                                       : t.remaining(p, executed));
    });
}

HtnPlanner::Result HtnPlanner::replan(const HtnPlan& plan, std::size_t executed,
                                      const std::vector<std::string>& observed_state,
                                      const HtnQuery& query) const
{
    return replan(plan, executed, observed_state, query, SolveOptions{});
}

HtnPlanner::Result HtnPlanner::replan(const HtnPlan& plan, std::size_t executed,
                                      const std::vector<std::string>& observed_state,
                                      const HtnQuery& query, const SolveOptions& options) const
{
    HtnQuery next;
    next.state   = observed_state;
    next.network = remaining(plan, executed, query);
    next.ignore_unknown_facts = query.ignore_unknown_facts;
    return solve(next, options);
}

std::vector<std::string> HtnPlanner::initialState() const
{
    return usage([&] { return fromState(impl_->task, impl_->task.initialState()); });
}

HtnNetwork HtnPlanner::initialNetwork() const
{
    return usage([&] { return fromNetwork(impl_->task, impl_->task.initialNetwork()); });
}

bool HtnPlanner::totallyOrdered() const { return impl_->task.totallyOrdered(); }

HtnPlanner::Stats HtnPlanner::loadStats() const
{
    const auto& s = impl_->task.loadStats();
    Stats out;
    out.facts          = s.facts;
    out.actions        = s.actions;
    out.compound_tasks = s.compoundTasks;
    out.methods        = s.methods;
    out.parse_seconds  = s.parseSeconds;
    out.ground_seconds = s.groundSeconds;
    return out;
}

std::vector<std::string> HtnPlanner::algorithms() { return hplanner::HtnTask::algorithms(); }
std::vector<std::string> HtnPlanner::heuristics() { return hplanner::HtnTask::heuristics(); }

} // namespace planning
} // namespace gagent
