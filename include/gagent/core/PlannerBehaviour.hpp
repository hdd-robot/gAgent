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
 * qu'elle a capturé (copies), jamais l'état de l'agent. stepFinished() et
 * cancel() peuvent être appelés depuis n'importe quel thread.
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

    /** Fin d'une étape rendue Pending ; thread-safe. */
    void stepFinished(bool ok);
    /** Arrête le plan (calcul en cours compris) ; thread-safe. */
    void cancel();

    PlanOutcome outcome() const;
    const std::string& failureReason() const;
    const std::vector<std::string>& currentPlan() const;
    /** Étapes exécutées du plan courant. */
    std::size_t executed() const;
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

    /** Lit le monde (via l'application) et met à jour l'état de la classe dérivée. */
    virtual void observeWorld(std::size_t executed) = 0;

    /** Vrai si le monde observé diffère de l'état attendu après 'executed' étapes. */
    virtual bool deviates(std::size_t executed) = 0;

    /** Vrai si le but est atteint dans l'état observé. */
    virtual bool goalReached() = 0;

    // -- Pour l'application -----------------------------------------------------

    /** Exécute une action du plan (sans bloquer : Pending si elle dure). */
    virtual StepStatus executeStep(const std::string& action) = 0;

    /** Fin du plan : succès, échec (avec la raison) ou annulation. */
    virtual void onPlanEnd(PlanOutcome outcome, const std::string& reason) {}

private:
    void startPlanning(bool replanning, bool counted);
    void stepEnded(bool ok);
    void afterStep();
    void finishPlan(PlanOutcome outcome, const std::string& reason);

    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace gagent

#endif /* GAGENT_CORE_PLANNERBEHAVIOUR_HPP_ */
