/*
 * test_epistemic_planner.cpp - Planification épistémique (gagent_eplanner)
 *
 * Construit seulement avec -DGAGENT_WITH_EPLANNER=ON. Domaine de la réunion
 * (tests/data/epddl) : alice sait que la réunion a lieu en salle A ; bob,
 * carol et dave ne le savent pas. But : bob et carol le savent, dave ne
 * sait toujours pas si c'est en salle A.
 *
 *   1. Chargement : agents, actions, but ; depuis des textes ; erreurs
 *      claires (bibliothèque introuvable, syntaxe)
 *   2. Calcul : messages privés plutôt qu'une annonce publique ; but
 *      impossible ; limites, annulation ; algorithme inconnu
 *   3. Vérification : plan valide ; annonce publique refusée (dave
 *      saurait) ; étape non applicable ; écriture EPDDL '(tell alice bob)'
 *   4. Autre but (bob sait que carol sait), autre état de départ
 *   5. En ligne : holds, actions applicables, apply, événements, progress,
 *      égalité des états
 *   6. Plusieurs threads sur le même EpistemicPlanner
 */

#include <gagent/planning/EpistemicPlanner.hpp>

#include <algorithm>
#include <atomic>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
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

static std::string lire(const std::string& path)
{
    std::ifstream f(path);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static const std::string DIR = std::string(GAGENT_SOURCE_DIR) + "/tests/data/epddl/";

int main()
{
    EpistemicLoadOptions lo;
    lo.library_dirs = {DIR};

    // -- 1. Chargement ------------------------------------------------------
    std::cout << "\n1. Chargement\n";
    auto ep = EpistemicPlanner::fromFiles({DIR + "meeting-domain.epddl", DIR + "meeting-problem.epddl"}, lo);
    check(ep->agents() == std::vector<std::string>{"alice", "bob", "carol", "dave"},
          "quatre agents : alice, bob, carol, dave");
    check(contains(ep->actions(), "tell_alice_bob") && contains(ep->actions(), "announce_alice"),
          "actions instanciées : tell_alice_bob, announce_alice...");
    check(ep->goal().find("Kw. dave") != std::string::npos, "but lu : " + ep->goal());

    auto ep2 = EpistemicPlanner::fromSources(
        {{"messages.epddl", lire(DIR + "messages.epddl")},
         {"meeting-domain.epddl", lire(DIR + "meeting-domain.epddl")},
         {"meeting-problem.epddl", lire(DIR + "meeting-problem.epddl")}});
    check(ep2->solve().plan == ep->solve().plan, "depuis des textes : le même plan");

    bool err = false;
    std::string msg;
    try {
        EpistemicPlanner::fromFiles({DIR + "meeting-domain.epddl", DIR + "meeting-problem.epddl"});
    } catch (const std::runtime_error& e) { err = true; msg = e.what(); }
    check(err && msg.rfind("EPDDL : ", 0) == 0 && msg.find("messages") != std::string::npos,
          "bibliothèque 'messages' introuvable (sans library_dirs) : erreur claire");

    err = false;
    try {
        EpistemicPlanner::fromFiles({DIR + "meeting-domain.epddl", DIR + "bad-problem.epddl"}, lo);
    } catch (const std::runtime_error& e) { err = true; msg = e.what(); }
    check(err && msg.find("bad-problem.epddl:") != std::string::npos,
          "erreur de syntaxe : fichier et ligne dans le message");

    // -- 2. Calcul ----------------------------------------------------------
    std::cout << "\n2. Calcul d'un plan\n";
    const auto r = ep->solve();
    check(r.solved() && r.plan == std::vector<std::string>{"tell_alice_bob", "tell_alice_carol"},
          "plan : tell_alice_bob, tell_alice_carol (messages privés)");
    check(!contains(r.plan, "announce_alice"), "pas d'annonce publique : dave l'entendrait");

    EpistemicQuery faux;
    faux.goal = "(not (room-a))";
    check(ep->solve(faux).status == "unsolvable",
          "but impossible (aucune action ne change la salle) : unsolvable");

    // Croyances incohérentes : bob, qui croyait que carol ne savait rien,
    // reçoit d'elle le message ; il n'a plus aucun monde possible et
    // « croit » tout, y compris une chose fausse.
    EpistemicQuery incoherent;
    incoherent.goal = "([bob] (not (room-a)))";
    const auto ri = ep->solve(incoherent);
    bool tout = false;
    if (ri.solved()) {
        auto si = ep->initialState();
        for (const auto& a : ri.plan) si = ep->apply(si, a);
        tout = ep->holds(si, "([bob] (room-a))") && ep->holds(si, "([bob] (not (room-a)))");
    }
    check(ri.solved() && tout, "croyances incohérentes : bob croit une chose et son contraire");
    incoherent.goal = "(and ([bob] (not (room-a))) (<bob> (room-a)))";
    check(ep->solve(incoherent).status == "unsolvable",
          "en exigeant des croyances cohérentes (<bob> ...) : unsolvable");

    EpistemicPlanner::SolveOptions un;
    un.node_limit = 1;
    const auto rl = ep->solve({}, un);
    check(rl.status == "limit-reached" && rl.stop == "nodes", "limite d'un nœud : limit-reached (nodes)");

    EpistemicPlanner::SolveOptions annule;
    EpistemicCancel token;
    token.cancel();
    annule.cancel = token;
    check(ep->solve({}, annule).status == "cancelled", "annulé avant de commencer : cancelled");

    EpistemicPlanner::SolveOptions bfs;
    bfs.algorithm = EpistemicPlanner::algorithms().back();
    check(ep->solve({}, bfs).solved(), "autre algorithme (" + bfs.algorithm + ") : résolu");

    err = false;
    EpistemicPlanner::SolveOptions inconnu;
    inconnu.algorithm = "magie";
    try { ep->solve({}, inconnu); } catch (const std::invalid_argument& e) { err = true; msg = e.what(); }
    check(err && msg.rfind("EPDDL : ", 0) == 0, "algorithme inconnu : std::invalid_argument");
    check(contains(EpistemicPlanner::algorithms(), "gbfs") &&
              contains(EpistemicPlanner::heuristics(), "goal-count"),
          "algorithms() et heuristics() listent les noms");

    // -- 3. Vérification ----------------------------------------------------
    std::cout << "\n3. Vérification\n";
    check(ep->validate(r.plan).valid, "le plan calculé est valide");
    const auto ca = ep->validate({"announce_alice"});
    check(!ca.valid && ca.failed_step == -1 && !ca.false_subgoals.empty() &&
              ca.false_subgoals.front().find("dave") != std::string::npos,
          "annonce publique : toutes les étapes s'appliquent, mais dave saurait (" +
              (ca.false_subgoals.empty() ? std::string("?") : ca.false_subgoals.front()) + ")");
    const auto cb = ep->validate({"tell_bob_carol"});
    check(!cb.valid && cb.failed_step == 0 && !cb.explanation.empty(),
          "bob ne sait rien : tell_bob_carol non applicable à l'étape 0");
    check(ep->validate({"(tell alice bob)", "(tell alice carol)"}).valid,
          "écriture EPDDL '(tell alice bob)' acceptée");
    err = false;
    try { ep->validate({"voler_alice"}); } catch (const std::invalid_argument&) { err = true; }
    check(err, "action inconnue : std::invalid_argument");

    // -- 4. Autre but, autre état --------------------------------------------
    std::cout << "\n4. Autre but, autre état\n";
    EpistemicQuery q;
    q.goal = "(and ([bob] ([carol] (room-a))) (not ([Kw. dave] (room-a))))";
    const auto rq = ep->solve(q);
    check(rq.solved() && rq.plan.size() == 2 && !contains(rq.plan, "announce_alice") &&
              ep->validate(rq.plan, q).valid,
          "bob sait que carol sait, dave ignore : deux messages privés (" +
              (rq.plan.size() == 2 ? rq.plan[0] + ", " + rq.plan[1] : std::string("?")) + ")");
    check(!ep->validate({"tell_alice_bob"}, q).valid && ep->validate({"tell_alice_bob"}).valid == false,
          "un seul message ne suffit pas, ni pour ce but ni pour celui du problème");
    EpistemicQuery qa;
    qa.goal = "([bob] ([carol] (room-a)))";
    const auto ra = ep->solve(qa);
    check(ra.solved() && ra.plan == std::vector<std::string>{"announce_alice"},
          "sans la contrainte sur dave : une annonce publique suffit");

    err = false;
    EpistemicQuery qf;
    qf.goal = "([bob] (salle-z))";
    try { ep->solve(qf); } catch (const std::invalid_argument& e) { err = true; msg = e.what(); }
    check(err, "formule sur un prédicat inconnu : std::invalid_argument");

    const auto s1 = ep->state("(:and (room-a) ([C. All] ([Kw. alice] (room-a))) "
                              "([C. All] ([Kw. bob] (room-a))))");
    check(s1 == ep->state("(:init (:and (room-a) ([C. All] ([Kw. alice] (room-a))) "
                          "([C. All] ([Kw. bob] (room-a)))))"),
          "état écrit avec ou sans (:init ...)");
    EpistemicQuery qs;
    qs.state = s1;
    const auto rs = ep->solve(qs);
    check(rs.solved() && rs.plan.size() == 1, "bob sait déjà : il reste un seul message (" +
                                                  (rs.plan.empty() ? std::string("?") : rs.plan[0]) + ")");

    // -- 5. En ligne --------------------------------------------------------
    std::cout << "\n5. En ligne\n";
    const auto s0 = ep->initialState();
    check(ep->holds(s0, "([alice] (room-a))") && !ep->holds(s0, "([Kw. bob] (room-a))"),
          "au départ : alice sait, bob ne sait pas");
    const auto app = ep->applicableActions(s0);
    check(contains(app, "tell_alice_bob") && contains(app, "announce_alice") &&
              !contains(app, "tell_bob_carol"),
          "actions applicables : celles d'alice seulement");

    const auto s2 = ep->apply(s0, "tell_alice_bob");
    check(ep->holds(s2, "([bob] (room-a))") && !ep->holds(s2, "([Kw. dave] (room-a))"),
          "après tell_alice_bob : bob sait, dave ne sait pas");
    check(ep->holds(s2, "(not ([carol] ([bob] (room-a))))"),
          "carol n'a rien remarqué : elle ne sait pas que bob sait");
    check(!ep->satisfiesGoal(s2) && ep->satisfiesGoal(ep->apply(s2, "tell_alice_carol")),
          "le but est atteint après le second message seulement");

    err = false;
    try { ep->apply(s0, "tell_bob_carol"); } catch (const std::invalid_argument&) { err = true; }
    check(err, "appliquer une action non applicable : std::invalid_argument");

    check(ep->events("tell_alice_bob") == std::vector<std::string>{"e-tell_alice", "nil"},
          "événements de tell_alice_bob : e-tell_alice, nil");
    const auto sb = ep->progress(s0, "tell_alice_bob", "e-tell", "bob");
    check(ep->holds(sb, "([bob] (room-a))") && sb == ep->progress(s0, "tell_alice_bob", "e-tell_alice", "bob"),
          "progress : bob a vu passer le message, il sait (nom du domaine ou nom instancié)");
    err = false;
    try { ep->progress(s0, "tell_alice_bob", "e-rien", "bob"); } catch (const std::invalid_argument&) { err = true; }
    check(err, "progress avec un événement inconnu : std::invalid_argument");

    check(s0 == ep->initialState() && s0.hash() == ep->initialState().hash() && s0 != s2,
          "égalité des états (bisimulation) et hash");
    check(s0.worlds() >= 2 && !ep->describe(s0).empty(), "état lisible : plusieurs mondes possibles");

    err = false;
    EpistemicQuery autre;
    autre.state = ep2->initialState();
    try { ep->solve(autre); } catch (const std::invalid_argument&) { err = true; }
    check(err, "état d'un autre planificateur : std::invalid_argument");

    // -- 6. Threads ---------------------------------------------------------
    std::cout << "\n6. Plusieurs threads\n";
    std::atomic<int> justes{0};
    std::vector<std::thread> th;
    for (int t = 0; t < 8; ++t)
        th.emplace_back([&] {
            for (int i = 0; i < 20; ++i) {
                const auto x = ep->solve();
                const auto y = ep->solve(q);
                const auto s = ep->apply(ep->initialState(), "tell_alice_bob");
                if (x.plan == r.plan && y.plan == rq.plan && ep->validate(x.plan).valid &&
                    ep->holds(s, "([bob] (room-a))"))
                    ++justes;
            }
        });
    for (auto& t : th) t.join();
    check(justes == 160, "8 threads x 20 calculs, vérifications et mises à jour : tous justes");

    std::cout << "\n=== " << g_ok << " OK, " << g_fail << " FAIL ===\n";
    return g_fail == 0 ? 0 : 1;
}
