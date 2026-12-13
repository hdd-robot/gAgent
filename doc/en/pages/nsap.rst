Simulation snapshots (NSAP)
===========================

**NSAP** (*Numbered Situation Snapshots*) save the full state of a
simulation so that you can come back to it at any time.

It is a **LIFO** stack (Last In, First Out): the last saved state is the
first one restored.

.. figure:: /figures/nsap-stack.svg
   :align: center

Use cases
---------

.. list-table::
   :widths: 30 70
   :header-rows: 1

   * - Case
     - Description
   * - **Planning backtracking**
     - Try a plan; on failure, ``pull_nsap()`` and try another one
   * - **Simulation debugging**
     - Go back to the time T when the behaviour became abnormal
   * - **Branch exploration**
     - From a state S, explore several scenarios, each starting again from S
   * - **Step-by-step replay**
     - Record each step, replay forwards/backwards
   * - **Teaching demonstration**
     - Show a simulation step by step, with the ability to go back

API
---

.. code-block:: cpp

   #include <gagent/env/Environnement.hpp>

   Environnement env;

   // Saves the current state
   // Returns the sequence number of the snapshot (= size of the stack)
   int seq = env.push_nsap();

   // Restores the most recent snapshot (LIFO)
   // Returns the remaining size, or -1 if the stack was empty
   int remaining = env.pull_nsap();

   // Lists all available snapshots: { seq -> ISO timestamp }
   std::map<int, std::string>* index = env.get_nsaps();

   // Empties the whole stack (the current state is not changed)
   env.clear_nsap();

.. note::

   ``push_nsap()`` and ``pull_nsap()`` are thread-safe: they can be
   called from an agent behaviour while the environment receives
   updates from other agents.

Example 1 - Simple rollback
---------------------------

.. code-block:: cpp

   // t0: agent1 at (10, 20)
   // ... agents move, the environment is updated through MQ ...

   env.push_nsap();    // saves t0

   // t1: agent1 at (50, 80), agent2 has appeared
   // ...

   env.push_nsap();    // saves t1

   // Back to t1
   env.pull_nsap();    // agent1 at (50,80), agent2 present

   // Back to t0
   env.pull_nsap();    // agent1 at (10,20), agent2 absent

   // Empty stack
   int r = env.pull_nsap();  // r == -1

Example 2 - Planner backtracking
--------------------------------

Scenario: a planner agent tries two strategies from the same state.

.. code-block:: cpp

   class BacktrackBehaviour : public Behaviour {
   public:
       BacktrackBehaviour(Agent* ag, Environnement* env)
           : Behaviour(ag), env_(env) {}

       void action() override
       {
           // Save the state before trying plan A
           env_->push_nsap();
           std::cout << "Trying plan A...\n";

           bool success = try_plan_A();

           if (!success) {
               std::cout << "Plan A failed -> rolling back\n";
               env_->pull_nsap();   // restores the initial state

               std::cout << "Trying plan B...\n";
               try_plan_B();
           }
       }

       bool done() override { return true; }

   private:
       Environnement* env_;

       bool try_plan_A() {
           // ... sends ACL REQUESTs to the agents ...
           // ... returns false if the goal is not reached
           return false;
       }
       void try_plan_B() {
           // ... alternative strategy ...
       }
   };

Example 3 - Scenario exploration (branches)
-------------------------------------------

From a pivot state, explore N independent scenarios.

.. code-block:: cpp

   // Save the pivot state
   env.push_nsap();

   for (int scenario = 0; scenario < 3; scenario++) {
       std::cout << "=== Scenario " << scenario << " ===\n";

       // Simulate the scenario
       run_scenario(scenario, env);

       // Print the results
       env.make_agent();
       for (auto* va : env.list_visual_agents)
           std::cout << va->id << " -> (" << va->pos_x << ", " << va->pos_y << ")\n";

       // Back to the pivot state for the next scenario
       env.pull_nsap();   // restores the pivot
       env.push_nsap();   // saves it again for the next iteration
   }

   env.pull_nsap();  // releases the last pivot

Example 4 - Step-by-step replay
-------------------------------

Record each step of a simulation in order to replay it.

.. code-block:: cpp

   // Phase 1: recording
   std::vector<int> steps;
   for (int t = 0; t < 10; t++) {
       simulate_one_step(env);
       steps.push_back(env.push_nsap());
       std::cout << "Step " << t << " saved\n";
   }

   // Print the snapshot index
   auto* idx = env.get_nsaps();
   for (auto& [seq, ts] : *idx)
       std::cout << "snap #" << seq << " @ " << ts << "\n";

   // Phase 2: step-by-step rollback
   std::cout << "\n--- Backward replay ---\n";
   while (env.pull_nsap() >= 0) {
       env.make_agent();
       std::cout << env.list_visual_agents.size() << " agents\n";
   }

Inspecting the stack
--------------------

.. code-block:: cpp

   auto* idx = env.get_nsaps();
   if (idx->empty()) {
       std::cout << "Empty stack\n";
   } else {
       std::cout << idx->size() << " snapshot(s):\n";
       for (auto& [seq, ts] : *idx)
           std::cout << "  #" << seq << " -> " << ts << "\n";
   }

   // Example output:
   //   3 snapshot(s):
   //   #0 -> 2026-03-23T21:18:16.058
   //   #1 -> 2026-03-23T21:18:16.139
   //   #2 -> 2026-03-23T21:18:17.042

Integration with neuro-symbolic planning
----------------------------------------

NSAPs are the natural **backtracking** mechanism for an HTN or PDDL
planner embedded in gAgent:

.. figure:: /figures/nsap-htn.svg
   :align: center
