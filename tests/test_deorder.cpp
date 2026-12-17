/*
 * test_deorder.cpp - Ordre partiel d'un plan classique (S-Planner)
 *
 *   1. deux robots : actions indépendantes sans ordre, dépendances gardées
 *   2. menaces, préconditions négatives, effets contraires, effets 'when'
 *   3. plans tirés au hasard : toute suite permise est valide et mène au
 *      même état final
 *   4. ClassicalPlanBehaviour : deux robots avancent ensemble
 */

#include <gagent/planning/ClassicalPlanBehaviour.hpp>

#include "plan_behaviour_harness.hpp"

#include <algorithm>
#include <array>
#include <random>
#include <set>

using namespace gagent::planning;
using namespace harness;
using Plan  = std::vector<std::string>;
using Order = std::vector<std::vector<std::size_t>>;

static std::string show(const Order& o)
{
    std::string s;
    for (const auto& v : o) {
        s += "[";
        for (auto i : v) s += std::to_string(i);
        s += "]";
    }
    return s;
}
static void same(const std::string& got, const std::string& want, const std::string& label)
{
    check(got == want, label + (got == want ? " " + got : " : obtenu '" + got + "', attendu '" + want + "'"));
}

/** Domaine sans objet : actions "nom | préconditions | effets". */
static std::shared_ptr<PddlPlanner> task(const std::vector<std::array<std::string, 3>>& actions,
                                         const std::string& init, const std::string& goal,
                                         const std::string& predicates = "(p) (q) (r) (s) (g)")
{
    std::string d = "(define (domain t) (:requirements :strips :negative-preconditions :conditional-effects)"
                    " (:predicates " + predicates + ")";
    for (auto& a : actions)
        d += " (:action " + a[0] + " :parameters () :precondition (and " + a[1] + ") :effect (and " + a[2] + "))";
    return PddlPlanner::fromStrings(d + ")", "(define (problem x) (:domain t) (:init " + init +
                                             ") (:goal (and " + goal + ")))");
}

/** Toutes les suites permises (au plus 'limit') sont valides et finissent dans le même état. */
static std::size_t all_valid(const PddlPlanner& p, const Plan& plan, const Order& before, std::size_t limit)
{
    auto final_state = [&](const Plan& x) {
        const auto c = p.validate(x);
        return c.valid ? std::set<std::string>(c.state.begin(), c.state.end()) : std::set<std::string>{"invalide"};
    };
    const auto want = final_state(plan);
    if (want.count("invalide")) return 0;
    std::size_t seen = 0;
    bool good = true;
    std::vector<std::size_t> cur;
    std::vector<bool> used(plan.size(), false);
    std::function<void()> go = [&] {
        if (!good || seen >= limit) return;
        if (cur.size() == plan.size()) {
            Plan x;
            for (auto i : cur) x.push_back(plan[i]);
            good = final_state(x) == want;
            ++seen;
            return;
        }
        for (std::size_t i = 0; i < plan.size(); ++i) {
            if (used[i] || !std::all_of(before[i].begin(), before[i].end(), [&](auto k) { return used[k]; })) continue;
            used[i] = true; cur.push_back(i);
            go();
            cur.pop_back(); used[i] = false;
        }
    };
    go();
    return good ? seen : 0;
}

static const char* kRobots = R"(
(define (domain robots) (:requirements :strips)
  (:predicates (at ?r ?x) (road ?x ?y) (free ?x))
  (:action move :parameters (?r ?x ?y)
    :precondition (and (at ?r ?x) (road ?x ?y) (free ?y))
    :effect (and (not (at ?r ?x)) (at ?r ?y) (free ?x) (not (free ?y))))))";
static const char* kTwoLanes = R"(
(define (problem lanes) (:domain robots) (:objects r1 r2 a b c d e f)
  (:init (at r1 a) (at r2 d) (road a b) (road b c) (road d e) (road e f)
         (free b) (free c) (free e) (free f))
  (:goal (and (at r1 c) (at r2 f)))))";

/** Deux robots ; un déplacement dure 10 ms. */
struct Fleet : ClassicalPlanBehaviour {
    std::set<std::string> world{"(at r1 a)", "(at r2 d)", "(road a b)", "(road b c)", "(road d e)", "(road e f)",
                                "(free b)", "(free c)", "(free e)", "(free f)"};
    std::int64_t ended = -1;
    std::size_t most = 0;
    int plans = 0;
    bool push = false;   // un déplacement raté : r2 ne bouge pas, sans le dire
    using ClassicalPlanBehaviour::ClassicalPlanBehaviour;
    std::vector<std::string> observe() override { return {world.begin(), world.end()}; }
    StepStatus execute(const std::string& a) override
    {
        struct Later : WakerBehaviour {
            std::function<void()> f;
            Later(Agent* ag, std::function<void()> g) : WakerBehaviour(ag, 10), f(std::move(g)) {}
            void onWake() override { f(); }
        };
        const std::size_t i = currentStep();
        most = std::max(most, runningSteps().size());
        this_agent->addBehaviour(new Later(this_agent, [this, a, i] {
            const std::string r = a.substr(6, 2), x = a.substr(9, 1), y = a.substr(11, 1);
            if (push && a == "(move r2 d e)") push = false;
            else {
                world.erase("(at " + r + " " + x + ")"); world.insert("(at " + r + " " + y + ")");
                world.erase("(free " + y + ")");         world.insert("(free " + x + ")");
            }
            stepFinished(i, true);
        }));
        return StepStatus::Pending;
    }
    std::function<PlanAttempt()> makePlanJob(bool r) override { ++plans; return ClassicalPlanBehaviour::makePlanJob(r); }
    void onPlanEnd(PlanOutcome, const std::string&) override { ended = ms(now()); }
};

int main()
{
    std::cout << "\n--- 1. Deux robots ---\n";
    std::shared_ptr<const PddlPlanner> lanes = PddlPlanner::fromStrings(kRobots, kTwoLanes);
    const Plan two{"(move r1 a b)", "(move r2 d e)", "(move r1 b c)", "(move r2 e f)"};
    const Order o = deorder(*lanes, {}, two);
    same(show(o), "[][][0][1]", "chacun sa voie, sans ordre entre eux :");
    check(all_valid(*lanes, two, o, 100) == 6, "les 6 suites permises sont valides");
    same(show(deorder(*lanes, {}, {"move(r1, a, b)", "move(r2, d, e)", "move(r1, b, c)", "move(r2, e, f)"})),
         "[][][0][1]", "écriture 'move(r1, a, b)' :");
    {
        Query q;
        q.state = std::vector<std::string>{"(at r1 a)", "(at r2 b)", "(road a b)", "(road b c)", "(free c)"};
        q.goal  = std::vector<std::string>{"(at r1 b)"};
        same(show(deorder(*lanes, q, {"(move r2 b c)", "(move r1 a b)"})), "[][0]",
             "état et but donnés : r1 attend que r2 libère la place :");
    }
    bool thrown = false;
    try { deorder(*lanes, {}, {"(move r1 b c)"}); } catch (const std::invalid_argument&) { thrown = true; }
    check(thrown && deorder(*task({}, "(g)", "(g)"), {}, {}).empty(), "plan invalide refusé ; plan vide accepté");

    std::cout << "\n--- 2. Cas particuliers ---\n";
    auto o2 = [](const std::shared_ptr<PddlPlanner>& t, const Plan& p) {
        const Order x = deorder(*t, {}, p);
        check(all_valid(*t, p, x, 1000) > 0, "  suites permises valides, même état final");
        return show(x);
    };
    same(o2(task({{"use", "(p)", "(g)"}, {"break", "", "(not (p)) (q)"}}, "(p)", "(g) (q)"), {"(use)", "(break)"}),
         "[][0]", "menace : on défait p après s'en être servi :");
    same(o2(task({{"use", "(not (p))", "(g)"}, {"set", "", "(p) (q)"}}, "", "(g) (q)"), {"(use)", "(set)"}),
         "[][0]", "précondition négative :");
    same(o2(task({{"on", "", "(p) (g)"}, {"off", "", "(not (p)) (q)"}}, "", "(g) (q)"), {"(on)", "(off)"}),
         "[][0]", "effets contraires dont personne n'a besoin :");
    same(o2(task({{"keep", "", "(p) (g)"}, {"off", "", "(not (p)) (q)"}}, "(p)", "(g) (q)"), {"(keep)", "(off)"}),
         "[][0]", "effet contraire invisible (p déjà vrai) :");
    same(o2(task({{"x", "", "(p) (g)"}, {"y", "", "(p) (q)"}}, "", "(g) (q) (p)"), {"(x)", "(y)"}),
         "[][]", "même effet deux fois : sans ordre :");
    const auto w = task({{"set", "", "(p)"}, {"cond", "", "(when (p) (g))"}, {"other", "", "(q)"}, {"last", "", "(s)"}},
                        "", "(g) (q) (s)");
    const std::string ws = o2(w, {"(set)", "(cond)", "(other)", "(last)"});
    check(w->hasConditionalEffects("COND"), "'when' repéré dans le domaine");
    if (w->hasConditionalEffects("set"))
        same(ws, "[][0][1][2]", "sans l'API de lecture de S-Planner : ordre du plan gardé :");
    else
        same(ws, "[][0][1][1]", "l'action à 'when' garde sa place, les autres sont libres :");

    std::cout << "\n--- 3. Plans au hasard ---\n";
    {
        std::mt19937 rng(7);
        auto pick = [&](int n) { return int(rng() % unsigned(n)); };
        const std::vector<std::string> atoms{"(p0)", "(p1)", "(p2)", "(p3)", "(p4)", "(p5)", "(p6)", "(p7)"};
        int plans = 0, bad = 0, freed = 0;
        std::size_t orders = 0;
        while (plans < 150) {
            auto lits = [&](int max, bool distinct_effects) {
                std::string s; std::set<int> used;
                for (int k = pick(max + 1) + (distinct_effects ? 1 : 0); k > 0; --k) {
                    const int a = pick(8);
                    if (!used.insert(a).second) continue;
                    s += pick(3) ? atoms[a] : "(not " + atoms[a] + ")";
                    s += " ";
                }
                return s;
            };
            std::vector<std::array<std::string, 3>> acts;
            for (int a = 0; a < 8; ++a) {
                std::string eff = lits(2, true);
                if (plans % 5 == 0 && a == 0) eff += "(when " + atoms[pick(8)] + " " + atoms[pick(8)] + ")";
                acts.push_back({"a" + std::to_string(a), lits(2, false), eff});
            }
            std::string init;
            for (auto& a : atoms) if (pick(2)) init += a + " ";
            const auto t = task(acts, init, "", "(p0) (p1) (p2) (p3) (p4) (p5) (p6) (p7)");
            Plan plan;
            for (int tries = 0; tries < 60 && plan.size() < 6; ++tries) {
                Plan x = plan;
                x.push_back("(a" + std::to_string(pick(8)) + ")");
                if (t->validate(x).valid) plan = x;
            }
            if (plan.size() < 4) continue;
            // But : deux littéraux vrais à la fin.
            const auto end = t->validate(plan).state;
            std::string goal;
            for (int k = 0; k < 2; ++k) {
                const auto& a = atoms[pick(8)];
                goal += std::count(end.begin(), end.end(), a) ? a : "(not " + a + ")";
            }
            const auto g = task(acts, init, goal, "(p0) (p1) (p2) (p3) (p4) (p5) (p6) (p7)");
            const Order x = deorder(*g, {}, plan);
            const std::size_t n = all_valid(*g, plan, x, 720);
            ++plans;
            orders += n;
            bad += n == 0;
            freed += n > 1;
        }
        check(bad == 0, std::to_string(plans) + " plans, " + std::to_string(orders) +
                            " suites rejouées, toutes valides, même état final");
        check(freed > 40, std::to_string(freed) + " plans gagnent en liberté");
    }

    std::cout << "\n--- 4. ClassicalPlanBehaviour ---\n";
    auto fleet = [&](unsigned n, bool push) {
        Fleet* f = nullptr;
        PlannerOptions po;
        po.max_concurrent = n;
        simulate<Fleet>(f, [&](Agent* a) {
            auto* x = new Fleet(a, lanes, std::vector<std::string>{}, po);
            x->push = push;
            return x;
        });
        return "fin " + std::to_string(f->ended) + " ms, " + std::to_string(f->most) + " à la fois, " +
               std::to_string(f->plans) + " plan(s), issue " + std::to_string(f->exitValue());
    };
    same(fleet(1, false), "fin 40 ms, 1 à la fois, 1 plan(s), issue 0", "une étape à la fois :");
    same(fleet(2, false), "fin 20 ms, 2 à la fois, 1 plan(s), issue 0", "les deux robots ensemble :");
    same(fleet(2, true), "fin 30 ms, 2 à la fois, 2 plan(s), issue 0", "un écart, vu au repos : replanification :");
    return summary();
}
