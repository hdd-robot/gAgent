/*
 * test_htn_planner.cpp - Planification hiérarchique HTN (gagent_hplanner)
 *
 * Construit seulement avec -DGAGENT_WITH_HPLANNER=ON. Domaine de livraison
 * (tests/data/hddl) : un robot dans le hall ; box1 va de la cuisine au
 * bureau, box2 du labo à la cuisine.
 *
 *   1. Chargement : statistiques ; erreur claire (fichier absent, type faux) ;
 *      depuis deux textes, même plan qu'en fichiers
 *   2. Calcul d'un plan et de sa hiérarchie ; problème insoluble ; limites
 *      (nœuds, annulation) ; algorithme inconnu
 *   3. Vérification : plan et hiérarchie, texte IPC, plan altéré ; suite
 *      d'actions seule (ordre faux, action inconnue, but non atteint)
 *   4. Requêtes : autre état et autres tâches ; fait ou tâche inconnus ;
 *      faits statiques ignorés sur demande
 *   5. Exécution : état attendu (stateAfter), ce qui reste (remaining),
 *      replanification après une surprise (replan)
 *   6. Plusieurs threads calculent en même temps sur le même HtnPlanner
 */

#include <gagent/planning/HtnPlanner.hpp>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace gagent::planning;

#ifndef GAGENT_SOURCE_DIR
#error "GAGENT_SOURCE_DIR doit être défini par CMake"
#endif

static int g_ok = 0, g_fail = 0;
static void check(bool cond, const std::string& label)
{
    std::cout << "  [" << (cond ? "OK  " : "FAIL") << "] " << label << "\n" << std::flush;
    cond ? g_ok++ : g_fail++;
}

static bool contains(const std::vector<std::string>& v, const std::string& x)
{
    return std::find(v.begin(), v.end(), x) != v.end();
}

static const std::string DIR = std::string(GAGENT_SOURCE_DIR) + "/tests/data/hddl/";

static std::string slurp(const std::string& path)
{
    std::ifstream in(path, std::ios::binary);
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

/** Dossiers temporaires laissés par fromStrings (H-Planner antérieur). */
static int leftovers()
{
    int n = 0;
    for (const auto& e : std::filesystem::directory_iterator(std::filesystem::temp_directory_path()))
        n += e.path().filename().string().rfind("gagent-hddl-", 0) == 0;
    return n;
}

int main()
{
    // -- 1. Chargement ------------------------------------------------------
    std::cout << "\n1. Chargement\n";
    auto htn = HtnPlanner::fromFiles(DIR + "delivery-domain.hddl", DIR + "delivery-problem.hddl");
    const auto st = htn->loadStats();
    check(st.actions > 0 && st.methods > 0 && st.compound_tasks > 0 && htn->totallyOrdered(),
          "domaine chargé et instancié (" + std::to_string(st.actions) + " actions, " +
              std::to_string(st.methods) + " méthodes), ordre total");
    check(htn->initialNetwork().tasks ==
              std::vector<std::string>{"(deliver box1 office)", "(deliver box2 kitchen)"},
          "réseau de départ : les deux livraisons, dans l'ordre");
    check(contains(htn->initialState(), "(robot-at hall)") &&
              !contains(htn->initialState(), "(connected hall kitchen)"),
          "état de départ : faits qui changent, sans les faits statiques");

    bool err = false;
    std::string msg;
    try {
        HtnPlanner::fromFiles(DIR + "delivery-domain.hddl", DIR + "absent.hddl");
    } catch (const std::runtime_error& e) { err = true; msg = e.what(); }
    check(err && msg.rfind("HDDL : ", 0) == 0, "fichier absent : std::runtime_error 'HDDL : ...'");

    err = false;
    try {
        HtnPlanner::fromFiles(DIR + "delivery-domain.hddl", DIR + "bad-problem.hddl");
    } catch (const std::runtime_error& e) { err = true; msg = e.what(); }
    check(err && msg.find("analysis.type-mismatch") != std::string::npos &&
              msg.find("bad-problem.hddl:4") != std::string::npos,
          "erreur de type : code et position dans le fichier");

    const int before = leftovers();
    std::shared_ptr<HtnPlanner> text;
    {
        // Les textes sont détruits avant le calcul : la tâche n'en garde rien.
        std::string d = slurp(DIR + "delivery-domain.hddl"), p = slurp(DIR + "delivery-problem.hddl");
        text = HtnPlanner::fromStrings(d, p);
    }
    const auto a = htn->solve(), b = text->solve();
    check(a.solved() && b.solved() && a.plan->toIpc() == b.plan->toIpc() &&
              text->initialState() == htn->initialState(),
          "depuis deux textes : même état, même plan et même hiérarchie qu'en fichiers");
    err = false;
    try {
        HtnPlanner::fromStrings(slurp(DIR + "delivery-domain.hddl"), slurp(DIR + "bad-problem.hddl"));
    } catch (const std::runtime_error& e) { err = true; msg = e.what(); }
    check(err && msg.rfind("HDDL : ", 0) == 0 && msg.find("analysis.type-mismatch") != std::string::npos &&
              msg.find("problem") != std::string::npos,
          "texte invalide : même erreur, la source s'appelle problem");
    err = false;
    try { HtnPlanner::fromStrings("", ""); } catch (const std::runtime_error&) { err = true; }
    check(err && leftovers() == before, "textes vides : erreur ; aucun fichier temporaire ne reste");

    // -- 2. Calcul -----------------------------------------------------------
    std::cout << "\n2. Calcul d'un plan\n";
    const auto r = htn->solve();
    check(r.solved() && r.plan && r.plan->actions.size() == 11 && r.cost == 11,
          "plan trouvé : 11 actions, coût 11");
    if (!r.solved()) {
        std::cout << "\n=== arrêt : pas de plan ===\n";
        return 1;
    }
    const HtnPlan& plan = *r.plan;
    check(plan.steps().front() == "(move hall kitchen)" && plan.steps()[1] == "(load box1 kitchen)" &&
              plan.steps().back() == "(unload box2 kitchen)",
          "actions écrites '(move hall kitchen)', dans l'ordre d'exécution");
    check(plan.roots.size() == 2 && !plan.decompositions.empty(),
          "hiérarchie : deux racines, et leurs décompositions");
    bool racine = false;
    for (const auto& d : plan.decompositions)
        if (d.id == plan.roots[0])
            racine = d.text() == "(deliver box1 office)" && d.method == "m-deliver" &&
                     d.children.size() == 4;
    check(racine, "racine 1 : (deliver box1 office) décomposée par m-deliver en 4 sous-tâches");
    check(plan.toIpc().find("==>") != std::string::npos &&
              plan.toIpc().find("deliver box1 office -> m-deliver") != std::string::npos,
          "toIpc : format des pistes HTN de l'IPC");

    auto locked = HtnPlanner::fromFiles(DIR + "delivery-domain.hddl", DIR + "locked-problem.hddl");
    check(locked->solve().status == "unsolvable", "aucune porte ne sort du hall : unsolvable");

    HtnPlanner::SolveOptions peu;
    peu.node_limit = 1;
    const auto rl = htn->solve({}, peu);
    check(rl.status == "limit-reached" && rl.stop == "nodes" && !rl.plan,
          "limite d'un nœud : limit-reached (nodes), sans plan");

    HtnPlanner::SolveOptions annule;
    HtnCancel token;
    token.cancel();
    annule.cancel = token;
    const auto rc = htn->solve({}, annule);
    check(rc.status == "cancelled" && rc.stop == "cancelled", "annulé avant de commencer : cancelled");

    HtnPlanner::SolveOptions astar;
    astar.algorithm = "astar";
    astar.heuristic = "tdg-c";
    const auto ra = htn->solve({}, astar);
    check(ra.solved() && ra.cost <= r.cost, "A* et tdg-c : plan trouvé, pas plus cher");

    err = false;
    HtnPlanner::SolveOptions inconnu;
    inconnu.algorithm = "magie";
    try { htn->solve({}, inconnu); } catch (const std::invalid_argument& e) { err = true; msg = e.what(); }
    check(err && msg.rfind("HTN : ", 0) == 0, "algorithme inconnu : std::invalid_argument");
    check(contains(HtnPlanner::algorithms(), "gbfs") && contains(HtnPlanner::heuristics(), "tdg-m"),
          "algorithms() et heuristics() listent les noms");

    // -- 3. Vérification -----------------------------------------------------
    std::cout << "\n3. Vérification\n";
    check(htn->verify(plan).valid, "le plan calculé et sa hiérarchie sont valides");
    check(htn->verifyText(plan.toIpc()).valid, "le même plan relu depuis le texte IPC est valide");

    HtnPlan altere = plan;
    std::swap(altere.actions[0].name, altere.actions[1].name);
    std::swap(altere.actions[0].arguments, altere.actions[1].arguments);
    const auto ca = htn->verify(altere);
    check(!ca.valid && ca.code.rfind("verify.", 0) == 0 && !ca.message.empty(),
          "deux actions échangées : refusé (" + ca.code + ")");

    HtnPlan methode = plan;
    for (auto& d : methode.decompositions)
        if (d.method == "m-here") { d.method = "m-step"; break; }
    check(!htn->verify(methode).valid, "méthode fausse dans la hiérarchie : refusé");

    check(!htn->verifyText("pas un plan").valid && htn->verifyText("pas un plan").code == "plan.unreadable",
          "texte illisible : plan.unreadable");

    check(htn->verifyActions(plan.steps()).valid,
          "verifyActions : les actions du plan s'exécutent et atteignent le but");
    const auto c1 = htn->verifyActions({"(load box1 kitchen)", "(move hall kitchen)"});
    check(!c1.valid && !c1.message.empty(), "verifyActions : charger avant d'arriver, refusé");
    const auto c2 = htn->verifyActions({"(move hall kitchen)", "(voler box1)"});
    check(!c2.valid && c2.code == "unknown-action" && c2.message.find("step 1") != std::string::npos,
          "verifyActions : action inconnue, à l'étape 1");
    const auto c3 = htn->verifyActions({"(move hall kitchen)", "(load box1 kitchen)"});
    check(!c3.valid, "verifyActions : exécutable mais but non atteint, refusé");
    check(htn->verifyActions({"move hall kitchen", "(LOAD box1 kitchen)", "(move kitchen hall)",
                              "(move hall office)", "(unload box1 office)", "(move office hall)",
                              "(move hall lab)", "(load box2 lab)", "(move lab hall)",
                              "(move hall kitchen)", "(unload box2 kitchen)"}).valid,
          "verifyActions : 'move hall kitchen' sans parenthèses, casse indifférente");

    // -- 4. Requêtes ---------------------------------------------------------
    std::cout << "\n4. Autre état, autres tâches\n";
    HtnQuery q;
    // Le but du problème (box1 au bureau, box2 dans la cuisine) vaut pour
    // toute requête : box2 est déjà dans la cuisine.
    q.state   = {"(robot-at office)", "(parcel-at box1 kitchen)", "(parcel-at box2 kitchen)"};
    q.network = HtnNetwork::sequence({"(deliver box1 office)"});
    const auto rq = htn->solve(q);
    check(rq.solved() && rq.plan->steps() ==
                             std::vector<std::string>{"(move office hall)", "(move hall kitchen)",
                                                      "(load box1 kitchen)", "(move kitchen hall)",
                                                      "(move hall office)", "(unload box1 office)"},
          "robot au bureau, seulement box1 à livrer : 6 actions");
    if (!rq.solved()) {
        std::cout << "\n=== arrêt : pas de plan pour la requête ===\n";
        return 1;
    }
    check(htn->verify(*rq.plan, q).valid, "ce plan est valide depuis la même requête");
    HtnQuery qb = q;
    qb.state = {"(robot-at office)", "(parcel-at box1 kitchen)", "(parcel-at box2 lab)"};
    check(htn->solve(qb).status == "unsolvable",
          "box2 encore au labo : le but du problème ne peut pas être atteint, unsolvable");
    check(!htn->verify(*rq.plan).valid, "mais pas depuis le départ du problème");

    err = false;
    HtnQuery qf;
    qf.state = {"(robot-at garage)"};
    try { htn->solve(qf); } catch (const std::invalid_argument& e) { err = true; msg = e.what(); }
    check(err && msg.find("robot-at garage") != std::string::npos, "fait inconnu : std::invalid_argument");

    err = false;
    HtnQuery qh;
    qh.state = {"(robot-at hall)", "(parcel-at box1 lab)"};
    try { htn->solve(qh); } catch (const std::invalid_argument& e) { err = true; msg = e.what(); }
    check(err && msg.find("parcel-at box1 lab") != std::string::npos,
          "fait qu'aucune méthode n'atteint dans ce problème (box1 au labo) : inconnu");

    HtnQuery qs = q;
    qs.state->push_back("(connected hall office)");
    err = false;
    try { htn->solve(qs); } catch (const std::invalid_argument&) { err = true; }
    check(err, "fait statique dans l'état : refusé par défaut");
    qs.ignore_unknown_facts = true;
    check(htn->solve(qs).solved(), "ignore_unknown_facts : le fait statique est ignoré");

    err = false;
    HtnQuery qt;
    qt.network = HtnNetwork::sequence({"(deliver box9 hall)"});
    try { htn->solve(qt); } catch (const std::invalid_argument& e) { err = true; msg = e.what(); }
    check(err && msg.find("box9") != std::string::npos, "tâche inconnue : std::invalid_argument");

    HtnQuery qpo;
    qpo.network = HtnNetwork{{"(deliver box1 office)", "(deliver box2 kitchen)"}, {}};
    const auto rpo = htn->solve(qpo);
    check(rpo.solved() && htn->verify(*rpo.plan, qpo).valid,
          "deux livraisons sans ordre imposé : plan trouvé et valide");

    // -- 5. Exécution et replanification ------------------------------------
    std::cout << "\n5. Exécuter, observer, replanifier\n";
    const auto s5 = htn->stateAfter(plan, 5);
    check(contains(s5, "(parcel-at box1 office)") && contains(s5, "(robot-at office)") &&
              contains(s5, "(parcel-at box2 lab)"),
          "après 5 actions : box1 au bureau, robot au bureau, box2 au labo");
    check(htn->stateAfter(*rq.plan, 2, q) ==
              std::vector<std::string>{"(robot-at kitchen)", "(parcel-at box1 kitchen)",
                                       "(parcel-at box2 kitchen)"},
          "stateAfter depuis un autre état");

    const auto rest5 = htn->remaining(plan, 5);
    check(rest5.tasks == std::vector<std::string>{"(deliver box2 kitchen)"},
          "reste après 5 actions : (deliver box2 kitchen), entière");
    const auto rest2 = htn->remaining(plan, 2);
    check(rest2.tasks.size() >= 3 && contains(rest2.tasks, "(deliver box2 kitchen)") &&
              contains(rest2.tasks, "(unload box1 office)"),
          "reste après 2 actions : la fin de la première livraison, puis la seconde");

    // Surprise : après la première livraison, le robot a été déplacé au labo.
    std::vector<std::string> observe = {"(robot-at lab)", "(parcel-at box1 office)",
                                        "(parcel-at box2 lab)"};
    check(observe != s5, "l'état observé diffère de l'état attendu");
    const auto rr = htn->replan(plan, 5, observe);
    check(rr.solved() && rr.plan->steps() ==
                             std::vector<std::string>{"(load box2 lab)", "(move lab hall)",
                                                      "(move hall kitchen)", "(unload box2 kitchen)"},
          "replanification : robot déjà au labo, 4 actions au lieu de 6");
    HtnQuery suite;
    suite.state   = observe;
    suite.network = rest5;
    check(htn->verify(*rr.plan, suite).valid, "le nouveau plan est valide depuis l'état observé");
    check(rr.plan->roots.size() == 1 &&
              std::any_of(rr.plan->decompositions.begin(), rr.plan->decompositions.end(),
                          [&](const HtnPlan::Decomposition& d) {
                              return d.id == rr.plan->roots[0] && d.text() == "(deliver box2 kitchen)";
                          }),
          "la hiérarchie est gardée : la racine reste (deliver box2 kitchen)");

    // Autre surprise : quelqu'un a déjà apporté box2 dans la cuisine.
    const auto rd = htn->replan(plan, 5, {"(robot-at office)", "(parcel-at box1 office)",
                                          "(parcel-at box2 kitchen)"});
    bool deja = false;
    if (rd.solved())
        for (const auto& d : rd.plan->decompositions)
            deja = deja || (d.text() == "(deliver box2 kitchen)" && d.method == "m-delivered");
    check(rd.solved() && rd.plan->actions.empty() && deja,
          "box2 déjà livré : plan vide, la méthode m-delivered est choisie");

    err = false;
    try { htn->remaining(altere, 1); } catch (const std::invalid_argument&) { err = true; }
    check(err, "remaining d'un plan invalide : std::invalid_argument");

    // -- 6. Threads ----------------------------------------------------------
    std::cout << "\n6. Plusieurs threads\n";
    std::atomic<int> justes{0};
    std::vector<std::thread> th;
    for (int t = 0; t < 8; ++t)
        th.emplace_back([&] {
            for (int i = 0; i < 20; ++i) {
                const auto x = htn->solve();
                const auto y = htn->replan(plan, 5, observe);
                if (x.solved() && x.plan->steps() == plan.steps() && y.solved() &&
                    htn->verify(*x.plan).valid)
                    ++justes;
            }
        });
    for (auto& t : th) t.join();
    check(justes == 160, "8 threads x 20 calculs, vérifications et replanifications : tous justes");

    std::cout << "\n=== " << g_ok << " OK, " << g_fail << " FAIL ===\n";
    return g_fail == 0 ? 0 : 1;
}
