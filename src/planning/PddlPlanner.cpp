/*
 * PddlPlanner.cpp - pont entre gAgent et S-Planner.
 * Voir include/gagent/planning/PddlPlanner.hpp.
 */

#include <gagent/planning/PddlPlanner.hpp>
#include <gagent/utils/Logger.hpp>

#include <S-Planner/Json.hpp>
#include <S-Planner/Planner.hpp>
#if __has_include(<S-Planner/Pddl.hpp>)
#include <S-Planner/Pddl.hpp>
#define GAGENT_SPLANNER_HAS_READER 1
#endif

#include <nlohmann/json.hpp>

#include <cctype>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iterator>
#include <mutex>
#include <set>
#include <stdexcept>

namespace gagent {
namespace planning {

using json = nlohmann::json;

/**
 * Le problème chargé (avec l'élagage choisi) et, au besoin, une seconde
 * version sans élagage, chargée une seule fois à la première requête qui le
 * demande.
 */
struct PddlPlanner::Impl {
    splanner::PlanningTask task;
    LoadOptions            options;
    bool                   from_files = true;
    std::string            domain, problem;   // chemins ou textes

    mutable std::once_flag                         unpruned_once;
    mutable std::optional<splanner::PlanningTask>  unpruned_task;
    mutable std::string                            unpruned_error;

    std::set<std::string> conditional;             // actions avec un 'when'
    bool                  all_conditional = false; // inconnu : toutes

    const splanner::PlanningTask* unpruned() const
    {
        std::call_once(unpruned_once, [this] {
            splanner::LoadOptions o;
            o.prune_static_actions = false;
            try {
                unpruned_task = from_files ? splanner::PlanningTask::fromFiles(domain, problem, o)
                                           : splanner::PlanningTask::fromStrings(domain, problem, o);
                LOG_JSON("pddl_unpruned_load", {"domain", unpruned_task->domainName()},
                         {"problem", unpruned_task->problemName()});
            } catch (const std::exception& e) {
                unpruned_error = e.what();
            }
        });
        return unpruned_task ? &*unpruned_task : nullptr;
    }

    /**
     * Appelle f(tâche) ; si S-Planner refuse la requête (std::invalid_argument)
     * alors que l'élagage est actif et la relance permise, recommence une fois
     * sur la tâche sans élagage. retried indique si la relance a eu lieu.
     */
    template <class F>
    auto run(F f, bool& retried) const
    {
        retried = false;
        try {
            return f(task);
        } catch (const std::invalid_argument&) {
            if (!options.prune_static_actions || !options.retry_without_pruning) throw;
            const splanner::PlanningTask* full = unpruned();
            if (!full) throw;
            retried = true;
            return f(*full);   // même erreur (prédicat inconnu...) : elle remonte
        }
    }
};

namespace {

std::string trim(const std::string& s)
{
    std::size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

std::string lower(std::string s)
{
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

#ifdef GAGENT_SPLANNER_HAS_READER
bool has_when(const splanner::pddl::Effect& e)
{
    return e.kind == splanner::pddl::Effect::Kind::When ||
           std::any_of(e.children.begin(), e.children.end(), has_when);
}
#endif

/** Note les actions à effets conditionnels du domaine (déjà lu sans erreur). */
void find_conditional(PddlPlanner::Impl& impl)
{
#ifdef GAGENT_SPLANNER_HAS_READER
    const auto domain = impl.from_files ? splanner::pddl::readDomain(impl.domain)
                                        : splanner::pddl::readDomainText(impl.domain);
    for (const auto& a : domain.actions)
        if (has_when(a.effect)) impl.conditional.insert(lower(a.name));
#else
    std::string text = impl.domain;
    if (impl.from_files) {
        std::ifstream f(impl.domain);
        text.assign(std::istreambuf_iterator<char>(f), {});
    }
    // '(when' quelque part, espaces permis ; un commentaire peut compter à tort,
    // ce qui ne fait que garder l'ordre du plan.
    text = lower(text);
    for (std::size_t i = text.find('('); i != std::string::npos; i = text.find('(', i + 1)) {
        const std::size_t w = text.find_first_not_of(" \t\r\n", i + 1);
        if (w != std::string::npos && text.compare(w, 4, "when") == 0) impl.all_conditional = true;
    }
#endif
}

/** '(on a b)' -> positif ; '(not (on a b))' -> négatif. Lève std::invalid_argument. */
void parse_literal(const std::string& text, splanner::Goal& goal)
{
    const std::string t = trim(text);
    std::string head;
    for (std::size_t i = 1; i < t.size() && i < 4; ++i)
        head += char(std::tolower(static_cast<unsigned char>(t[i])));
    if (t.size() > 6 && t.front() == '(' && t.back() == ')' && head == "not" &&
        (std::isspace(static_cast<unsigned char>(t[4])) || t[4] == '(')) {
        goal.negative.push_back(splanner::GroundAtom::parse(trim(t.substr(4, t.size() - 5))));
    } else {
        goal.positive.push_back(splanner::GroundAtom::parse(t));
    }
}

splanner::SearchQuery to_query(const Query& q)
{
    splanner::SearchQuery sq;
    if (q.state) {
        std::vector<splanner::GroundAtom> atoms;
        atoms.reserve(q.state->size());
        for (const auto& a : *q.state) atoms.push_back(splanner::GroundAtom::parse(a));
        sq.initial_state = std::move(atoms);
    }
    if (q.goal) {
        splanner::Goal g;
        for (const auto& l : *q.goal) parse_literal(l, g);
        sq.goal = std::move(g);
    }
    return sq;
}

std::string join_lines(const std::vector<std::string>& steps)
{
    std::string text;
    for (const auto& s : steps) { text += s; text += '\n'; }
    return text;
}

PddlPlanner::Check to_check(const splanner::ValidationReport& r)
{
    PddlPlanner::Check c;
    c.valid         = r.valid;
    c.error         = splanner::toString(r.error);
    c.failed_step   = r.failed_step;
    c.failed_action = r.failed_action;
    c.message       = r.message;
    for (const auto& l : r.unsatisfied) c.unsatisfied.push_back(l.toPddl());
    for (const auto& a : r.state)       c.state.push_back(a.toPddl());
    c.steps_applied = r.steps_applied;
    c.cost          = r.cost;
    c.report_json   = splanner::toJson(r);
    return c;
}

PddlPlanner::Check query_error(const std::exception& e)
{
    PddlPlanner::Check c;
    c.error   = "query";
    c.message = std::string("état ou but refusé : ") + e.what();
    return c;
}

} // namespace

PddlPlanner::PddlPlanner(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
PddlPlanner::~PddlPlanner() = default;

std::shared_ptr<PddlPlanner> PddlPlanner::load(bool files, const std::string& domain,
                                               const std::string& problem, const LoadOptions& options)
{
    splanner::LoadOptions o;
    o.prune_static_actions = options.prune_static_actions;
    try {
        auto task = files ? splanner::PlanningTask::fromFiles(domain, problem, o)
                          : splanner::PlanningTask::fromStrings(domain, problem, o);
        auto impl = std::unique_ptr<Impl>(new Impl{
            std::move(task), options, files, domain, problem, {}, {}, {}, {}, false});
        find_conditional(*impl);
        return std::shared_ptr<PddlPlanner>(new PddlPlanner(std::move(impl)));
    } catch (const splanner::PddlError& e) {
        throw std::runtime_error(std::string("PDDL : ") + e.what());
    }
}

std::shared_ptr<PddlPlanner> PddlPlanner::fromFiles(const std::string& domain_path,
                                                    const std::string& problem_path,
                                                    const LoadOptions& options)
{
    return load(true, domain_path, problem_path, options);
}

std::shared_ptr<PddlPlanner> PddlPlanner::fromStrings(const std::string& domain_pddl,
                                                      const std::string& problem_pddl,
                                                      const LoadOptions& options)
{
    return load(false, domain_pddl, problem_pddl, options);
}

PddlPlanner::Check PddlPlanner::validate(const std::vector<std::string>& plan,
                                         const Query& query) const
{
    try {
        const splanner::SearchQuery q = to_query(query);
        const std::string text = join_lines(plan);
        bool retried = false;
        Check c = to_check(impl_->run(
            [&](const splanner::PlanningTask& t) { return t.validatePlanText(text, q); }, retried));
        c.unpruned = retried;
        return c;
    } catch (const std::invalid_argument& e) {
        return query_error(e);
    }
}

std::vector<std::size_t> PddlPlanner::Analysis::removableSteps() const
{
    std::vector<std::size_t> v;
    for (std::size_t i = 0; i < steps.size(); ++i)
        if (steps[i].removable) v.push_back(i);
    return v;
}

PddlPlanner::Analysis PddlPlanner::analyze(const std::vector<std::string>& plan,
                                           const Query& query) const
{
    Analysis out;
    splanner::CausalAnalysis a;
    try {
        const splanner::SearchQuery q = to_query(query);
        const std::string text = join_lines(plan);
        bool retried = false;
        a = impl_->run(
            [&](const splanner::PlanningTask& t) { return t.analyzePlanText(text, q); }, retried);
        out.validation = to_check(a.validation);
        out.validation.unpruned = retried;
    } catch (const std::invalid_argument& e) {
        out.validation = query_error(e);
        return out;
    }
    for (const auto& l : a.links) {
        Analysis::Link link;
        link.producer = l.producer;
        link.consumer = l.consumer;
        link.literal  = l.literal.toPddl();
        for (const auto& t : l.threats) link.threats.push_back(t.step);
        out.links.push_back(std::move(link));
    }
    for (const auto& s : a.steps)
        out.steps.push_back(Analysis::Step{s.action, s.removable, s.supports});
    out.json = splanner::toJson(a);
    return out;
}

PddlPlanner::Plan PddlPlanner::solve(const Query& query) const
{
    return solve(query, SolveOptions{});
}

PddlPlanner::Plan PddlPlanner::solve(const Query& query, const SolveOptions& options) const
{
    splanner::SearchOptions o;
    if (auto a = splanner::parseAlgorithm(options.algorithm)) o.algorithm = *a;
    else throw std::invalid_argument("PddlPlanner : algorithme inconnu : " + options.algorithm);
    if (auto h = splanner::parseHeuristic(options.heuristic)) o.heuristic = *h;
    else throw std::invalid_argument("PddlPlanner : heuristique inconnue : " + options.heuristic);
    if (options.time_limit_ms) o.time_limit = std::chrono::milliseconds(*options.time_limit_ms);
    if (options.node_limit)    o.node_limit = std::uint64_t(*options.node_limit);

    const splanner::SearchQuery q = to_query(query);   // littéral mal écrit : lève ici
    bool retried = false;
    const splanner::SearchResult r =
        impl_->run([&](const splanner::PlanningTask& t) { return t.solve(q, o); }, retried);
    Plan p;
    p.status   = splanner::toString(r.status);
    p.cost     = r.cost;
    p.unpruned = retried;
    for (const auto& s : r.plan) p.steps.push_back(s.toPddl());
    p.result_json = splanner::toJson(r);
    return p;
}

bool PddlPlanner::hasConditionalEffects(const std::string& name) const
{
    return impl_->all_conditional || impl_->conditional.count(lower(name)) > 0;
}

std::string PddlPlanner::domainName() const  { return impl_->task.domainName(); }
std::string PddlPlanner::problemName() const { return impl_->task.problemName(); }

// -- Ordre partiel --------------------------------------------------------------

namespace {

using Atoms = std::set<std::string>;

/** '(not (on a b))' -> "(on a b)" et vrai. */
std::pair<std::string, bool> atom_of(const std::string& literal)
{
    if (literal.compare(0, 5, "(not ") != 0) return {literal, false};
    return {trim(literal.substr(5, literal.size() - 6)), true};
}

/** Nom de l'action dans '(move a b)' ou 'move(a, b)'. */
std::string action_name(const std::string& step)
{
    const std::size_t b = step.find_first_not_of(" \t(");
    if (b == std::string::npos) return "";
    return step.substr(b, step.find_first_of(" \t(),", b) - b);
}

/** État après 'action' depuis 'before' ; rien si elle n'est pas applicable. */
std::optional<Atoms> apply(const PddlPlanner& planner, const Atoms& before, const std::string& action)
{
    Query q;
    q.state = std::vector<std::string>(before.begin(), before.end());
    const PddlPlanner::Check c = planner.validate({action}, q);
    if (c.error != "none" && c.error != "goal-not-reached") return std::nullopt;
    return Atoms(c.state.begin(), c.state.end());
}

} // namespace

std::vector<std::vector<std::size_t>> deorder(const PddlPlanner& planner, const Query& start,
                                              const std::vector<std::string>& plan)
{
    const std::size_t n = plan.size();
    const PddlPlanner::Analysis analysis = planner.analyze(plan, start);
    if (!analysis.validation.valid)
        throw std::invalid_argument("deorder : plan invalide : " + analysis.validation.message);
    if (analysis.steps.size() != n)
        throw std::invalid_argument("deorder : une action par étape attendue");

    std::vector<std::vector<bool>> prec(n, std::vector<bool>(n, false));   // prec[i][j] : i avant j, i < j
    auto order = [&](std::size_t a, std::size_t b) { if (a != b) prec[std::min(a, b)][std::max(a, b)] = true; };

    // Liens causaux, et étapes qui pourraient les défaire.
    std::vector<Atoms> positive(n), negative(n);   // préconditions
    for (const auto& l : analysis.links) {
        if (l.consumer >= 0) {
            const auto [atom, negated] = atom_of(l.literal);
            (negated ? negative : positive)[std::size_t(l.consumer)].insert(atom);
            if (l.producer >= 0) order(std::size_t(l.producer), std::size_t(l.consumer));
        }
        for (long t : l.threats) {   // avant le producteur, ou après le consommateur
            if (l.producer >= 0 && t < l.producer) order(std::size_t(t), std::size_t(l.producer));
            else if (l.consumer >= 0)              order(std::size_t(l.consumer), std::size_t(t));
        }
    }

    // Effets de chaque étape sur les atomes que le plan fait changer. Essayée
    // depuis un état où ils sont faux, l'étape montre ceux qu'elle ajoute ;
    // depuis un état où ils sont vrais, ceux qu'elle retire.
    std::vector<Atoms> states(1);
    {
        Query q = start;
        q.goal  = std::vector<std::string>{};
        const auto c = planner.validate({}, q);
        states[0] = Atoms(c.state.begin(), c.state.end());
    }
    std::vector<bool> opaque(n, false);   // effets inconnus : garde sa place
    for (std::size_t i = 0; i < n; ++i) {
        auto next = apply(planner, states[i], plan[i]);
        if (!next) throw std::invalid_argument("deorder : étape non rejouée : " + plan[i]);
        states.push_back(std::move(*next));
        opaque[i] = planner.hasConditionalEffects(action_name(plan[i]));
    }
    Atoms changing, always = states[0];
    for (const auto& s : states) {
        changing.insert(s.begin(), s.end());
        for (auto it = always.begin(); it != always.end();) it = s.count(*it) ? std::next(it) : always.erase(it);
    }
    for (const auto& a : always) changing.erase(a);

    std::vector<Atoms> adds(n), dels(n);
    for (std::size_t i = 0; i < n; ++i) {
        if (opaque[i]) continue;
        Atoms low = states[i], high = states[i];
        for (const auto& a : changing) {
            if (!positive[i].count(a)) low.erase(a);
            if (!negative[i].count(a)) high.insert(a);
        }
        const auto after_low = apply(planner, low, plan[i]), after_high = apply(planner, high, plan[i]);
        if (!after_low || !after_high) { opaque[i] = true; continue; }
        for (const auto& a : changing) {
            if (after_low->count(a) && !low.count(a))   adds[i].insert(a);
            if (!after_high->count(a) && high.count(a)) dels[i].insert(a);
        }
    }
    auto meet = [](const Atoms& a, const Atoms& b) {
        return std::any_of(a.begin(), a.end(), [&](const std::string& x) { return b.count(x) > 0; });
    };
    for (std::size_t j = 0; j < n; ++j)
        for (std::size_t i = 0; i < j; ++i)
            if (opaque[i] || opaque[j] || meet(adds[i], dels[j]) || meet(dels[i], adds[j])) order(i, j);

    // Ne garder que les liens directs : i avant j est inutile s'il passe par k.
    std::vector<std::vector<bool>> reach = prec;
    for (std::size_t k = 0; k < n; ++k)
        for (std::size_t i = 0; i < k; ++i)
            if (reach[i][k])
                for (std::size_t j = k + 1; j < n; ++j)
                    if (reach[k][j]) reach[i][j] = true;
    std::vector<std::vector<std::size_t>> before(n);
    for (std::size_t j = 0; j < n; ++j)
        for (std::size_t i = 0; i < j; ++i) {
            if (!prec[i][j]) continue;
            bool direct = true;
            for (std::size_t k = i + 1; k < j && direct; ++k) direct = !(reach[i][k] && reach[k][j]);
            if (direct) before[j].push_back(i);
        }
    return before;
}

// -- Validateur ---------------------------------------------------------------

PddlPlanValidator::PddlPlanValidator(std::shared_ptr<const PddlPlanner> planner)
    : PddlPlanValidator(std::move(planner), Options{}) {}

PddlPlanValidator::PddlPlanValidator(std::shared_ptr<const PddlPlanner> planner, Options options)
    : planner_(std::move(planner)), options_(std::move(options))
{
    if (!planner_) throw std::invalid_argument("PddlPlanValidator : planificateur nul");
}

tools::Verdict PddlPlanValidator::validate(const tools::ProposedAction& action)
{
    if (action.tool != options_.tool) return tools::Verdict::accept();

    const json args = json::parse(action.args_json, nullptr, false);
    auto it = args.is_object() ? args.find(options_.plan_field) : args.end();
    if (it == args.end())
        return tools::Verdict::reject("pas de plan (champ '" + options_.plan_field + "')");

    std::vector<std::string> steps;
    if (it->is_string()) {
        steps.push_back(it->get<std::string>());      // texte : une action par ligne
    } else if (it->is_array()) {
        for (const auto& s : *it) {
            if (!s.is_string()) return tools::Verdict::reject("le plan doit être une liste de chaînes");
            steps.push_back(s.get<std::string>());
        }
    } else {
        return tools::Verdict::reject("le plan doit être une liste de chaînes ou un texte");
    }
    if (steps.empty()) return tools::Verdict::reject("plan vide");

    Query q;
    if (options_.current_state) q.state = options_.current_state();
    if (options_.current_goal)  q.goal  = options_.current_goal();

    if (!options_.reject_removable_steps) {
        const PddlPlanner::Check c = planner_->validate(steps, q);
        return c.valid ? tools::Verdict::accept() : tools::Verdict::reject(c.message);
    }

    const PddlPlanner::Analysis a = planner_->analyze(steps, q);
    if (!a.validation.valid) return tools::Verdict::reject(a.validation.message);
    const auto useless = a.removableSteps();
    if (useless.empty()) return tools::Verdict::accept();
    std::string reason = "plan valide mais avec des étapes inutiles (le plan reste valide sans elles) :";
    for (std::size_t i : useless)
        reason += " étape " + std::to_string(i + 1) + " " + a.steps[i].action + ";";
    reason.pop_back();
    return tools::Verdict::reject(reason);
}

// -- Outil de planification --------------------------------------------------

void addPlanTool(tools::ToolRegistry& registry, std::shared_ptr<const PddlPlanner> planner,
                 PlanToolOptions options)
{
    if (!planner) throw std::invalid_argument("addPlanTool : planificateur nul");
    tools::ToolSpec spec;
    spec.name         = options.name;
    spec.description  = options.description;
    spec.input_schema = R"({"type":"object","properties":{"goal":{"type":"array",
        "items":{"type":"string"},
        "description":"but facultatif : littéraux PDDL, par exemple [\"(on b c)\"]"}}})";
    spec.long_running = true;
    spec.sim_duration = options.sim_duration;

    PddlPlanner::SolveOptions solve = options.solve;
    if (!solve.time_limit_ms && options.time_limit_ms > 0) solve.time_limit_ms = options.time_limit_ms;
    StateFn state_fn = options.current_state;
    StateFn goal_fn  = options.current_goal;

    // Outil long : la fonction (et current_state, current_goal) s'exécute sur un worker.
    registry.add(spec, [planner, solve, state_fn, goal_fn](const std::string& args_json) {
        Query q;
        if (state_fn) q.state = state_fn();
        const json args = json::parse(args_json, nullptr, false);
        if (args.is_object() && args.contains("goal")) {
            const json& g = args["goal"];
            if (!g.is_array()) return tools::ToolResult::failure("goal : liste de chaînes attendue");
            std::vector<std::string> goal;
            for (const auto& l : g) {
                if (!l.is_string()) return tools::ToolResult::failure("goal : liste de chaînes attendue");
                goal.push_back(l.get<std::string>());
            }
            q.goal = std::move(goal);
        } else if (goal_fn) {
            q.goal = goal_fn();
        }
        const PddlPlanner::Plan p = planner->solve(q, solve);   // requête invalide : lève -> échec
        json out;
        out["status"] = p.status;
        out["plan"]   = p.steps;
        out["cost"]   = p.cost;
        return tools::ToolResult::success(out.dump());
    });
}

} // namespace planning
} // namespace gagent
