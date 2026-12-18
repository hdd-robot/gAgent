Agents qui planifient : PlannerBehaviour
========================================

Les modules de planification (:doc:`planning`, :doc:`htn`,
:doc:`epistemic`) calculent et vérifient des plans. Il reste à les
**suivre** : exécuter les actions une à une, observer le monde, constater
une surprise, replanifier, sans bloquer les autres behaviours de l'agent
pendant un calcul, et s'arrêter proprement s'il le faut.

``PlannerBehaviour`` fait cette boucle une fois pour toutes. C'est un
**behaviour comme les autres** : un agent l'ajoute avec ``addBehaviour``, à
côté de ses autres behaviours, ou en fait un état d'un ``FSMBehaviour``.
L'application n'écrit que deux méthodes : **observer** le monde et
**exécuter** une action.

.. contents:: Sur cette page
   :local:
   :depth: 1

Trois classes, une boucle
-------------------------

.. code-block:: text

   PlannerBehaviour                 libgagent : la boucle, aucun planificateur
     ├── ClassicalPlanBehaviour     gagent_splanner (PDDL, S-Planner)
     ├── HtnPlanBehaviour           gagent_hplanner (HTN, H-Planner)
     └── EpistemicPlanBehaviour     gagent_eplanner (épistémique, E-Planner)

- ``PlannerBehaviour`` (coeur de gAgent) : le cycle de vie, les modes, le
  calcul hors du thread de l'agent (``runAsync``), l'annulation, les
  traces. Il ne dépend d'aucun planificateur.
- La **classe dérivée** (dans le module du planificateur) dit ce que
  « planifier », « état attendu », « écart » et « but atteint » veulent dire
  pour ce planificateur.
- L'**application** dérive de l'une des trois et écrit ``observe()`` et
  ``execute()``.

Chaque classe dérivée n'est construite qu'avec l'option de son module
(``-DGAGENT_WITH_SPLANNER=ON``, ``-DGAGENT_WITH_HPLANNER=ON``,
``-DGAGENT_WITH_EPLANNER=ON``) et se lie avec la bibliothèque du module.

Le cycle
--------

.. code-block:: text

            ┌──────────────────────────────────────────────┐
            v                                              │ écart : replanifier
   OBSERVER ──> PLANIFIER ──> EXÉCUTER une étape ──> OBSERVER, COMPARER
               (runAsync)      (peut durer : Pending)      │
                    │                                      │ plan fini, but atteint
                    └── pas de plan, limite ──> ÉCHEC      └──> SUCCÈS

1. Au démarrage, le behaviour observe le monde ; si le but est déjà
   atteint, il se termine en succès sans rien calculer.
2. Le plan est calculé hors du thread de l'agent : les autres behaviours
   continuent de tourner (messages, capteurs...).
3. Chaque action est confiée à ``execute()``. Ensuite, le monde est observé
   et comparé à l'état que le plan prévoyait.
4. En cas d'écart ou d'action ratée, selon la politique choisie, le
   behaviour replanifie depuis le monde observé ; sinon, il passe à l'action
   suivante.

Exemple : un robot livreur
--------------------------

Le domaine de livraison de :doc:`htn` : le robot doit livrer box1 au bureau
et box2 dans la cuisine.

.. code-block:: cpp

   #include <gagent/planning/HtnPlanBehaviour.hpp>

   using namespace gagent;
   using namespace gagent::planning;

   class Livreur : public HtnPlanBehaviour {
   public:
       Livreur(Agent* a, std::shared_ptr<const HtnPlanner> htn)
           : HtnPlanBehaviour(a, htn) {}          // tâches du problème

   protected:
       // Le monde tel que le robot le voit : '(robot-at hall)', ...
       std::vector<std::string> observe() override { return lireCapteurs(); }

       // Une action du plan : '(move hall kitchen)', '(load box1 kitchen)'...
       StepStatus execute(const HtnPlan::Action& a) override {
           commanderMoteurs(a);                   // stepFinished(ok) à la fin
           return StepStatus::Pending;
       }

       void onPlanEnd(PlanOutcome o, const std::string& raison) override {
           // Succeeded, Failed (raison) ou Cancelled
       }
   };

   class Robot : public Agent {
       void setup() override {
           auto htn = HtnPlanner::fromFiles("delivery-domain.hddl", "delivery-problem.hddl");
           addBehaviour(new Livreur(this, htn));
           addBehaviour(new SurveillerBatterie(this));    // continue de tourner
       }
   };

Le planificateur est partagé (``std::shared_ptr<const ...>``) : plusieurs
behaviours, et plusieurs agents d'un même processus, peuvent utiliser le
même.

Options
-------

``PlannerOptions``, commun aux trois classes :

.. list-table::
   :header-rows: 1
   :widths: 28 22 50

   * - Champ
     - Défaut
     - Rôle
   * - ``mode``
     - ``Offline``
     - ``Offline`` : le plan entier est calculé d'avance, puis exécuté.
       ``Online`` : avant chaque action, un nouveau plan est calculé depuis
       le monde observé, et seule sa première action est exécutée.
   * - ``replan``
     - ``OnDeviation``
     - ``Never`` : un écart ou une action ratée termine en échec.
       ``OnFailure`` : replanifier seulement si une action échoue.
       ``OnDeviation`` : replanifier aussi si le monde diffère de l'attendu.
   * - ``max_replans``
     - 5
     - Au-delà, échec (« trop de replanifications »). Les calculs du mode
       ``Online`` ne comptent pas.
   * - ``plan_time_limit_ms``
     - aucun
     - Limite de temps d'un calcul (remplace celle des options du
       planificateur).
   * - ``sim_plan_duration``
     - 0
     - Durée d'un calcul en simulation (temps virtuel), comme
       ``AsyncOptions::sim_duration``.
   * - ``label``
     - ``"plan"``
     - Nom dans les traces.
   * - ``max_concurrent``
     - 1
     - Étapes en cours au plus : voir `Étapes simultanées`_.
   * - ``sibling``
     - ``LetFinish``
     - Quand une étape échoue pendant que d'autres tournent : les laisser
       finir, ou demander leur arrêt (``CancelAll``).

Chaque classe dérivée déclare ce que son planificateur sait faire
(``PlannerCapabilities``) ; un mode qu'il ne sait pas faire termine le
behaviour en échec dès son démarrage, avec la raison.

Actions qui durent
------------------

``execute()`` ne doit pas bloquer. Il rend :

- ``StepStatus::Done`` : l'action est faite ;
- ``StepStatus::Failed`` : elle a échoué (le behaviour replanifie ou
  échoue, selon ``replan``) ;
- ``StepStatus::Pending`` : elle est en cours. Le behaviour attend, bloqué,
  sans consommer de ressources, que l'application appelle
  ``stepFinished(true)`` ou ``stepFinished(false)``, depuis n'importe quel
  thread (un autre behaviour, un rappel de pilote, un thread de travail).

Les exemples ``htn_robot`` (moteurs) et ``epistemic_meeting`` (accusé de
réception d'un message) terminent leurs actions depuis un autre behaviour.

Étapes simultanées
------------------

Avec ``max_concurrent`` supérieur à 1, une étape part dès que celles dont elle
dépend sont finies. ``ClassicalPlanBehaviour`` calcule ces dépendances lui-même
(``deorder()``, voir :doc:`planning`) ; les plans HTN et épistémiques restent
exécutés une étape à la fois, et refusent une valeur supérieure à 1.

.. code-block:: cpp

   class Flotte : public ClassicalPlanBehaviour {
   public:
       Flotte(Agent* a, std::shared_ptr<const PddlPlanner> p, PlannerOptions o)
           : ClassicalPlanBehaviour(a, p, {}, o) {}         // o.max_concurrent = 2
   protected:
       std::vector<std::string> observe() override;
       StepStatus execute(const std::string& action) override {
           const std::size_t step = currentStep();          // à garder pour la fin
           start(action, [this, step](bool ok) { stepFinished(step, ok); });
           return StepStatus::Pending;
       }
       std::vector<std::string> resources(const std::string& action) const override;
       void cancelStep(std::size_t step) override;          // arrêt demandé
   };

- ``stepFinished(étape, ok)`` dit quelle étape est finie. ``stepFinished(ok)``
  suffit quand une seule est en cours ; sinon, le plan échoue avec la raison.
- ``resources(action)`` : deux étapes qui partagent une ressource (un bras, une
  porte) ne sont jamais en cours ensemble.
- Le monde n'est observé et comparé qu'**au repos**, quand aucune étape n'est en
  cours.
- Si une étape échoue, rien de nouveau ne part. Les autres finissent, puis le
  plan est refait depuis le monde observé (ou échoue, avec ``Never``). Avec
  ``CancelAll``, ``cancelStep()`` est appelé pour chacune ; le plan attend quand
  même leur ``stepFinished()``.
- ``cancel()`` appelle aussi ``cancelStep()``, sans attendre. De même quand un
  composite arrête le plan avant sa fin (échéance d'un état de
  ``FSMBehaviour``...) : le plan finit annulé, et ``onPlanEnd()`` est appelé.
- Sans effet en mode ``Online``, qui n'exécute qu'une action par plan.

Observation qui dure
--------------------

Quand l'état du monde vient d'un autre agent, ``observe()`` ne peut pas répondre
tout de suite. Il le dit, et le plan attend sans bloquer l'agent.

.. code-block:: cpp

   std::vector<std::string> observe() override {
       askPerception();                  // un message, par exemple
       observationPending();
       return {};
   }
   // à la réponse, depuis n'importe quel thread
   behaviour->worldObserved(facts);

- Une réponse par demande. Des faits donnés alors que rien n'est attendu sont
  ignorés : ils pourraient dater d'avant l'action.
- ``cancel()`` fonctionne pendant l'attente. Il n'y a pas de délai maximal :
  c'est à l'application d'annuler si la réponse ne vient pas.
- Avec ``EpistemicPlanBehaviour``, c'est ``observed(action)`` qui appelle
  ``observationPending()`` ; il est rappelé après ``worldObserved()`` et rend
  alors l'événement vu.

Fin, annulation, FSM
--------------------

- ``onPlanEnd(issue, raison)`` est appelé une fois, à la fin ;
  ``outcome()``, ``failureReason()``, ``replans()``, ``executed()`` et
  ``currentPlan()`` restent lisibles ensuite.
- ``cancel()`` (n'importe quel thread) arrête le plan, calcul en cours
  compris : issue ``Cancelled``.
- ``exitValue()`` vaut 0 (succès), 1 (échec) ou 2 (annulé) : dans un
  ``FSMBehaviour``, il choisit la transition suivante.

Planification classique (PDDL)
------------------------------

``ClassicalPlanBehaviour`` atteint un but PDDL (celui du problème, ou des
littéraux donnés au constructeur). L'état attendu après *k* actions est le
plan rejoué depuis l'état de départ.

.. code-block:: cpp

   class Voyageur : public ClassicalPlanBehaviour {
   public:
       Voyageur(Agent* a, std::shared_ptr<const PddlPlanner> p)
           : ClassicalPlanBehaviour(a, p, {"(at d)"}) {}
   protected:
       std::vector<std::string> observe() override;           // TOUS les atomes vrais
       StepStatus execute(const std::string& action) override; // '(move a b)'
   };

- ``observe()`` rend **tous** les atomes vrais, faits statiques compris
  (``(road a b)``) : en PDDL, un atome absent est faux. Pour comparer
  autrement (ignorer des atomes non observables), redéfinir
  ``sameState()``.
- En ``Online``, le plan est recalculé en entier avant chaque action.
- S-Planner n'a pas d'annulation : un calcul en cours au moment de
  ``cancel()`` va à son terme et son résultat est ignoré (le borner avec
  ``plan_time_limit_ms``).

Planification hiérarchique (HTN)
--------------------------------

``HtnPlanBehaviour`` réalise des tâches (celles du problème, ou
``HtnPlanBehaviour::tasks({"(deliver box1 office)"})``). L'état attendu
vient de ``stateAfter`` ; après un écart, le behaviour replanifie **ce qui
reste** (``remaining``) : une tâche non commencée garde toutes ses
méthodes, une méthode commencée garde ses sous-tâches non faites.

- ``observe()`` rend les faits du problème instancié (ceux de
  ``initialState()``) ; les faits que le problème ne connaît pas sont
  ignorés par le calcul mais comptent comme un écart : redéfinir
  ``sameState()`` si besoin.
- **Engagement hiérarchique** : si le monde rend impossibles les actions
  d'une méthode déjà commencée (le colis chargé a été reposé ailleurs), ce
  qui reste n'a pas de plan (``unsolvable``). Avec ``restartIfStuck(true)``,
  le behaviour replanifie alors les tâches de départ depuis le monde
  observé. Ce n'est correct que pour des tâches que l'on peut reprendre sans
  dommage (livrer, aller quelque part), d'où le défaut ``false``.
- ``plan()`` donne le plan courant avec sa hiérarchie, ``remainingTasks()``
  ce qui reste à faire.
- Demande H-Planner 1.0.1 ou plus (une sous-tâche sans action, comme
  ``(goto kitchen)`` déjà sur place, est gardée dans ce qui reste).

Planification épistémique
-------------------------

``EpistemicPlanBehaviour`` atteint un but sur la connaissance des agents
(``([bob] (room-a))``). Son état est la **croyance de l'agent** qui le porte
(son nom EPDDL est donné au constructeur) : un ``EpistemicState``.

.. code-block:: cpp

   class Organisatrice : public EpistemicPlanBehaviour {
   public:
       Organisatrice(Agent* a, std::shared_ptr<const EpistemicPlanner> ep)
           : EpistemicPlanBehaviour(a, ep, "alice") {}
   protected:
       StepStatus execute(const std::string& action) override {
           send(informPour(action));      // 'tell_alice_bob' -> INFORM à bob
           return StepStatus::Pending;    // fini à l'accusé de réception
       }
   };

- Après chaque action réussie, la croyance suit ce que l'agent a observé :
  ``observed(action)`` rend l'événement vu (``e-tell`` ou
  ``e-tell_alice``, mis à jour par ``progress``) ; par défaut, rien de
  particulier et la croyance suit le modèle (``apply``). Une action ratée
  ne change pas la croyance.
- Une information reçue hors du plan (bob a prévenu carol lui-même) se
  reporte avec ``believe(état)`` ; à la comparaison suivante, l'écart est
  vu et le behaviour replanifie depuis la nouvelle croyance.
- L'écart est comparé par bisimulation (``EpistemicState::operator==``).
- Une observation qui contredit le modèle termine en échec, avec
  l'explication d'E-Planner.

L'exemple ``epistemic_meeting`` met quatre agents gAgent en simulation :
chaque action du plan devient un INFORM privé, et l'étape se termine à
l'accusé de réception (CONFIRM).

.. code-block:: text

    0.20 s  alice : plan tell_alice_bob tell_alice_carol
    0.20 s  alice : tell_alice_bob -> INFORM (room-a)
    0.25 s  bob : apprend (room-a) de alice
    0.30 s  alice : CONFIRM de bob
    0.30 s  alice : tell_alice_carol -> INFORM (room-a)
    0.35 s  carol : apprend (room-a) de alice
    0.40 s  alice : CONFIRM de carol
    0.40 s  alice : but atteint
             selon alice : bob sait oui, carol sait oui, dave sait si non

Traces
------

Avec ``GAGENT_LOG`` (voir :doc:`logging`), le behaviour écrit une ligne
JSON par événement, avec ``agent`` et ``label`` :

.. list-table::
   :header-rows: 1
   :widths: 25 75

   * - Événement
     - Champs
   * - ``plan_start``
     - ``mode``
   * - ``plan_ready``
     - ``steps``, ``seconds`` (durée du calcul, réelle ou virtuelle)
   * - ``step_start`` / ``step_end``
     - ``index``, ``action`` / ``ok``
   * - ``plan_deviation``
     - ``executed``
   * - ``plan_replan``
     - ``replan`` (numéro), ``executed``
   * - ``plan_end``
     - ``outcome``, ``reason``, ``executed``, ``replans``

Écrire sa classe dérivée
------------------------

Pour un autre planificateur, dériver de ``PlannerBehaviour`` et définir
``capabilities()``, ``makePlanJob()``, ``observeWorld()``, ``deviates()``,
``goalReached()`` et ``executeStep()`` (voir
``include/gagent/core/PlannerBehaviour.hpp``). Une règle :
``makePlanJob()`` est appelé sur le thread de l'agent et rend une tâche
exécutée sur un worker ; cette tâche ne doit utiliser que ce qu'elle a
capturé (des copies, un planificateur immuable), jamais l'état de l'agent.
``cancelPlanning()`` relaie ``cancel()`` au planificateur, s'il sait
s'arrêter. Pour des étapes simultanées, déclarer ``concurrent_steps`` et définir
``predecessors()`` ; ``executedSteps()`` dit quelles étapes sont faites. Pour une
observation qui dure, ``observeWorld()`` est rappelé avec ``observedFacts()``.

Exemples et tests
-----------------

.. list-table::
   :header-rows: 1
   :widths: 40 60

   * - Fichier
     - Contenu
   * - ``examples/htn_robot.cpp``
     - Un robot livreur et un collègue qui livre à sa place, en simulation
   * - ``examples/epistemic_meeting.cpp``
     - Quatre agents, plan épistémique exécuté par messages ACL
   * - ``tests/test_plan_concurrency.cpp``
     - Étapes simultanées, ressources, échecs, observation qui dure
   * - ``tests/test_classical_plan_behaviour.cpp``
     - Écart, replanification, ``Never``, ``Online``, but choisi, annulation
   * - ``tests/test_htn_plan_behaviour.cpp``
     - Idem en HTN, réparation hiérarchique, ``restartIfStuck``, actions
       ``Pending``, temps réel (threads)
   * - ``tests/test_epistemic_plan_behaviour.cpp``
     - Observation (``progress``), message perdu, information hors plan,
       observation contradictoire
