/*
 * HtnPlanner.hpp - Planification hiérarchique (HTN) pour les agents gAgent
 *
 * Module optionnel (option CMake GAGENT_WITH_HPLANNER, bibliothèque
 * gagent_hplanner) ; il s'appuie sur le planificateur H-Planner. Cet en-tête
 * est en C++17 et n'expose aucun type de H-Planner (lui-même en C++20) :
 * seul gAgent est nécessaire pour l'utiliser.
 *
 * Un domaine et un problème HDDL : des actions (tâches primitives), des
 * tâches abstraites et des méthodes qui les décomposent. Un agent :
 *   - calcule un plan pour des tâches abstraites ('(deliver box1 room2)') ;
 *   - vérifie un plan et sa hiérarchie, ou seulement qu'une suite
 *     d'actions s'exécute ;
 *   - exécute le plan action par action ; si le monde observé diffère de
 *     l'état attendu (stateAfter), il replanifie ce qui reste (remaining,
 *     replan) sans abandonner la hiérarchie : une tâche abstraite non
 *     commencée garde toutes ses méthodes.
 *
 * -- Usage ------------------------------------------------------------------
 *
 *  auto htn = planning::HtnPlanner::fromFiles("domaine.hddl", "probleme.hddl");
 *  // ou, pour un problème fabriqué en mémoire : HtnPlanner::fromStrings(domaine, probleme)
 *  auto r   = htn->solve();                        // tâches et état du problème
 *  if (r.solved())
 *      for (const auto& a : r.plan->steps()) std::cout << a << "\n";  // '(pick box1 hall)'
 *
 *  // Autre état, autres tâches :
 *  planning::HtnQuery q;
 *  q.state   = {"(at office)", "(in box1 hall)"};
 *  q.network = planning::HtnNetwork::sequence({"(deliver box1 kitchen)"});
 *  r = htn->solve(q);
 *
 *  // k actions exécutées, puis une surprise : replanifier le reste.
 *  auto r2 = htn->replan(*r.plan, k, etat_observe, q);
 *
 * Faits et tâches s'écrivent '(at hall)' ou 'at hall' (casse indifférente).
 * Un état liste les faits vrais ; les autres sont faux. Les faits statiques
 * (d'un prédicat qu'aucune action ne modifie, par exemple '(door a b)') sont
 * fixés par le problème et ne font pas partie d'un état : voir
 * HtnQuery::ignore_unknown_facts.
 *
 * But d'état : le but écrit dans le problème (:goal), s'il y en a un, vaut
 * pour toute requête ; un plan n'est solution que s'il réalise les tâches
 * ET atteint ce but. Pour un agent qui change souvent de tâches, préférer
 * un problème sans :goal (les tâches suffisent en HTN).
 *
 * Espace couvert par le problème : H-Planner n'instancie que les faits,
 * actions, tâches et méthodes atteignables depuis l'état et les tâches
 * écrits dans le problème. Une requête ou une replanification ne peut
 * nommer que ceux-là : un fait que le problème ne permet jamais d'atteindre
 * (un colis posé dans une pièce où aucune méthode ne le mène) est refusé
 * comme inconnu. Pour un monde plus ouvert, écrire un problème dont les
 * tâches et l'état de départ couvrent les situations voulues, ou recharger
 * un problème décrivant la nouvelle situation.
 *
 * Fils d'exécution : un HtnPlanner est immuable après sa création ; toutes
 * ses méthodes peuvent être appelées depuis plusieurs threads.
 */

#ifndef GAGENT_PLANNING_HTNPLANNER_HPP_
#define GAGENT_PLANNING_HTNPLANNER_HPP_

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace gagent {
namespace planning {

/** Chargement d'un problème HDDL (lecture, analyse, instanciation). */
struct HtnLoadOptions {
    std::optional<long>        time_limit_ms;        // absent : sans limite
    std::optional<std::size_t> memory_limit_bytes;   // absent : sans limite
};

/**
 * Un réseau de tâches : des tâches (actions ou tâches abstraites, la même
 * pouvant figurer deux fois) et un ordre partiel sur leurs positions.
 */
struct HtnNetwork {
    std::vector<std::string> tasks;   // '(deliver box1 room2)'
    /** (avant, après) : positions dans tasks. Vide : aucun ordre imposé. */
    std::vector<std::pair<std::size_t, std::size_t>> ordering;

    /** Les tâches dans cet ordre (ordre total). */
    static HtnNetwork sequence(std::vector<std::string> tasks);
    bool empty() const { return tasks.empty(); }
};

/** Point de départ d'une requête ; absent = celui écrit dans le problème. */
struct HtnQuery {
    /** Faits vrais de l'état courant ('(at hall)') ; les autres sont faux. */
    std::optional<std::vector<std::string>> state;
    /** Tâches à réaliser (le but d'état du problème s'applique aussi). */
    std::optional<HtnNetwork> network;
    /**
     * Ignorer les faits de state que le problème instancié ne connaît pas,
     * au lieu de lever std::invalid_argument : utile quand l'application
     * décrit tout le monde, faits statiques compris. Attention : un fait
     * vrai mais inatteignable dans le problème est alors ignoré lui aussi,
     * et le plan calculé ne le prend pas en compte.
     */
    bool ignore_unknown_facts = false;
};

/** Un plan : les actions dans l'ordre d'exécution et la hiérarchie qui les a produites. */
struct HtnPlan {
    struct Action {
        std::size_t id = 0;
        std::string name;                    // 'pick'
        std::vector<std::string> arguments;  // {"box1", "hall"}
        std::string text() const;            // '(pick box1 hall)'
    };
    /** Une tâche abstraite, la méthode qui l'a décomposée et ses enfants (ids). */
    struct Decomposition {
        std::size_t id = 0;
        std::string task;                    // 'deliver'
        std::vector<std::string> arguments;
        std::string method;                  // 'm-deliver'
        std::vector<std::size_t> children;   // actions ou décompositions
        std::string text() const;            // '(deliver box1 room2)'
    };

    std::vector<Action>        actions;
    std::vector<std::size_t>   roots;        // les tâches du réseau de départ
    std::vector<Decomposition> decompositions;

    /** Les actions, '(pick box1 hall)', dans l'ordre d'exécution. */
    std::vector<std::string> steps() const;
    /** Le format des pistes HTN de l'IPC, entre "==>" et "<==". */
    std::string toIpc() const;
};

/**
 * Annulation coopérative d'un calcul : les copies partagent le même
 * drapeau ; cancel() peut être appelé depuis n'importe quel thread.
 */
class HtnCancel {
public:
    HtnCancel();
    void cancel() const;
    bool cancelled() const;
    struct Impl;
    const std::shared_ptr<Impl>& impl() const { return impl_; }
private:
    std::shared_ptr<Impl> impl_;
};

class HtnPlanner {
public:
    /**
     * Lit, analyse et instancie un domaine et un problème HDDL.
     * Lève std::runtime_error ('HDDL : ... [code]') si la lecture ou
     * l'analyse échoue, ou si une limite de chargement est atteinte.
     */
    static std::shared_ptr<HtnPlanner> fromFiles(const std::string& domain_path,
                                                 const std::string& problem_path,
                                                 const HtnLoadOptions& options = {});
    /**
     * Idem depuis deux textes HDDL, sans fichier : la tâche ne garde rien des
     * textes. Dans les messages d'erreur, les sources s'appellent "domain" et
     * "problem". Avec un H-Planner antérieur à fromStrings, les textes passent
     * par un dossier temporaire, effacé aussitôt, et les erreurs nomment ses
     * fichiers.
     */
    static std::shared_ptr<HtnPlanner> fromStrings(const std::string& domain_hddl,
                                                   const std::string& problem_hddl,
                                                   const HtnLoadOptions& options = {});
    ~HtnPlanner();

    /** Options de calcul d'un plan. */
    struct SolveOptions {
        std::string algorithm = "gbfs";      // algorithms() : gbfs, astar, wastar, bfs, dfs
        std::string heuristic = "tdg-m";     // heuristics()
        unsigned    weight = 2;              // wastar
        std::optional<long>          time_limit_ms;
        std::optional<std::size_t>   memory_limit_bytes;
        std::optional<std::uint64_t> node_limit;
        bool        partial_order = false;   // moteur d'ordre partiel même sur un problème en ordre total
        /** Annulation ; déjà levée à l'appel : status "cancelled", rien n'est calculé. */
        std::optional<HtnCancel> cancel;
    };

    /** Résultat d'un calcul de plan. */
    struct Result {
        /** "solved", "unsolvable", "limit-reached" ou "cancelled". */
        std::string status;
        /** Cause d'un arrêt : "time", "memory", "nodes" ou "cancelled" ; vide sinon. */
        std::string stop;
        std::optional<HtnPlan> plan;         // si solved
        std::uint64_t cost = 0;
        double        seconds = 0;
        std::uint64_t expanded = 0;          // nœuds développés
        bool solved() const { return status == "solved"; }
    };

    /**
     * Calcule un plan depuis l'état et le réseau de la requête.
     * Lève std::invalid_argument si la requête est invalide (fait ou tâche
     * inconnus, ordre cyclique, algorithme ou heuristique inconnus) ; jamais
     * pour l'issue de la recherche : voir Result::status.
     */
    Result solve(const HtnQuery& query = {}) const;
    Result solve(const HtnQuery& query, const SolveOptions& options) const;

    /** Verdict sur un plan. */
    struct Check {
        bool        valid = false;
        /** Code stable de H-Planner (verify.*, plan.unreadable), ou "unknown-action" ; vide si valide. */
        std::string code;
        std::string message;
    };

    /** Vérifie un plan et sa hiérarchie, depuis le point de départ de la requête. */
    Check verify(const HtnPlan& plan, const HtnQuery& query = {}) const;
    /** Vérifie un plan écrit au format de l'IPC (depuis l'état et les tâches du problème). */
    Check verifyText(const std::string& ipc_plan) const;
    /**
     * Vérifie seulement qu'une suite d'actions ('(pick box1 hall)') s'exécute
     * depuis l'état de la requête et atteint le but d'état du problème, s'il
     * en a un ; la hiérarchie (les méthodes) n'est pas contrôlée.
     */
    Check verifyActions(const std::vector<std::string>& actions, const HtnQuery& query = {}) const;

    /** L'état attendu après les 'executed' premières actions du plan. */
    std::vector<std::string> stateAfter(const HtnPlan& plan, std::size_t executed,
                                        const HtnQuery& query = {}) const;
    /**
     * Ce qui reste de la hiérarchie d'un plan valide une fois ses 'executed'
     * premières actions faites : une tâche dont aucune action n'a été
     * exécutée reste entière, avec toutes ses méthodes ; une tâche commencée
     * laisse la place à ses parties non faites. Lève std::invalid_argument
     * si le plan n'est pas valide depuis la requête.
     */
    HtnNetwork remaining(const HtnPlan& plan, std::size_t executed,
                         const HtnQuery& query = {}) const;
    /** solve(état observé, remaining(plan, executed)) : replanifier après une surprise. */
    Result replan(const HtnPlan& plan, std::size_t executed,
                  const std::vector<std::string>& observed_state,
                  const HtnQuery& query = {}) const;
    Result replan(const HtnPlan& plan, std::size_t executed,
                  const std::vector<std::string>& observed_state,
                  const HtnQuery& query, const SolveOptions& options) const;

    /** État et tâches de départ écrits dans le problème. */
    std::vector<std::string> initialState() const;
    HtnNetwork initialNetwork() const;
    bool totallyOrdered() const;

    /** Taille du problème instancié et durée du chargement. */
    struct Stats {
        std::size_t facts = 0, actions = 0, compound_tasks = 0, methods = 0;
        double      parse_seconds = 0, ground_seconds = 0;
    };
    Stats loadStats() const;

    static std::vector<std::string> algorithms();
    static std::vector<std::string> heuristics();

    /** Implémentation (H-Planner) : interne. */
    struct Impl;

private:
    explicit HtnPlanner(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace planning
} // namespace gagent

#endif /* GAGENT_PLANNING_HTNPLANNER_HPP_ */
