/*
 * PddlPlanner.hpp - Planification PDDL pour le garde-fou des agents LLM
 *
 * Module optionnel (option CMake GAGENT_WITH_SPLANNER, bibliothèque
 * gagent_splanner) ; il s'appuie sur le planificateur S-Planner. Cet en-tête
 * n'expose aucun type de S-Planner : seul gAgent est nécessaire pour
 * l'utiliser.
 *
 * Trois pièces :
 *   - PddlPlanner : un domaine et un problème PDDL, chargés une fois ;
 *     vérifier un plan, l'analyser (étapes inutiles), en calculer un ;
 *   - PddlPlanValidator : un validateur (IActionValidator) qui refuse un
 *     plan proposé par le LLM s'il n'est pas exécutable, avec la raison
 *     (étape fautive, préconditions fausses, but non atteint) ;
 *   - addPlanTool() : un outil 'pddl_plan' pour que le LLM demande un plan.
 *
 * -- Usage (dans un LlmAgent) -----------------------------------------------
 *
 *  auto pddl = planning::PddlPlanner::fromFiles("domaine.pddl", "probleme.pddl");
 *
 *  void declareTools(tools::ToolRegistry& outils) override {
 *      tools::ToolSpec exec;                 // l'outil qui exécute un plan
 *      exec.name         = "execute_plan";
 *      exec.world_effect = true;             // -> passe par les validateurs
 *      exec.input_schema = R"({"type":"object","properties":{
 *          "plan":{"type":"array","items":{"type":"string"}}},"required":["plan"]})";
 *      outils.add(exec, executer);
 *      planning::addPlanTool(outils, pddl);  // facultatif : le LLM peut demander un plan
 *  }
 *  void declareValidators(tools::ToolRegistry& outils) override {
 *      outils.addValidator(std::make_shared<planning::PddlPlanValidator>(pddl));
 *  }
 *
 * Un plan est une liste d'actions écrites '(pickup b)' ou 'pickup(b)'
 * (casse indifférente), ou un texte d'une action par ligne.
 *
 * État et but (Query) : par défaut, l'état initial et le but écrits dans le
 * problème. Sinon : l'état courant (atomes vrais, '(on a b)' ; les autres
 * sont faux) et/ou un autre but (littéraux '(on a b)' ou
 * '(not (on a b))').
 *
 * Faits statiques : S-Planner écarte au chargement les actions qu'un fait
 * statique (d'un prédicat qu'aucune action ne modifie, par exemple
 * '(road a b)') rend impossibles dans l'état initial. Un état courant qui
 * donne l'autre valeur à un fait statique dont dépendait une action écartée
 * est refusé par S-Planner : une route absente qui s'ouvre (précondition
 * positive), ou un blocage présent qui se lève (précondition négative,
 * '(not (blocked a b))'). Changer un fait statique dont aucune action
 * écartée ne dépendait ne pose pas de problème. Par défaut, gAgent recharge
 * alors une fois le problème sans cet élagage et recommence
 * (LoadOptions::retry_without_pruning, trace pddl_unpruned_load).
 *
 * Fils d'exécution : un PddlPlanner est immuable après sa création ;
 * validate(), analyze() et solve() peuvent être appelés depuis plusieurs
 * threads.
 */

#ifndef GAGENT_PLANNING_PDDLPLANNER_HPP_
#define GAGENT_PLANNING_PDDLPLANNER_HPP_

#include <gagent/random/Laws.hpp>
#include <gagent/tools/ToolRegistry.hpp>

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace gagent {
namespace planning {

/** Liste de littéraux PDDL rendue par l'application (état courant, but). */
using StateFn = std::function<std::vector<std::string>()>;

/** Chargement d'un problème. */
struct LoadOptions {
    /**
     * Écarter au chargement les actions qu'un fait statique rend impossibles
     * (beaucoup plus rapide sur les gros problèmes ; recherche identique).
     * Désactiver si des faits statiques du domaine peuvent changer dans le
     * monde réel (route ouverte, porte débloquée...).
     */
    bool prune_static_actions = true;
    /**
     * Si S-Planner refuse un état courant parce qu'il donne l'autre valeur à
     * un fait statique dont dépendait une action écartée (route ouverte,
     * blocage levé) : recharger une fois le problème sans élagage
     * (chargement plus lent, une seule fois) et recommencer, au lieu
     * d'échouer.
     */
    bool retry_without_pruning = true;
};

/** État et but d'une requête ; absent = celui écrit dans le problème. */
struct Query {
    /** Atomes vrais de l'état courant ('(on a b)') ; les autres sont faux. */
    std::optional<std::vector<std::string>> state;
    /** But : littéraux '(on a b)' ou '(not (on a b))', tous à satisfaire. */
    std::optional<std::vector<std::string>> goal;
};

class PddlPlanner {
public:
    /**
     * Charge un domaine et un problème PDDL (fichiers ou texte).
     * Lève std::runtime_error ('PDDL : ...') si la lecture ou l'analyse
     * échoue.
     */
    static std::shared_ptr<PddlPlanner> fromFiles(const std::string& domain_path,
                                                  const std::string& problem_path,
                                                  const LoadOptions& options = {});
    static std::shared_ptr<PddlPlanner> fromStrings(const std::string& domain_pddl,
                                                    const std::string& problem_pddl,
                                                    const LoadOptions& options = {});
    ~PddlPlanner();

    /** Résultat de la vérification d'un plan. */
    struct Check {
        bool        valid = false;
        /**
         * "none", "syntax", "unknown-action", "preconditions-false",
         * "goal-not-reached", ou "query" (état ou but refusé).
         */
        std::string error;
        /** Étape fautive (0 = première), -1 si le plan est valide ou si le but n'est pas atteint. */
        long        failed_step = -1;
        std::string failed_action;
        /** Explication lisible (vide si valide). */
        std::string message;
        /** Préconditions fausses de l'étape fautive, ou buts non atteints. */
        std::vector<std::string> unsatisfied;
        /** État où l'échec a été constaté (l'état final si le plan est valide). */
        std::vector<std::string> state;
        std::size_t steps_applied = 0;
        double      cost = 0.0;          // coût des étapes appliquées
        /** Vrai si le problème a dû être rechargé sans élagage (faits statiques). */
        bool        unpruned = false;
        /** Rapport complet de S-Planner (JSON). */
        std::string report_json;
    };

    /** Rejoue le plan depuis l'état de la requête et vérifie son but. */
    Check validate(const std::vector<std::string>& plan, const Query& query = {}) const;

    /** Analyse causale d'un plan : ce que chaque étape apporte, les étapes inutiles. */
    struct Analysis {
        static constexpr long INITIAL_STATE = -1;   // producteur : vrai dès le départ
        static constexpr long GOAL          = -2;   // consommateur : un but

        /** 'literal' est requis par 'consumer' et a été rendu vrai en dernier par 'producer'. */
        struct Link {
            long producer = INITIAL_STATE;
            long consumer = GOAL;
            std::string literal;
            std::vector<long> threats;   // étapes qui pourraient le rendre faux
        };
        struct Step {
            std::string action;
            bool        removable = false;        // le plan reste valide sans elle
            std::vector<std::size_t> supports;    // indices dans links
        };

        /** Vérification du plan ; links et steps ne sont remplis que s'il est valide. */
        Check validation;
        std::vector<Link> links;
        std::vector<Step> steps;
        std::string json;                         // analyse complète (JSON)

        /** Indices des étapes inutiles. */
        std::vector<std::size_t> removableSteps() const;
    };

    Analysis analyze(const std::vector<std::string>& plan, const Query& query = {}) const;

    /** Options de calcul d'un plan. */
    struct SolveOptions {
        std::string algorithm = "astar";   // astar | gbfs | bfs
        std::string heuristic = "hadd";    // hadd | hmax | hff | blind
        std::optional<long> time_limit_ms; // absent : sans limite
        std::optional<long> node_limit;
    };

    /** Résultat d'un calcul de plan. */
    struct Plan {
        /** "solved", "unsolvable", "limit-reached" ou "cancelled". */
        std::string status;
        std::vector<std::string> steps;    // '(pickup b)', dans l'ordre
        double      cost = 0.0;
        bool        unpruned = false;      // problème rechargé sans élagage
        std::string result_json;           // résultat complet de S-Planner (JSON)
        bool solved() const { return status == "solved"; }
    };

    /**
     * Calcule un plan de l'état de la requête vers son but.
     * Lève std::invalid_argument si la requête est invalide : prédicat,
     * objet ou arité inconnus, littéral mal écrit, ou (avec
     * retry_without_pruning à faux) état qui donne l'autre valeur à un fait
     * statique dont dépendait une action écartée.
     * Ne lève jamais pour l'issue de la recherche : voir Plan::status.
     */
    Plan solve(const Query& query = {}) const;
    Plan solve(const Query& query, const SolveOptions& options) const;

    /**
     * Vrai si l'action 'name' du domaine a des effets conditionnels (when).
     * Avec un S-Planner sans l'API de lecture PDDL : vrai pour toutes les
     * actions d'un domaine qui contient un 'when'.
     */
    bool hasConditionalEffects(const std::string& name) const;

    std::string domainName() const;
    std::string problemName() const;

    /** Implémentation (S-Planner) : interne. */
    struct Impl;

private:
    explicit PddlPlanner(std::unique_ptr<Impl> impl);
    static std::shared_ptr<PddlPlanner> load(bool files, const std::string& domain,
                                             const std::string& problem, const LoadOptions& options);
    std::unique_ptr<Impl> impl_;
};

/**
 * Ordre partiel d'un plan valide : le résultat[j] donne les étapes (indices) à
 * finir avant de commencer j, sans répéter ce qui se déduit des autres.
 *
 * Deux étapes sont ordonnées, comme dans le plan, si l'une donne à l'autre une
 * précondition, si l'une pourrait défaire ce dont l'autre ou le but a besoin,
 * ou si elles ont des effets contraires sur un même atome. Toute suite qui
 * respecte cet ordre est donc valide et mène au même état final. Une action à
 * effets conditionnels (when) garde sa place par rapport à toutes les autres.
 *
 * Lève std::invalid_argument si le plan n'est pas valide depuis 'start'.
 */
std::vector<std::vector<std::size_t>> deorder(const PddlPlanner& planner, const Query& start,
                                              const std::vector<std::string>& plan);

/**
 * @brief Garde-fou : refuse un plan qui n'est pas exécutable.
 *
 * Contrôle les actions dont l'outil s'appelle options.tool (par défaut
 * 'execute_plan') ; les autres sont acceptées sans examen. Le plan est lu
 * dans le champ options.plan_field des arguments : liste de chaînes, ou
 * texte d'une action par ligne. Refus : 'refusé par pddl : step 2 ...
 * unsatisfied precondition(s) (holding b)'.
 */
class PddlPlanValidator : public tools::IActionValidator {
public:
    struct Options {
        std::string name       = "pddl";
        std::string tool       = "execute_plan";
        std::string plan_field = "plan";
        /** État courant ; absent : état initial du problème. */
        StateFn     current_state;
        /** But ; absent : but du problème. */
        StateFn     current_goal;
        /** Refuser aussi un plan valide qui contient des étapes inutiles. */
        bool        reject_removable_steps = false;
    };

    explicit PddlPlanValidator(std::shared_ptr<const PddlPlanner> planner);
    PddlPlanValidator(std::shared_ptr<const PddlPlanner> planner, Options options);

    std::string name() const override { return options_.name; }
    tools::Verdict validate(const tools::ProposedAction& action) override;

private:
    std::shared_ptr<const PddlPlanner> planner_;
    Options options_;
};

/** Options de l'outil de planification. */
struct PlanToolOptions {
    std::string name        = "pddl_plan";
    std::string description = "Calcule un plan PDDL qui mène de l'état courant au but "
                              "(argument facultatif goal : liste de littéraux PDDL)";
    PddlPlanner::SolveOptions solve;
    /** Par défaut, 10 s au plus par calcul (le LLM attend la réponse). */
    long time_limit_ms = 10000;
    /** Durée simulée du calcul (temps virtuel) ; absent : 0. */
    std::optional<laws::DelayLaw> sim_duration;
    /**
     * État courant et but ; absents : ceux du problème. Appelées sur un
     * worker (outil long) : elles doivent être sûres entre threads. L'argument
     * 'goal' donné par le LLM remplace current_goal.
     */
    StateFn current_state;
    StateFn current_goal;
};

/**
 * Ajoute l'outil de planification. Argument facultatif 'goal' (liste de
 * littéraux, par exemple ["(on b c)"]) ; résultat
 * {"status":"solved","plan":["(pickup b)",...],"cost":2}, ou le statut
 * ('unsolvable', 'limit-reached'). Outil long (runAsync), sans effet sur
 * le monde : il ne fait que calculer.
 */
void addPlanTool(tools::ToolRegistry& registry, std::shared_ptr<const PddlPlanner> planner,
                 PlanToolOptions options = {});

} // namespace planning
} // namespace gagent

#endif /* GAGENT_PLANNING_PDDLPLANNER_HPP_ */
