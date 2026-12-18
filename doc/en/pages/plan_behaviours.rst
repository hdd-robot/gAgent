Agents that plan: PlannerBehaviour
==================================

The planning modules (:doc:`planning`, :doc:`htn`, :doc:`epistemic`)
compute and check plans. Plans still have to be **followed**: execute the
actions one by one, observe the world, notice a surprise, replan, without
blocking the agent's other behaviours during a computation, and stop
cleanly when needed.

``PlannerBehaviour`` does this loop once and for all. It is a **behaviour
like any other**: an agent adds it with ``addBehaviour``, next to its other
behaviours, or makes it a state of an ``FSMBehaviour``. The application
writes only two methods: **observe** the world and **execute** an action.

.. contents:: On this page
   :local:
   :depth: 1

Three classes, one loop
-----------------------

.. code-block:: text

   PlannerBehaviour                 libgagent: the loop, no planner
     ├── ClassicalPlanBehaviour     gagent_splanner (PDDL, S-Planner)
     ├── HtnPlanBehaviour           gagent_hplanner (HTN, H-Planner)
     └── EpistemicPlanBehaviour     gagent_eplanner (epistemic, E-Planner)

- ``PlannerBehaviour`` (gAgent core): life cycle, modes, computation off
  the agent thread (``runAsync``), cancellation, traces. It depends on no
  planner.
- The **derived class** (in the planner's module) says what "plan",
  "expected state", "deviation" and "goal reached" mean for that planner.
- The **application** derives from one of the three and writes
  ``observe()`` and ``execute()``.

Each derived class is built only with its module's option
(``-DGAGENT_WITH_SPLANNER=ON``, ``-DGAGENT_WITH_HPLANNER=ON``,
``-DGAGENT_WITH_EPLANNER=ON``) and links with the module's library.

The cycle
---------

.. code-block:: text

            ┌──────────────────────────────────────────────┐
            v                                              │ deviation: replan
   OBSERVE ──> PLAN ──────> EXECUTE one step ──────> OBSERVE, COMPARE
              (runAsync)     (may last: Pending)          │
                   │                                      │ plan done, goal reached
                   └── no plan, limit ──> FAILURE         └──> SUCCESS

1. At start, the behaviour observes the world; if the goal already holds,
   it ends in success without computing anything.
2. The plan is computed off the agent thread: the other behaviours keep
   running (messages, sensors...).
3. Each action is handed to ``execute()``. Then the world is observed and
   compared with the state the plan predicted.
4. On a deviation or a failed action, depending on the chosen policy, the
   behaviour replans from the observed world; otherwise it moves to the
   next action.

Example: a delivery robot
-------------------------

The delivery domain of :doc:`htn`: the robot must deliver box1 to the
office and box2 to the kitchen.

.. code-block:: cpp

   #include <gagent/planning/HtnPlanBehaviour.hpp>

   using namespace gagent;
   using namespace gagent::planning;

   class Courier : public HtnPlanBehaviour {
   public:
       Courier(Agent* a, std::shared_ptr<const HtnPlanner> htn)
           : HtnPlanBehaviour(a, htn) {}          // the problem's tasks

   protected:
       // The world as the robot sees it: '(robot-at hall)', ...
       std::vector<std::string> observe() override { return readSensors(); }

       // An action of the plan: '(move hall kitchen)', '(load box1 kitchen)'...
       StepStatus execute(const HtnPlan::Action& a) override {
           driveMotors(a);                        // stepFinished(ok) when done
           return StepStatus::Pending;
       }

       void onPlanEnd(PlanOutcome o, const std::string& reason) override {
           // Succeeded, Failed (reason) or Cancelled
       }
   };

   class Robot : public Agent {
       void setup() override {
           auto htn = HtnPlanner::fromFiles("delivery-domain.hddl", "delivery-problem.hddl");
           addBehaviour(new Courier(this, htn));
           addBehaviour(new WatchBattery(this));          // keeps running
       }
   };

The planner is shared (``std::shared_ptr<const ...>``): several behaviours,
and several agents of one process, can use the same one.

Options
-------

``PlannerOptions``, common to the three classes:

.. list-table::
   :header-rows: 1
   :widths: 28 22 50

   * - Field
     - Default
     - Role
   * - ``mode``
     - ``Offline``
     - ``Offline``: the whole plan is computed beforehand, then executed.
       ``Online``: before each action, a new plan is computed from the
       observed world, and only its first action is executed.
   * - ``replan``
     - ``OnDeviation``
     - ``Never``: a deviation or a failed action ends in failure.
       ``OnFailure``: replan only when an action fails.
       ``OnDeviation``: also replan when the world differs from what was expected.
   * - ``max_replans``
     - 5
     - Beyond it, failure ("trop de replanifications"). The computations
       of ``Online`` mode do not count.
   * - ``plan_time_limit_ms``
     - none
     - Time limit of one computation (overrides the planner's options).
   * - ``sim_plan_duration``
     - 0
     - Duration of a computation in simulation (virtual time), like
       ``AsyncOptions::sim_duration``.
   * - ``label``
     - ``"plan"``
     - Name in the traces.
   * - ``max_concurrent``
     - 1
     - Steps under way at most: see `Concurrent steps`_.
   * - ``sibling``
     - ``LetFinish``
     - When a step fails while others run: let them finish, or ask them to
       stop (``CancelAll``).

Each derived class declares what its planner can do
(``PlannerCapabilities``); a mode the planner cannot do ends the behaviour
in failure as soon as it starts, with the reason.

Actions that last
-----------------

``execute()`` must not block. It returns:

- ``StepStatus::Done``: the action is done;
- ``StepStatus::Failed``: it failed (the behaviour replans or fails,
  depending on ``replan``);
- ``StepStatus::Pending``: it is under way. The behaviour waits, blocked,
  using no resources, until the application calls ``stepFinished(true)``
  or ``stepFinished(false)``, from any thread (another behaviour, a driver
  callback, a worker thread).

The ``htn_robot`` (motors) and ``epistemic_meeting`` (acknowledgement of a
message) examples finish their actions from another behaviour.

Concurrent steps
----------------

With ``max_concurrent`` above 1, a step starts as soon as the steps it depends on
are finished. ``ClassicalPlanBehaviour`` computes these dependencies itself
(``deorder()``, see :doc:`planning`); HTN and epistemic plans still run one step
at a time, and refuse a value above 1.

.. code-block:: cpp

   class Fleet : public ClassicalPlanBehaviour {
   public:
       Fleet(Agent* a, std::shared_ptr<const PddlPlanner> p, PlannerOptions o)
           : ClassicalPlanBehaviour(a, p, {}, o) {}         // o.max_concurrent = 2
   protected:
       std::vector<std::string> observe() override;
       StepStatus execute(const std::string& action) override {
           const std::size_t step = currentStep();          // keep it for the end
           start(action, [this, step](bool ok) { stepFinished(step, ok); });
           return StepStatus::Pending;
       }
       std::vector<std::string> resources(const std::string& action) const override;
       void cancelStep(std::size_t step) override;          // asked to stop
   };

- ``stepFinished(step, ok)`` says which step is finished. ``stepFinished(ok)`` is
  enough when only one is under way; otherwise the plan fails with the reason.
- ``resources(action)``: two steps that share a resource (an arm, a door) are
  never under way together.
- The world is observed and compared only **at rest**, when no step is under way.
- If a step fails, nothing new starts. The others finish, then the plan is
  computed again from the observed world (or fails, with ``Never``). With
  ``CancelAll``, ``cancelStep()`` is called for each of them; the plan still waits
  for their ``stepFinished()``.
- ``cancel()`` also calls ``cancelStep()``, without waiting. The same happens
  when a composite stops the plan before its end (timeout of an
  ``FSMBehaviour`` state...): the plan ends cancelled, and ``onPlanEnd()`` is
  called.
- No effect in ``Online`` mode, which runs a single action per plan.

Observation that lasts
----------------------

When the state of the world comes from another agent, ``observe()`` cannot answer
at once. It says so, and the plan waits without blocking the agent.

.. code-block:: cpp

   std::vector<std::string> observe() override {
       askPerception();                  // a message, for example
       observationPending();
       return {};
   }
   // when the answer comes, from any thread
   behaviour->worldObserved(facts);

- One answer per request. Facts given while nothing is awaited are ignored: they
  could be older than the action.
- ``cancel()`` works while waiting. There is no maximum delay: the application
  cancels if the answer does not come.
- With ``EpistemicPlanBehaviour``, ``observed(action)`` is what calls
  ``observationPending()``; it is called again after ``worldObserved()`` and then
  returns the event seen.

End, cancellation, FSM
----------------------

- ``onPlanEnd(outcome, reason)`` is called once, at the end;
  ``outcome()``, ``failureReason()``, ``replans()``, ``executed()`` and
  ``currentPlan()`` stay readable afterwards.
- ``cancel()`` (any thread) stops the plan, including a computation under
  way: outcome ``Cancelled``.
- ``exitValue()`` is 0 (success), 1 (failure) or 2 (cancelled): in an
  ``FSMBehaviour``, it chooses the next transition.

Classical planning (PDDL)
-------------------------

``ClassicalPlanBehaviour`` reaches a PDDL goal (the problem's, or literals
given to the constructor). The state expected after *k* actions is the plan
replayed from the starting state.

.. code-block:: cpp

   class Traveller : public ClassicalPlanBehaviour {
   public:
       Traveller(Agent* a, std::shared_ptr<const PddlPlanner> p)
           : ClassicalPlanBehaviour(a, p, {"(at d)"}) {}
   protected:
       std::vector<std::string> observe() override;           // ALL true atoms
       StepStatus execute(const std::string& action) override; // '(move a b)'
   };

- ``observe()`` returns **all** the true atoms, static facts included
  (``(road a b)``): in PDDL, a missing atom is false. To compare otherwise
  (ignore atoms that cannot be observed), override ``sameState()``.
- In ``Online`` mode, the whole plan is computed again before each action.
- S-Planner cannot be cancelled: a computation under way when ``cancel()``
  is called runs to its end and its result is ignored (bound it with
  ``plan_time_limit_ms``).

Hierarchical planning (HTN)
---------------------------

``HtnPlanBehaviour`` carries out tasks (the problem's, or
``HtnPlanBehaviour::tasks({"(deliver box1 office)"})``). The expected state
comes from ``stateAfter``; after a deviation, the behaviour replans **what
is left** (``remaining``): a task not started keeps all its methods, a
method under way keeps its subtasks not done.

- ``observe()`` returns the facts of the ground problem (those of
  ``initialState()``); facts the problem does not know are ignored by the
  computation but count as a deviation: override ``sameState()`` if needed.
- **Hierarchical commitment**: if the world makes the actions of a method
  under way impossible (the loaded parcel was put down elsewhere), what is
  left has no plan (``unsolvable``). With ``restartIfStuck(true)``, the
  behaviour then replans the starting tasks from the observed world. This
  is correct only for tasks that can be resumed without harm (delivering,
  going somewhere), hence the ``false`` default.
- ``plan()`` gives the current plan with its hierarchy, ``remainingTasks()``
  what is left to do.
- Requires H-Planner 1.0.1 or later (a subtask without actions, like
  ``(goto kitchen)`` when already there, is kept in what is left).

Epistemic planning
------------------

``EpistemicPlanBehaviour`` reaches a goal on what agents know
(``([bob] (room-a))``). Its state is the **belief of the agent** that runs
it (its EPDDL name is given to the constructor): an ``EpistemicState``.

.. code-block:: cpp

   class Organiser : public EpistemicPlanBehaviour {
   public:
       Organiser(Agent* a, std::shared_ptr<const EpistemicPlanner> ep)
           : EpistemicPlanBehaviour(a, ep, "alice") {}
   protected:
       StepStatus execute(const std::string& action) override {
           send(informFor(action));       // 'tell_alice_bob' -> INFORM to bob
           return StepStatus::Pending;    // done on acknowledgement
       }
   };

- After each successful action, the belief follows what the agent
  observed: ``observed(action)`` returns the event seen (``e-tell`` or
  ``e-tell_alice``, updated by ``progress``); by default, nothing special
  and the belief follows the model (``apply``). A failed action does not
  change the belief.
- Information received outside the plan (bob told carol himself) is
  reported with ``believe(state)``; at the next comparison the deviation
  is seen and the behaviour replans from the new belief.
- Deviations are compared by bisimulation (``EpistemicState::operator==``).
- An observation that contradicts the model ends in failure, with
  E-Planner's explanation.

The ``epistemic_meeting`` example runs four gAgent agents in simulation:
each action of the plan becomes a private INFORM, and the step ends on the
acknowledgement (CONFIRM).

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

With ``GAGENT_LOG`` (see :doc:`logging`), the behaviour writes one JSON
line per event, with ``agent`` and ``label``:

.. list-table::
   :header-rows: 1
   :widths: 25 75

   * - Event
     - Fields
   * - ``plan_start``
     - ``mode``
   * - ``plan_ready``
     - ``steps``, ``seconds`` (computation time, real or virtual)
   * - ``step_start`` / ``step_end``
     - ``index``, ``action`` / ``ok``
   * - ``plan_deviation``
     - ``executed``
   * - ``plan_replan``
     - ``replan`` (number), ``executed``
   * - ``plan_end``
     - ``outcome``, ``reason``, ``executed``, ``replans``

Writing your own derived class
------------------------------

For another planner, derive from ``PlannerBehaviour`` and define
``capabilities()``, ``makePlanJob()``, ``observeWorld()``, ``deviates()``,
``goalReached()`` and ``executeStep()`` (see
``include/gagent/core/PlannerBehaviour.hpp``). One rule: ``makePlanJob()``
is called on the agent thread and returns a job run on a worker; that job
must use only what it captured (copies, an immutable planner), never the
agent's state. ``cancelPlanning()`` passes ``cancel()`` on to the planner,
if it can stop. For concurrent steps, declare ``concurrent_steps`` and define
``predecessors()``; ``executedSteps()`` says which steps are done. For an
observation that lasts, ``observeWorld()`` is called again with
``observedFacts()``.

Examples and tests
------------------

.. list-table::
   :header-rows: 1
   :widths: 40 60

   * - File
     - Content
   * - ``examples/htn_robot.cpp``
     - A delivery robot and a colleague who delivers in its place, in simulation
   * - ``examples/epistemic_meeting.cpp``
     - Four agents, an epistemic plan executed through ACL messages
   * - ``tests/test_plan_concurrency.cpp``
     - Concurrent steps, resources, failures, observation that lasts
   * - ``tests/test_classical_plan_behaviour.cpp``
     - Deviation, replanning, ``Never``, ``Online``, chosen goal, cancellation
   * - ``tests/test_htn_plan_behaviour.cpp``
     - The same in HTN, hierarchical repair, ``restartIfStuck``, ``Pending``
       actions, real time (threads)
   * - ``tests/test_epistemic_plan_behaviour.cpp``
     - Observation (``progress``), lost message, information outside the
       plan, contradictory observation
