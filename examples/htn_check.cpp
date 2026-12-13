/*
 * htn_check.cpp - Planification hiérarchique (HTN) avec gAgent (H-Planner)
 *
 * Premier contact avec gagent_hplanner :
 *   1. charger un domaine et un problème HDDL ;
 *   2. calculer un plan et lire sa hiérarchie ;
 *   3. vérifier un bon plan, puis des plans faux (et lire l'explication) ;
 *   4. exécuter le plan, constater une surprise, replanifier ce qui reste
 *      sans abandonner la hiérarchie.
 *
 *   htn_check [domaine.hddl probleme.hddl]
 *
 * Par défaut : examples/hddl/delivery-domain.hddl et delivery-problem.hddl.
 * Construit avec -DGAGENT_WITH_HPLANNER=ON.
 */

#include <gagent/planning/HtnPlanner.hpp>

#include <iostream>
#include <memory>
#include <string>
#include <vector>

using namespace gagent;

static void montrer(const std::string& titre, const std::vector<std::string>& actions,
                    const planning::HtnPlanner& htn)
{
    std::cout << "\n" << titre << " :";
    for (const auto& a : actions) std::cout << " " << a;
    const auto c = htn.verifyActions(actions);
    if (c.valid) std::cout << "\n  -> exécutable\n";
    else         std::cout << "\n  -> refusé (" << c.code << ") : " << c.message << "\n";
}

static void afficher(const std::vector<std::string>& v)
{
    for (const auto& x : v) std::cout << " " << x;
    std::cout << "\n";
}

int main(int argc, char** argv)
{
    const std::string dir = GAGENT_EXAMPLES_DIR "/hddl/";
    const std::string domaine  = argc >= 3 ? argv[1] : dir + "delivery-domain.hddl";
    const std::string probleme = argc >= 3 ? argv[2] : dir + "delivery-problem.hddl";

    // 1. Charger (une seule fois ; l'objet est ensuite immuable)
    std::shared_ptr<planning::HtnPlanner> htn;
    try {
        htn = planning::HtnPlanner::fromFiles(domaine, probleme);
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
    const auto st = htn->loadStats();
    std::cout << "Problème instancié : " << st.actions << " actions, " << st.compound_tasks
              << " tâches abstraites, " << st.methods << " méthodes\n";
    std::cout << "Tâches à réaliser :";
    afficher(htn->initialNetwork().tasks);

    // 2. Calculer un plan
    const auto r = htn->solve();
    if (!r.solved()) {
        std::cout << "Pas de plan (" << r.status << ")\n";
        return 1;
    }
    const planning::HtnPlan& plan = *r.plan;
    std::cout << "\nPlan calculé (" << r.status << ", coût " << r.cost << ") :";
    afficher(plan.steps());
    std::cout << "\nHiérarchie (format IPC) :\n" << plan.toIpc();

    // 3. Vérifier
    std::cout << "\nPlan et hiérarchie : " << (htn->verify(plan).valid ? "valides" : "invalides") << "\n";
    montrer("Actions du plan", plan.steps(), *htn);
    montrer("Charger avant d'arriver", {"(load box1 kitchen)", "(move hall kitchen)"}, *htn);
    montrer("Action inconnue", {"(move hall kitchen)", "(voler box1)"}, *htn);

    // 4. Exécuter, observer, replanifier
    const std::size_t k = 5;
    std::cout << "\nExécution des " << k << " premières actions ; état attendu :";
    afficher(htn->stateAfter(plan, k));
    const std::vector<std::string> observe = {"(robot-at lab)", "(parcel-at box1 office)",
                                              "(parcel-at box2 lab)"};
    std::cout << "État observé (le robot a été déplacé au labo) :";
    afficher(observe);
    std::cout << "Ce qui reste à faire :";
    afficher(htn->remaining(plan, k).tasks);

    const auto r2 = htn->replan(plan, k, observe);
    std::cout << "Nouveau plan (" << r2.status << ") :";
    if (r2.solved()) afficher(r2.plan->steps());
    else std::cout << "\n";
    return r2.solved() ? 0 : 1;
}
