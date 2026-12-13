/*
 * EpistemicPlanner.hpp - Planification épistémique pour les agents gAgent
 *
 * Module optionnel (option CMake GAGENT_WITH_EPLANNER, bibliothèque
 * gagent_eplanner) ; il s'appuie sur le planificateur E-Planner. Cet en-tête
 * n'expose aucun type de E-Planner : seul gAgent est nécessaire pour
 * l'utiliser.
 *
 * Planifier sur ce que les agents savent : un état épistémique décrit le
 * monde et ce que chaque agent en sait (ou croit) ; une action change le
 * monde ou ce que savent les agents qui l'observent. Un but peut porter sur
 * la connaissance : '([bob] (room-a))' (bob sait que la réunion est en salle
 * A), '(not ([Kw. dave] (room-a)))' (dave ne sait pas si elle y est). Les
 * fichiers sont en EPDDL : un domaine, un problème et les bibliothèques de
 * types d'actions que cite le domaine.
 *
 * -- Usage ------------------------------------------------------------------
 *
 *  planning::EpistemicLoadOptions o;
 *  o.library_dirs = {"examples/epddl"};          // bibliothèques citées par le domaine
 *  auto ep = planning::EpistemicPlanner::fromFiles(
 *      {"meeting-domain.epddl", "meeting-problem.epddl"}, o);
 *
 *  auto r = ep->solve();                          // depuis l'état initial, vers le but
 *  for (const auto& a : r.plan) std::cout << a << "\n";   // 'tell_alice_bob'
 *
 *  // Autre but, depuis un autre état :
 *  planning::EpistemicQuery q;
 *  q.goal = "([bob] ([carol] (room-a)))";         // bob sait que carol sait
 *  r = ep->solve(q);
 *
 *  // En ligne : appliquer une action, ou ce qu'un agent a observé.
 *  auto s = ep->apply(ep->initialState(), "tell_alice_bob");
 *  bool sait = ep->holds(s, "([bob] (room-a))");
 *
 * Connaissance et croyance : '[bob]' est une croyance (logique KD45). Un
 * agent qui reçoit une information contraire à ce qu'il croyait n'a plus
 * aucun monde possible : ses croyances sont incohérentes et '[bob] f' est
 * vrai pour toute formule f. Le planificateur peut l'exploiter : pour un but
 * sur les croyances, exiger qu'elles restent cohérentes, par exemple
 * '(and ([bob] (room-a)) (<bob> (room-a)))'.
 *
 * Une action s'écrit comme la commande l'affiche, 'tell_alice_bob', ou en
 * EPDDL, '(tell alice bob)'. Une formule s'écrit en EPDDL, sur les noms du
 * problème.
 *
 * Fils d'exécution : un EpistemicPlanner et ses états sont immuables ;
 * toutes les méthodes peuvent être appelées depuis plusieurs threads.
 */

#ifndef GAGENT_PLANNING_EPISTEMICPLANNER_HPP_
#define GAGENT_PLANNING_EPISTEMICPLANNER_HPP_

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace gagent {
namespace planning {

/** Un fichier EPDDL donné par son texte ; le nom apparaît dans les messages. */
struct EpistemicSource {
    std::string name;
    std::string text;
};

/** Chargement (lecture, analyse, instanciation). */
struct EpistemicLoadOptions {
    /** Répertoires où chercher les bibliothèques de types d'actions citées par le domaine. */
    std::vector<std::string>   library_dirs;
    std::optional<long>        time_limit_ms;        // absent : sans limite
    std::optional<std::size_t> memory_limit_bytes;   // absent : 1 Gio (défaut de E-Planner)
};

class EpistemicPlanner;

/**
 * Un état épistémique : les mondes possibles, les faits vrais dans chacun
 * et ce que chaque agent distingue. Valeur immuable, copie peu coûteuse ;
 * deux états sont égaux s'ils sont bisimilaires. Un état appartient au
 * planificateur qui l'a produit.
 */
class EpistemicState {
public:
    std::size_t worlds() const;
    std::size_t designatedWorlds() const;
    std::uint64_t hash() const;
    friend bool operator==(const EpistemicState& a, const EpistemicState& b);
    friend bool operator!=(const EpistemicState& a, const EpistemicState& b) { return !(a == b); }

    struct Impl;
    const std::shared_ptr<const Impl>& impl() const { return impl_; }
    explicit EpistemicState(std::shared_ptr<const Impl> impl);
private:
    std::shared_ptr<const Impl> impl_;
};

/** Point de départ et but d'une requête ; absent = ceux du problème. */
struct EpistemicQuery {
    std::optional<EpistemicState> state;
    /** Formule EPDDL, par exemple '([bob] (room-a))'. */
    std::optional<std::string> goal;
};

/**
 * Annulation coopérative d'un calcul : les copies partagent le même
 * drapeau ; cancel() peut être appelé depuis n'importe quel thread.
 */
class EpistemicCancel {
public:
    EpistemicCancel();
    void cancel() const;
    bool cancelled() const;
    struct Impl;
    const std::shared_ptr<Impl>& impl() const { return impl_; }
private:
    std::shared_ptr<Impl> impl_;
};

class EpistemicPlanner {
public:
    /**
     * Charge le problème, le domaine et les bibliothèques (dans n'importe
     * quel ordre : le genre de chaque fichier vient de son en-tête).
     * Lève std::runtime_error ('EPDDL : ... [code]', avec le fichier et la
     * ligne de chaque erreur) si la lecture ou l'analyse échoue, ou si une
     * limite de chargement est atteinte.
     */
    static std::shared_ptr<EpistemicPlanner> fromFiles(const std::vector<std::string>& paths,
                                                       const EpistemicLoadOptions& options = {});
    /** Même chose depuis des textes (aucun fichier). */
    static std::shared_ptr<EpistemicPlanner> fromSources(const std::vector<EpistemicSource>& sources,
                                                         const EpistemicLoadOptions& options = {});
    ~EpistemicPlanner();

    /** Options de calcul d'un plan. */
    struct SolveOptions {
        std::string algorithm = "gbfs";        // algorithms()
        std::string heuristic = "goal-count";  // heuristics()
        std::optional<long>          time_limit_ms;
        std::optional<std::size_t>   memory_limit_bytes;   // absent : 4 Gio (défaut de E-Planner)
        std::optional<std::uint64_t> node_limit;
        /** Annulation ; déjà levée à l'appel : status "cancelled", rien n'est calculé. */
        std::optional<EpistemicCancel> cancel;
    };

    /** Résultat d'un calcul de plan. */
    struct Result {
        /** "solved", "unsolvable", "limit-reached" ou "cancelled". */
        std::string status;
        /** Cause d'un arrêt : "time", "memory", "nodes" ou "cancelled" ; vide sinon. */
        std::string stop;
        std::vector<std::string> plan;   // 'tell_alice_bob', dans l'ordre
        double        seconds = 0;
        std::uint64_t expanded = 0;
        bool solved() const { return status == "solved"; }
    };

    /**
     * Calcule un plan de l'état de la requête vers son but. Lève
     * std::invalid_argument si la requête est invalide (formule mal écrite,
     * état d'un autre planificateur, algorithme inconnu) et
     * std::runtime_error si le modèle est incohérent ; jamais pour l'issue
     * de la recherche : voir Result::status.
     */
    Result solve(const EpistemicQuery& query = {}) const;
    Result solve(const EpistemicQuery& query, const SolveOptions& options) const;

    /** Verdict sur un plan. */
    struct Check {
        bool valid = false;
        /** Première étape non applicable ; -1 si toutes s'appliquent. */
        long failed_step = -1;
        /** Faits vrais dans un monde où l'étape fautive ne s'applique pas. */
        std::vector<std::string> world_atoms;
        /** Si toutes les étapes s'appliquent : les parties du but encore fausses. */
        std::vector<std::string> false_subgoals;
        /** L'explication, en anglais. */
        std::string explanation;
    };

    /** Rejoue un plan depuis l'état de la requête et teste son but. Action inconnue : std::invalid_argument. */
    Check validate(const std::vector<std::string>& plan, const EpistemicQuery& query = {}) const;

    // -- En ligne -------------------------------------------------------------

    EpistemicState initialState() const;
    /**
     * Un état écrit comme un :init EPDDL, '(:init ...)' ou son seul contenu,
     * sur les noms du problème (aucune nouvelle instanciation).
     */
    EpistemicState state(const std::string& init) const;
    /** La formule est vraie dans tous les mondes désignés de l'état. */
    bool holds(const EpistemicState& s, const std::string& formula) const;
    bool satisfiesGoal(const EpistemicState& s) const;
    std::vector<std::string> applicableActions(const EpistemicState& s) const;
    /** L'état après l'action ; std::invalid_argument si elle n'est pas applicable. */
    EpistemicState apply(const EpistemicState& s, const std::string& action) const;
    /** Les événements d'une action, par leur nom instancié ('e-tell_alice', 'nil'). */
    std::vector<std::string> events(const std::string& action) const;
    /**
     * Ce que croit 'observer' après l'action, ayant observé que l'événement
     * 'observed' s'est produit : son nom instancié ('e-tell_alice') ou, s'il
     * ne désigne qu'un événement de l'action, son nom dans le domaine
     * ('e-tell'). std::runtime_error si l'observation contredit le modèle
     * (aucun monde ne lui correspond).
     */
    EpistemicState progress(const EpistemicState& s, const std::string& action,
                            const std::string& observed, const std::string& observer) const;

    /** Un état lisible : ses mondes, leurs faits, les relations. */
    std::string describe(const EpistemicState& s) const;
    /** Le but du problème, en EPDDL. */
    std::string goal() const;
    std::vector<std::string> agents() const;
    std::vector<std::string> actions() const;
    std::size_t atoms() const;

    static std::vector<std::string> algorithms();
    static std::vector<std::string> heuristics();

    /** Implémentation (E-Planner) : interne. */
    struct Impl;

private:
    explicit EpistemicPlanner(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace planning
} // namespace gagent

#endif /* GAGENT_PLANNING_EPISTEMICPLANNER_HPP_ */
