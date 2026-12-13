/*
 * epistemic_check.cpp - Planification épistémique avec gAgent (E-Planner)
 *
 * Premier contact avec gagent_eplanner. alice sait que la réunion a lieu en
 * salle A ; bob et carol doivent l'apprendre, dave ne doit pas le savoir.
 *   1. charger le domaine, le problème et la bibliothèque de types d'actions ;
 *   2. calculer un plan : des messages privés, pas une annonce publique ;
 *   3. vérifier des plans faux (et lire l'explication) ;
 *   4. suivre pas à pas ce que sait chaque agent ;
 *   5. viser un autre but : bob sait que carol sait, dave ne sait toujours pas.
 *
 *   epistemic_check [domaine.epddl probleme.epddl répertoire-des-bibliothèques]
 *
 * Par défaut : examples/epddl/meeting-domain.epddl, meeting-problem.epddl et
 * la bibliothèque examples/epddl/messages.epddl.
 * Construit avec -DGAGENT_WITH_EPLANNER=ON.
 */

#include <gagent/planning/EpistemicPlanner.hpp>

#include <iostream>
#include <memory>
#include <string>
#include <vector>

using namespace gagent;

static void afficher(const std::vector<std::string>& v)
{
    for (const auto& x : v) std::cout << " " << x;
    std::cout << "\n";
}

static void montrer(const std::string& titre, const std::vector<std::string>& plan,
                    const planning::EpistemicPlanner& ep)
{
    std::cout << "\n" << titre << " :";
    afficher(plan);
    const auto c = ep.validate(plan);
    if (c.valid) std::cout << "  -> valide\n";
    else         std::cout << "  -> refusé : " << c.explanation << "\n";
}

int main(int argc, char** argv)
{
    const std::string dir = GAGENT_EXAMPLES_DIR "/epddl/";
    const std::string domaine  = argc >= 4 ? argv[1] : dir + "meeting-domain.epddl";
    const std::string probleme = argc >= 4 ? argv[2] : dir + "meeting-problem.epddl";
    planning::EpistemicLoadOptions lo;
    lo.library_dirs = {argc >= 4 ? argv[3] : dir};

    // 1. Charger (une seule fois ; l'objet est ensuite immuable)
    std::shared_ptr<planning::EpistemicPlanner> ep;
    try {
        ep = planning::EpistemicPlanner::fromFiles({domaine, probleme}, lo);
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
    std::cout << "Agents :";
    afficher(ep->agents());
    std::cout << "But : " << ep->goal() << "\n";

    // 2. Calculer un plan
    const auto r = ep->solve();
    std::cout << "\nPlan calculé (" << r.status << ") :";
    afficher(r.plan);

    // 3. Vérifier des plans
    montrer("Annonce publique", {"announce_alice"}, *ep);
    montrer("bob parle avant de savoir", {"tell_bob_carol"}, *ep);

    // 4. Ce que sait chaque agent, message après message
    auto s = ep->initialState();
    const std::vector<std::string> qui = {"bob", "carol", "dave"};
    for (const auto& action : r.plan) {
        s = ep->apply(s, action);
        std::cout << "\nAprès " << action << " :";
        for (const auto& a : qui)
            std::cout << " " << a << (ep->holds(s, "([" + a + "] (room-a))") ? " sait" : " ne sait pas");
        std::cout << " ; carol sait que bob sait : "
                  << (ep->holds(s, "([carol] ([bob] (room-a)))") ? "oui" : "non");
    }
    std::cout << "\nBut atteint : " << (ep->satisfiesGoal(s) ? "oui" : "non") << "\n";

    // 5. Un autre but
    planning::EpistemicQuery q;
    q.goal = "(and ([bob] ([carol] (room-a))) (not ([Kw. dave] (room-a))))";
    const auto r2 = ep->solve(q);
    std::cout << "\nBut " << *q.goal << " (" << r2.status << ") :";
    afficher(r2.plan);
    return r.solved() && r2.solved() ? 0 : 1;
}
