/*
 * pddl_check.cpp — Vérifier et calculer des plans PDDL avec gAgent (S-Planner)
 *
 * Premier contact avec gagent_splanner, sans LLM ni Python :
 *   1. charger un domaine et un problème PDDL ;
 *   2. calculer un plan ;
 *   3. vérifier un bon plan, puis des plans faux (et lire l'explication) ;
 *   4. protéger un outil « execute_plan » par le garde-fou.
 *
 *   pddl_check [domaine.pddl probleme.pddl]
 *
 * Par défaut : examples/pddl/blocks-domain.pddl et blocks-problem.pddl.
 * Construit avec -DGAGENT_WITH_SPLANNER=ON.
 */

#include <gagent/planning/PddlPlanner.hpp>
#include <gagent/tools/ToolRegistry.hpp>

#include <iostream>
#include <memory>
#include <string>
#include <vector>

using namespace gagent;

static void montrer(const std::string& titre, const std::vector<std::string>& plan,
                    const planning::PddlPlanner& pddl)
{
    std::cout << "\n" << titre << " :";
    for (const auto& s : plan) std::cout << " " << s;
    const auto c = pddl.validate(plan);
    if (c.valid) std::cout << "\n  → valide\n";
    else         std::cout << "\n  → refusé (" << c.error << ") : " << c.message << "\n";
}

int main(int argc, char** argv)
{
    const std::string dir = GAGENT_EXAMPLES_DIR "/pddl/";
    const std::string domaine  = argc >= 3 ? argv[1] : dir + "blocks-domain.pddl";
    const std::string probleme = argc >= 3 ? argv[2] : dir + "blocks-problem.pddl";

    // 1. Charger (une seule fois ; l'objet est ensuite immuable)
    std::shared_ptr<planning::PddlPlanner> pddl;
    try {
        pddl = planning::PddlPlanner::fromFiles(domaine, probleme);
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
    std::cout << "Domaine « " << pddl->domainName() << " », problème « "
              << pddl->problemName() << " »\n";

    // 2. Calculer un plan
    const auto plan = pddl->solve();
    std::cout << "\nPlan calculé (" << plan.status << ", coût " << plan.cost << ") :";
    for (const auto& s : plan.steps) std::cout << " " << s;
    std::cout << "\n";

    // 3. Vérifier des plans
    montrer("Plan calculé", plan.steps, *pddl);
    montrer("Étapes dans le désordre", {"(stack b c)", "(pickup b)"}, *pddl);
    montrer("Action inconnue", {"(voler a)"}, *pddl);
    montrer("Plan incomplet", {"(pickup b)", "(stack b c)"}, *pddl);
    montrer("Autre écriture", {"pickup(b)", "stack(b, c)", "PICKUP(a)", "stack(a, b)"}, *pddl);

    // 4. Le garde-fou devant un outil qui agit sur le monde
    tools::ToolRegistry outils;
    tools::ToolSpec exec;
    exec.name         = "execute_plan";
    exec.description  = "Exécute un plan, une action PDDL par étape";
    exec.world_effect = true;
    exec.input_schema = R"({"type":"object","properties":{
        "plan":{"type":"array","items":{"type":"string"}}},"required":["plan"]})";
    outils.add(exec, [](const std::string& args) {
        std::cout << "  (exécution de " << args << ")\n";
        return tools::ToolResult::success("true");
    });
    outils.addValidator(std::make_shared<planning::PddlPlanValidator>(pddl));

    std::cout << "\nGarde-fou, plan faux :\n";
    auto r = outils.call("execute_plan", R"j({"plan":["(stack a b)"]})j");
    std::cout << "  ok=" << r.ok << " — " << r.error << "\n";

    std::cout << "Garde-fou, plan calculé :\n";
    std::string args = R"({"plan":[)";
    for (std::size_t i = 0; i < plan.steps.size(); ++i)
        args += (i ? "," : "") + std::string("\"") + plan.steps[i] + "\"";
    args += "]}";
    r = outils.call("execute_plan", args);
    std::cout << "  ok=" << r.ok << "\n";
    return 0;
}
