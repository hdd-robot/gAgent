/*
 * test_pddl_planner.cpp — Validateur de plans PDDL (gagent_splanner, E7b)
 *
 * Construit seulement avec -DGAGENT_WITH_SPLANNER=ON. Monde des blocs :
 * trois blocs sur la table ; but : a sur b, b sur c.
 *
 *   1. PddlPlanner : chargement (erreur claire), calcul d'un plan, plan
 *      valide, étape non applicable, action inconnue, but non atteint,
 *      écriture « pickup(b) », état courant fourni par l'application
 *   2. PddlPlanValidator : seul l'outil visé est contrôlé ; plan correct
 *      accepté ; plan faux refusé avec la raison ; plan absent ou mal formé
 *   3. Avec ToolRegistry : le garde-fou empêche l'exécution d'un plan faux ;
 *      l'outil pddl_plan rend un plan que le garde-fou accepte
 *   4. Plusieurs threads vérifient en même temps ; quatre threads déclenchent
 *      ensemble le rechargement sans élagage (un seul a lieu)
 */

#include <gagent/planning/PddlPlanner.hpp>
#include <gagent/tools/ToolRegistry.hpp>

#include <nlohmann/json.hpp>

#include <gagent/utils/Logger.hpp>

#include <algorithm>
#include <atomic>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace gagent;
using namespace gagent::planning;
using namespace gagent::tools;
using json = nlohmann::json;

#ifndef GAGENT_SOURCE_DIR
#error "GAGENT_SOURCE_DIR doit être défini par CMake"
#endif

static int g_ok = 0, g_fail = 0;
static void check(bool cond, const std::string& label)
{
    std::cout << "  [" << (cond ? "OK  " : "FAIL") << "] " << label << "\n" << std::flush;
    cond ? g_ok++ : g_fail++;
}

static const std::string DIR = std::string(GAGENT_SOURCE_DIR) + "/tests/data/pddl/";

static ProposedAction exec(const json& args)
{
    return ProposedAction{"agent", "execute_plan", args.dump()};
}

int main()
{
    std::cout << "=== test_pddl_planner ===\n";

    std::cout << "\n--- 1. PddlPlanner ---\n";
    bool threw = false;
    try { PddlPlanner::fromFiles(DIR + "absent.pddl", DIR + "blocks-problem.pddl"); }
    catch (const std::runtime_error& e) { threw = std::string(e.what()).rfind("PDDL : ", 0) == 0; }
    check(threw, "fichier absent : std::runtime_error « PDDL : … »");

    auto pddl = PddlPlanner::fromFiles(DIR + "blocks-domain.pddl", DIR + "blocks-problem.pddl");
    check(pddl->domainName() == "blocks" && pddl->problemName() == "tour-abc", "domaine et problème chargés");

    const auto plan = pddl->solve();
    std::string shown;
    for (auto& s : plan.steps) shown += s + " ";
    check(plan.solved() && plan.steps.size() == 4, "plan calculé (4 étapes) : " + shown);
    check(pddl->validate(plan.steps).valid, "le plan calculé est valide");

    auto c = pddl->validate({"(stack b c)", "(pickup a)"});
    check(!c.valid && c.error == "preconditions-false" && c.failed_step == 0 &&
          c.failed_action == "(stack b c)" && c.message.find("(holding b)") != std::string::npos,
          "étape non applicable : étape 0, précondition fausse nommée — " + c.message);
    check(json::parse(c.report_json)["schema"] == "s-planner.validation-report", "rapport JSON complet");

    c = pddl->validate({"(voler a b)"});
    check(!c.valid && c.error == "unknown-action", "action inconnue : " + c.message);

    c = pddl->validate({"(pickup b)"});
    check(!c.valid && c.error == "goal-not-reached" && c.failed_step == -1,
          "but non atteint : " + c.message);

    check(pddl->validate({"pickup(b)", "stack(b, c)", "PICKUP(a)", "(stack a b)"}).valid,
          "écritures « pickup(b) », « (stack a b) », casse indifférente");

    // État courant : b est déjà sur c, la main est vide.
    const std::vector<std::string> now = {"(ontable a)", "(ontable c)", "(on b c)",
                                          "(clear a)", "(clear b)", "(handempty)"};
    check(pddl->validate({"(pickup a)", "(stack a b)"}, Query{now, std::nullopt}).valid &&
          !pddl->validate({"(pickup a)", "(stack a b)"}).valid,
          "état courant fourni : le plan court est valide depuis cet état, pas depuis l'état initial");
    const auto from_now = pddl->solve(Query{now, std::nullopt});
    check(from_now.solved() && from_now.steps.size() == 2, "plan calculé depuis l'état courant : 2 étapes");
    c = pddl->validate({"(pickup a)"}, Query{std::vector<std::string>{"((mal écrit"}, std::nullopt});
    check(!c.valid && c.error == "query", "état courant mal écrit : refus clair — " + c.message);

    std::cout << "\n--- 1b. Détail d'un refus, autre but ---\n";
    c = pddl->validate({"(stack b c)"});
    check(c.steps_applied == 0 && c.unsatisfied == std::vector<std::string>{"(holding b)"} && !c.state.empty(),
          "refus détaillé : 0 étape appliquée, précondition fausse (holding b), état au moment de l'échec");
    c = pddl->validate(plan.steps);
    check(c.valid && c.cost == 4 && c.steps_applied == 4 &&
          std::find(c.state.begin(), c.state.end(), "(on a b)") != c.state.end(),
          "plan valide : coût 4, état final contient (on a b)");
    const Query sous_but{std::nullopt, std::vector<std::string>{"(on b c)"}};
    const auto p2 = pddl->solve(sous_but);
    check(p2.solved() && p2.steps.size() == 2 && pddl->validate(p2.steps, sous_but).valid &&
          !pddl->validate(p2.steps).valid,
          "autre but (on b c) : plan de 2 étapes, valide pour ce but, pas pour celui du problème");
    const auto p3 = pddl->solve(Query{std::nullopt, std::vector<std::string>{"(not (ontable a))"}});
    check(p3.solved() && p3.steps == std::vector<std::string>{"(pickup a)"}, "but négatif (not (ontable a)) : (pickup a)");
    check(pddl->validate({"(pickup a)"}, Query{std::nullopt, std::vector<std::string>{"((x"}}).error == "query",
          "but mal écrit : refus « query »");

    std::cout << "\n--- 1c. Faits statiques (routes) ---\n";
    std::ostringstream trace;
    Logger::getInstance().setJsonSink(&trace);
    auto travel = PddlPlanner::fromFiles(DIR + "travel-domain.pddl", DIR + "travel-problem.pddl");
    check(travel->solve().steps.size() == 2, "a → b → c : 2 déplacements");
    const Query route_ouverte{std::vector<std::string>{"(at a)", "(road a b)", "(road b c)", "(road a c)"},
                              std::nullopt};
    auto r1 = travel->solve(route_ouverte);
    check(r1.solved() && r1.steps == std::vector<std::string>{"(move a c)"} && r1.unpruned,
          "route a → c ouverte (fait statique rendu vrai) : relance sans élagage, 1 déplacement");
    auto c1 = travel->validate({"(move a c)"}, route_ouverte);
    check(c1.valid && c1.unpruned, "même cas pour la vérification d'un plan");
    Logger::getInstance().setJsonSink(nullptr);
    std::size_t loads = 0;
    for (auto p = trace.str().find("pddl_unpruned_load"); p != std::string::npos;
         p = trace.str().find("pddl_unpruned_load", p + 1)) ++loads;
    check(loads == 1, "problème rechargé sans élagage une seule fois (trace pddl_unpruned_load)");

    const Query route_fermee{std::vector<std::string>{"(at a)", "(road a b)"}, std::nullopt};
    auto r2 = travel->solve(route_fermee);
    check(r2.status == "unsolvable" && !r2.unpruned,
          "route b → c fermée (fait statique retiré) : pas de relance, problème sans solution");

    LoadOptions strict;
    strict.retry_without_pruning = false;
    auto travel_strict = PddlPlanner::fromFiles(DIR + "travel-domain.pddl", DIR + "travel-problem.pddl", strict);
    bool threw_ia = false;
    try { travel_strict->solve(route_ouverte); } catch (const std::invalid_argument&) { threw_ia = true; }
    check(threw_ia, "sans relance : solve lève std::invalid_argument");
    check(travel_strict->validate({"(move a c)"}, route_ouverte).error == "query",
          "sans relance : validate refuse la requête (« query ») — " +
          travel_strict->validate({"(move a c)"}, route_ouverte).message);

    LoadOptions full;
    full.prune_static_actions = false;
    auto travel_full = PddlPlanner::fromFiles(DIR + "travel-domain.pddl", DIR + "travel-problem.pddl", full);
    auto r3 = travel_full->solve(route_ouverte);
    check(r3.solved() && r3.steps.size() == 1 && !r3.unpruned, "chargé sans élagage : accepté directement");

    // Précondition négative sur un fait statique : lever un blocage présent
    // dans le problème est aussi refusé par S-Planner, puis relancé par gAgent.
    auto gate = PddlPlanner::fromFiles(DIR + "gate-domain.pddl", DIR + "gate-problem.pddl");
    check(gate->solve().status == "unsolvable", "passage a → b bloqué : sans solution");
    const Query leve{std::vector<std::string>{"(at a)", "(road a b)"}, std::nullopt};
    auto g1 = gate->solve(leve);
    check(g1.solved() && g1.steps == std::vector<std::string>{"(move a b)"} && g1.unpruned,
          "blocage levé (fait statique retiré, précondition négative) : relance, (move a b)");
    auto gate_strict = PddlPlanner::fromFiles(DIR + "gate-domain.pddl", DIR + "gate-problem.pddl", strict);
    const auto gc = gate_strict->validate({"(move a b)"}, leve);
    check(gc.error == "query" && gc.message.find("removes") != std::string::npos,
          "sans relance : refus « query » — " + gc.message);

    std::cout << "\n--- 1d. Analyse causale ---\n";
    const std::vector<std::string> detour = {"(look a)", "(move a b)", "(move b c)"};
    auto an = travel->analyze(detour);
    check(an.validation.valid && an.removableSteps() == std::vector<std::size_t>{0},
          "plan valide avec une étape inutile : (look a) repérée");
    const bool goal_link = std::any_of(an.links.begin(), an.links.end(), [](const auto& l) {
        return l.consumer == PddlPlanner::Analysis::GOAL && l.literal == "(at c)" && l.producer == 2; });
    check(goal_link, "lien causal : le but (at c) est produit par l'étape 3 (move b c)");
    check(!travel->analyze({"(move b c)"}).validation.valid && travel->analyze({"(move b c)"}).steps.empty(),
          "plan invalide : pas de liens, la vérification explique");

    std::cout << "\n--- 2. PddlPlanValidator ---\n";
    PddlPlanValidator v(pddl);
    check(v.name() == "pddl", "nom du validateur : pddl");
    check(v.validate(ProposedAction{"agent", "send", "{}"}).accepted, "autre outil : accepté sans examen");
    check(v.validate(exec({{"plan", plan.steps}})).accepted, "plan correct : accepté");
    auto d = v.validate(exec({{"plan", {"(stack b c)"}}}));
    check(!d.accepted && d.reason.find("unsatisfied precondition") != std::string::npos,
          "plan faux : refusé avec la raison — " + d.reason);
    check(v.validate(exec({{"plan", "(pickup b)\n(stack b c)\n(pickup a)\n(stack a b)"}})).accepted,
          "plan en texte, une action par ligne : accepté");
    check(!v.validate(exec(json::object())).accepted, "pas de plan : refusé");
    check(!v.validate(exec({{"plan", json::array()}})).accepted, "plan vide : refusé");
    check(!v.validate(exec({{"plan", {1, 2}}})).accepted, "plan qui n'est pas une liste de chaînes : refusé");

    PddlPlanValidator::Options strict_v;
    strict_v.reject_removable_steps = true;
    PddlPlanValidator v_travel(travel), v_travel_strict(travel, strict_v);
    check(v_travel.validate(exec({{"plan", detour}})).accepted, "étape inutile : acceptée par défaut");
    d = v_travel_strict.validate(exec({{"plan", detour}}));
    check(!d.accepted && d.reason.find("étape 1 (look a)") != std::string::npos,
          "reject_removable_steps : refusé — " + d.reason);
    PddlPlanValidator::Options g;
    g.current_goal = [] { return std::vector<std::string>{"(on b c)"}; };
    check(PddlPlanValidator(pddl, g).validate(exec({{"plan", {"(pickup b)", "(stack b c)"}}})).accepted,
          "validateur avec un autre but : accepte le plan court");

    PddlPlanValidator::Options o;
    o.current_state = [&] { return now; };
    PddlPlanValidator v_now(pddl, o);
    check(v_now.validate(exec({{"plan", {"(pickup a)", "(stack a b)"}}})).accepted,
          "validateur avec état courant : accepte le plan court");

    std::cout << "\n--- 3. Avec ToolRegistry ---\n";
    ToolRegistry reg;
    int executed = 0;
    ToolSpec spec;
    spec.name         = "execute_plan";
    spec.world_effect = true;
    spec.input_schema = R"({"type":"object","properties":{"plan":{"type":"array"}},"required":["plan"]})";
    reg.add(spec, [&](const std::string&) { ++executed; return ToolResult::success("true"); });
    reg.addValidator(std::make_shared<PddlPlanValidator>(pddl));
    addPlanTool(reg, pddl);

    auto r = reg.call("execute_plan", json{{"plan", {"(stack a b)"}}}.dump());
    check(!r.ok && r.rejected_by == "pddl" && executed == 0,
          "plan faux : refusé par pddl, rien d'exécuté — " + r.error);

    const ToolSpec* ps = reg.find("pddl_plan");
    check(ps && ps->long_running && !ps->world_effect, "outil pddl_plan : long, sans effet sur le monde");
    r = reg.call("pddl_plan", "{}");
    const json p = r.ok ? json::parse(r.content) : json();
    check(r.ok && p["status"] == "solved" && p["plan"].size() == 4, "pddl_plan rend un plan : " + r.content);
    r = reg.call("execute_plan", json{{"plan", p["plan"]}}.dump());
    check(r.ok && executed == 1, "le plan de pddl_plan passe le garde-fou et s'exécute");
    r = reg.call("pddl_plan", R"j({"goal":["(on b c)"]})j");
    check(r.ok && json::parse(r.content)["plan"].size() == 2, "pddl_plan avec un but donné par le LLM : " + r.content);
    r = reg.call("pddl_plan", R"j({"goal":"(on b c)"})j");
    check(!r.ok, "pddl_plan avec goal qui n'est pas une liste : refusé — " + r.error);

    std::cout << "\n--- 4. Plusieurs threads ---\n";
    std::atomic<int> good{0};
    std::vector<std::thread> ths;
    for (int t = 0; t < 4; ++t)
        ths.emplace_back([&] {
            for (int i = 0; i < 50; ++i) {
                if (pddl->validate(plan.steps).valid && !pddl->validate({"(stack b c)"}).valid) ++good;
            }
        });
    for (auto& t : ths) t.join();
    check(good == 200, "4 threads × 50 vérifications : résultats justes (" + std::to_string(good.load()) + "/200)");

    // Rechargement sans élagage déclenché par 4 threads à la fois, sur un
    // problème neuf : un seul rechargement (call_once), quatre réponses justes.
    std::ostringstream trace4;
    Logger::getInstance().setJsonSink(&trace4);
    auto fresh = PddlPlanner::fromFiles(DIR + "travel-domain.pddl", DIR + "travel-problem.pddl");
    std::atomic<int> ok4{0};
    std::vector<std::thread> th4;
    for (int t = 0; t < 4; ++t)
        th4.emplace_back([&] {
            const auto r = fresh->solve(route_ouverte);
            if (r.solved() && r.unpruned && r.steps == std::vector<std::string>{"(move a c)"}) ++ok4;
        });
    for (auto& t : th4) t.join();
    Logger::getInstance().setJsonSink(nullptr);
    std::size_t loads4 = 0;
    for (auto q = trace4.str().find("pddl_unpruned_load"); q != std::string::npos;
         q = trace4.str().find("pddl_unpruned_load", q + 1)) ++loads4;
    check(ok4 == 4 && loads4 == 1,
          "4 threads déclenchent le rechargement en même temps : 4 plans justes, un seul rechargement");

    std::cout << "\n=== " << g_ok << " OK, " << g_fail << " FAIL ===\n";
    return g_fail == 0 ? 0 : 1;
}
