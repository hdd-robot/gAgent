/*
 * PlannerBehaviour.hpp - Behaviour générique : observer, planifier,
 * exécuter, replanifier
 *
 * La boucle d'un agent qui suit un plan, une fois pour toutes, quel que soit
 * le planificateur. Cette classe est dans le coeur de gAgent et ne dépend
 * d'aucun planificateur : les classes dérivées l'adaptent à chacun, dans le
 * module de ce planificateur.
 *
 *   PlannerBehaviour                 (libgagent)
 *     ├── ClassicalPlanBehaviour     (gagent_splanner, PDDL)
 *     ├── HtnPlanBehaviour           (gagent_hplanner, HTN)
 *     └── EpistemicPlanBehaviour     (gagent_eplanner, épistémique)
 *
 * Trois rôles :
 *   - PlannerBehaviour : le cycle de vie, les modes, le calcul hors du thread
 *     de l'agent (runAsync), l'annulation, les traces ;
 *   - la classe dérivée (module) : ce que « planifier », « état attendu »,
 *     « écart » et « replanifier » veulent dire pour son planificateur ;
 *   - l'application (classe de l'utilisateur, dérivée de l'une des trois) :
 *     observer le monde et exécuter une action.
 *
 * -- Cycle (FSM interne) ------------------------------------------------------
 *
 *           ┌───────────────────────────────────────────────┐
 *           v                                               │ écart (replan)
 *   OBSERVER ──> PLANIFIER ──> EXÉCUTER une étape ──> OBSERVER/VÉRIFIER
 *               (runAsync)      (peut durer : Pending)       │
 *                    │                                        │ plan fini, but atteint
 *                    └── échec, limite ──> ÉCHEC              └──> SUCCÈS
 *
 * -- Modes --------------------------------------------------------------------
 *
 *   Offline : le plan entier est calculé d'avance, puis exécuté ; on ne
 *             replanifie que selon la politique (écart, échec d'une étape).
 *   Online  : avant chaque étape, on repart de l'état observé ; seule la
 *             première action du plan calculé est exécutée.
 *
 * Un mode que le planificateur ne sait pas faire (Online, ou une
 * replanification, sans any_start) termine le behaviour en échec dès son
 * démarrage, avec la raison : voir PlannerCapabilities.
 *
 * -- Fils d'exécution ---------------------------------------------------------
 *
 * Toutes les méthodes virtuelles sont appelées sur le thread de l'agent,
 * sauf cancelPlanning() (n'importe quel thread) et la tâche rendue par
 * makePlanJob(), exécutée sur un worker : elle ne doit utiliser que ce
 * qu'elle a capturé (copies), jamais l'état de l'agent. stepFinished(),
 * worldObserved() et cancel() peuvent être appelés depuis n'importe quel
 * thread.
 *
 * -- Déroulé ------------------------------------------------------------------
 *
 *   démarrage  : observeWorld(0) ; si goalReached() : succès sans plan.
 *   plan prêt  : planAdopted(), puis les étapes une à une (executeStep).
 *   étape faite: observeWorld(k) ; écart (deviates) -> replanifier selon la
 *                politique ; plan fini -> goalReached() ? succès : replanifier ;
 *                sinon en Online -> replanifier depuis l'état observé (sans
 *                compter dans max_replans), en Offline -> étape suivante.
 *   étape ratée: replanifier (OnFailure, OnDeviation) ou échec (Never).
 *
 * -- Étapes simultanées ---------------------------------------------------------
 *
 * Avec max_concurrent > 1 (mode Offline), une étape part dès que celles dont
 * elle dépend (predecessors()) sont finies et que ses ressources (resources())
 * sont libres, dans l'ordre du plan. Le monde n'est observé et comparé qu'au
 * repos : quand aucune étape n'est en cours. Si une étape échoue, rien de
 * nouveau ne part ; les autres étapes en cours finissent (ou reçoivent
 * cancelStep()), puis le plan échoue ou est refait depuis le monde observé.
 *
 * -- Observation qui dure -------------------------------------------------------
 *
 * Si l'état du monde vient d'ailleurs (un autre agent, un capteur lent),
 * observe() appelle observationPending() et rend n'importe quoi ; le plan
 * attend que l'application appelle worldObserved(faits).
 *
 * -- Traces (LOG_JSON) ----------------------------------------------------------
 *
 *   plan_start, plan_ready (étapes, durée), step_start, step_end,
 *   plan_deviation (attendu / observé), plan_replan (n°), plan_end (issue).
 */

#ifndef GAGENT_CORE_PLANNERBEHAVIOUR_HPP_
#define GAGENT_CORE_PLANNERBEHAVIOUR_HPP_

#include <gagent/core/Behaviour.hpp>
#include <gagent/random/Laws.hpp>

#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace gagent {

enum class PlanningMode {
    Offline,   ///< plan complet d'avance, puis exécution
    Online,    ///< repartir de l'état observé avant chaque étape
};

enum class ReplanPolicy {
    Never,         ///< un écart ou une étape échouée termine le plan en échec
    OnFailure,     ///< replanifier seulement si une étape échoue
    OnDeviation,   ///< replanifier si une étape échoue ou si le monde diffère de l'attendu
};

/** Ce que sait faire un planificateur ; déclaré par chaque classe dérivée. */
struct PlannerCapabilities {
    bool any_start         = true;    ///< planifier depuis un état quelconque (nécessaire à Online et au replan)
    bool keeps_intention   = false;   ///< replanifier en gardant les tâches en cours (HTN)
    bool stepwise          = false;   ///< successeurs et application pas à pas
    bool observation_update = false;  ///< mettre à jour l'état d'après une observation partielle (épistémique)
    bool concurrent_steps  = false;   ///< plusieurs étapes à la fois (PlannerOptions::max_concurrent)
};

struct PlannerOptions {
    PlanningMode mode   = PlanningMode::Offline;
    ReplanPolicy replan = ReplanPolicy::OnDeviation;
    /** Replanifications au plus ; au-delà, échec. */
    unsigned max_replans = 5;
    /** Limite de temps d'un calcul de plan ; absent : celle du planificateur. */
    std::optional<long> plan_time_limit_ms;
    /** Durée simulée d'un calcul de plan (temps virtuel) ; absent : 0. */
    std::optional<laws::DelayLaw> sim_plan_duration;
    /** Nom dans les traces. */
    std::string label = "plan";
    /**
     * Étapes en cours au plus ; 1 : une à la fois, dans l'ordre du plan. Sans
     * effet en mode Online, qui n'exécute qu'une action par plan.
     */
    unsigned max_concurrent = 1;
    /** Quand une étape échoue pendant que d'autres sont en cours. */
    enum class OnSiblingFailure {
        LetFinish,   ///< les laisser finir
        CancelAll,   ///< demander leur arrêt (cancelStep()), puis attendre leur fin
    };
    OnSiblingFailure sibling = OnSiblingFailure::LetFinish;
};

/** Issue d'une étape, rendue par l'application. */
enum class StepStatus {
    Done,      ///< l'action est faite
    Failed,    ///< l'action a échoué
    Pending,   ///< l'action est en cours : l'application appellera stepFinished()
};

enum class PlanOutcome { Running, Succeeded, Failed, Cancelled };

/** Résultat d'un calcul de plan, produit sur un worker. */
struct PlanAttempt {
    bool ok = false;
    std::vector<std::string> steps;   ///< actions, dans l'ordre d'exécution
    std::string reason;               ///< si !ok : "unsolvable", "limit-reached", message...
    /** Plan complet pour la classe dérivée (hiérarchie HTN...), lu par planAdopted(). */
    std::shared_ptr<const void> payload;
};

class PlannerBehaviour : public Behaviour {
public:
    PlannerBehaviour(Agent* agent, PlannerOptions options = {});
    ~PlannerBehaviour() override;

    void onStart() override;
    void action() override;
    bool done() override;
    void onEnd() override;
    /** Pour un FSMBehaviour : 0 succès, 1 échec, 2 annulé (-1 en cours). */
    int exitValue() override;

    /** Fin de l'étape rendue Pending, la seule en cours ; thread-safe. */
    void stepFinished(bool ok);
    /**
     * Fin de l'étape d'indice 'step' (voir currentStep()) ; nécessaire quand
     * plusieurs étapes sont en cours. Ignorée si l'étape n'est pas en cours.
     * Thread-safe.
     */
    void stepFinished(std::size_t step, bool ok);
    /**
     * Réponse à une observation annoncée par observationPending() ; une seule
     * par demande. Ignorée si rien n'est attendu : un constat plus vieux que
     * la demande ne compte pas. Thread-safe.
     */
    void worldObserved(std::vector<std::string> facts = {});
    /** Arrête le plan (calcul en cours compris) ; thread-safe. */
    void cancel();

    PlanOutcome outcome() const;
    const std::string& failureReason() const;
    const std::vector<std::string>& currentPlan() const;
    /** Nombre d'étapes exécutées du plan courant. */
    std::size_t executed() const;
    /** Leurs indices, croissants ; 0, 1... executed() - 1 sans étapes simultanées. */
    std::vector<std::size_t> executedSteps() const;
    /** Indices des étapes en cours, croissants ; thread de l'agent. */
    std::vector<std::size_t> runningSteps() const;
    unsigned replans() const;
    const PlannerOptions& options() const;

protected:
    // -- Pour la classe dérivée (adaptation à un planificateur) ---------------

    virtual PlannerCapabilities capabilities() const = 0;

    /**
     * Prépare un calcul de plan depuis l'état observé (appelé sur le thread
     * de l'agent). La tâche rendue s'exécute sur un worker : elle ne capture
     * que des copies (le planificateur est immuable, partagé par shared_ptr).
     * 'replanning' : vrai si un plan était en cours (écart, échec, mode
     * Online) ; executed() dit alors combien de ses étapes ont été faites.
     * Une exception levée par la tâche termine le plan en échec.
     */
    virtual std::function<PlanAttempt()> makePlanJob(bool replanning) = 0;

    /** Arrête un calcul en cours (jeton du planificateur) ; appelé depuis n'importe quel thread. */
    virtual void cancelPlanning() {}

    /** Le plan calculé devient le plan courant (thread de l'agent). */
    virtual void planAdopted(const PlanAttempt& plan) {}

    /**
     * Lit le monde (via l'application) et met à jour l'état de la classe
     * dérivée. Si l'application a appelé observationPending(), cette méthode
     * est appelée une seconde fois à l'arrivée de la réponse, avec
     * observedFacts() non nul.
     */
    virtual void observeWorld(std::size_t executed) = 0;

    /** Les faits donnés à worldObserved(), pendant ce second appel ; sinon nul. */
    const std::vector<std::string>* observedFacts() const;
    /** Vrai si observationPending() a été appelé pendant cet observeWorld(). */
    bool observationIsPending() const;

    /**
     * Étapes (indices) qui doivent être finies avant 'step' ; par défaut, la
     * précédente. Lu une fois par plan, si max_concurrent > 1.
     */
    virtual std::vector<std::size_t> predecessors(std::size_t step) const;

    /**
     * Vrai si le monde observé diffère de l'état attendu après 'executed'
     * étapes ; lesquelles : executedSteps().
     */
    virtual bool deviates(std::size_t executed) = 0;

    /** Vrai si le but est atteint dans l'état observé. */
    virtual bool goalReached() = 0;

    // -- Pour l'application -----------------------------------------------------

    /** Exécute une action du plan (sans bloquer : Pending si elle dure). */
    virtual StepStatus executeStep(const std::string& action) = 0;

    /** Indice de l'étape qu'on exécute, pendant executeStep() ; à garder pour stepFinished(). */
    std::size_t currentStep() const;

    /**
     * Ressources exclusives d'une action (un bras, une porte...) : deux étapes
     * qui en partagent une ne sont jamais en cours ensemble.
     */
    virtual std::vector<std::string> resources(const std::string& action) const { (void)action; return {}; }

    /**
     * Demande d'arrêt d'une étape en cours : échec d'une autre étape
     * (CancelAll) ou fin du plan (cancel(), erreur, arrêt par un composite
     * comme l'échéance d'un état de FSMBehaviour). Dans le premier cas, le
     * plan attend encore stepFinished() pour cette étape.
     */
    virtual void cancelStep(std::size_t step) { (void)step; }

    /**
     * À appeler dans l'observation quand l'état du monde n'est pas encore
     * connu : le plan attend worldObserved().
     */
    void observationPending();

    /** Fin du plan : succès, échec (avec la raison) ou annulation. */
    virtual void onPlanEnd(PlanOutcome outcome, const std::string& reason) {}

private:
    void startPlanning(bool replanning, bool counted);
    void orderSteps();
    void launchStep(std::size_t step);
    void stepEnded(std::size_t step, bool ok);
    void observe();
    void afterObservation();
    void afterStep();
    void finishPlan(PlanOutcome outcome, const std::string& reason);

    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace gagent

#endif /* GAGENT_CORE_PLANNERBEHAVIOUR_HPP_ */
