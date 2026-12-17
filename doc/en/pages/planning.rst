PDDL planning with S-Planner
============================

An LLM agent often proposes a **sequence of actions**: a plan. Before
the first step is executed, gAgent can have this plan checked by a
symbolic planner, **S-Planner**. If the plan is impossible, nothing is
executed and the LLM receives the reason (which step fails, which
precondition is false, which goal is not reached). The LLM can also ask
S-Planner to compute a plan.

This is the guard of LLM agents (:doc:`python_agent`, "Guard" section)
applied to plans: **the LLM proposes, S-Planner checks, the agent
executes.**

This module is **optional**: the ``gagent_splanner`` library is only
built with ``-DGAGENT_WITH_SPLANNER=ON``. The gAgent core never depends
on S-Planner.

.. contents:: On this page
   :local:
   :depth: 1

The world in PDDL
-----------------

S-Planner reads the world from two PDDL (*Planning Domain Definition
Language*) files:

- the **domain**: the possible actions, with their preconditions (what
  must be true before) and their effects (what becomes true or false);
- the **problem**: the objects, the initial state and the goal.

Example provided, the blocks world (``examples/pddl/``): three blocks on
the table; goal: ``a`` on ``b``, and ``b`` on ``c``.

.. code-block:: lisp

   (:action stack
     :parameters (?x ?y)
     :precondition (and (holding ?x) (clear ?y))
     :effect (and (on ?x ?y) (clear ?x) (handempty) (not (holding ?x)) (not (clear ?y))))

A plan is a list of actions, written ``(pickup b)`` or ``pickup(b)``
(upper or lower case): ``(pickup b) (stack b c) (pickup a) (stack a b)``.

Installing
----------

There are two ways: use the ``dist/`` kit (nothing to install), or build
gAgent with S-Planner.

With the dist/ kit
~~~~~~~~~~~~~~~~~~

``dist/`` already contains ``libgagent_splanner.so`` and its headers
(``dist/include/gagent/planning/``). S-Planner is copied into the
library: **there is no need to install it** to use it. Go straight to
`Using it in your project`_.

Building gAgent with S-Planner
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

**1. Install S-Planner.** It builds with CMake, Flex and Bison; its
tests (Catch2 v3) are not needed:

.. code-block:: bash

   sudo apt install cmake flex bison nlohmann-json3-dev
   cd S-Planner
   cmake -S . -B build -DSPLANNER_BUILD_TESTS=OFF
   cmake --build build -j
   sudo cmake --install build            # into /usr/local

Check the installation:

.. code-block:: bash

   ls /usr/local/include/S-Planner/Planner.hpp
   ls /usr/local/lib/cmake/S-Planner/S-PlannerConfig.cmake
   s-planner examples/blocks-domain.pddl examples/blocks-problem.pddl

**2. Build gAgent with the option:**

.. code-block:: bash

   cd gAgent
   cmake -S . -B build -DGAGENT_WITH_SPLANNER=ON
   cmake --build build -j
   ctest --test-dir build -R "pddl|planner"

At configuration time, CMake prints:

.. code-block:: text

   -- gagent_splanner : activé (S-Planner 0.1.0)

If S-Planner is installed somewhere other than ``/usr/local`` (for
example with ``-DCMAKE_INSTALL_PREFIX=/opt/s-planner``), tell CMake with
``-DCMAKE_PREFIX_PATH=/opt/s-planner``.

**3. Install gAgent** (optional): ``cmake --install build`` also installs
``libgagent_splanner.so`` and ``include/gagent/planning/``.

Using it in your project
------------------------

.. code-block:: cmake

   cmake_minimum_required(VERSION 3.16)
   project(my_project CXX)
   set(CMAKE_CXX_STANDARD 17)

   find_package(gAgent REQUIRED)                 # dist/: -DCMAKE_PREFIX_PATH=<path>/dist
   add_executable(my_agent main.cpp)
   target_link_libraries(my_agent gAgent::gagent_splanner)   # gagent is included

.. code-block:: cpp

   #include <gagent/planning/PddlPlanner.hpp>

   auto pddl = gagent::planning::PddlPlanner::fromFiles("domain.pddl", "problem.pddl");

   auto plan = pddl->solve();                    // compute a plan
   auto c    = pddl->validate({"(stack b c)"});  // check a plan
   if (!c.valid) std::cout << c.message << "\n";

The ``<gagent/planning/PddlPlanner.hpp>`` header exposes no S-Planner
type: the program only needs gAgent.

In an LLM agent
~~~~~~~~~~~~~~~

.. code-block:: cpp

   class Builder : public python::LlmAgent {
       std::shared_ptr<planning::PddlPlanner> pddl_ =
           planning::PddlPlanner::fromFiles("domain.pddl", "problem.pddl");
   protected:
       void configure(python::PythonConfig& cfg) override { cfg.script = "builder.py"; }

       void declareTools(tools::ToolRegistry& tools) override {
           tools::ToolSpec exec;
           exec.name         = "execute_plan";
           exec.world_effect = true;             // checked by the guard
           exec.input_schema = R"({"type":"object","properties":{
               "plan":{"type":"array","items":{"type":"string"}}},"required":["plan"]})";
           tools.add(exec, execute);
           planning::addPlanTool(tools, pddl_);  // "pddl_plan" tool
       }
       void declareValidators(tools::ToolRegistry& tools) override {
           tools.addValidator(std::make_shared<planning::PddlPlanValidator>(pddl_));
       }
   };

Full tutorial: :doc:`../tutorials/llm_planification`.

Reference
---------

.. list-table::
   :header-rows: 1
   :widths: 35 65

   * - Item
     - Role
   * - ``PddlPlanner::fromFiles(domain, problem, loading)`` / ``fromStrings``
     - Loads and prepares the problem once; ``std::runtime_error``
       ("PDDL : ...") if the PDDL cannot be read. Immutable afterwards:
       ``validate``, ``analyze`` and ``solve`` can be called from several
       threads. ``LoadOptions``: see `Static facts`_.
   * - ``validate(plan, query)``
     - Replays the plan and checks the goal. Result: ``valid``; ``error``
       (``syntax``, ``unknown-action``, ``preconditions-false``,
       ``goal-not-reached``, or ``query`` if the state or goal is
       refused); ``failed_step`` (0 = first step); ``failed_action``;
       ``message`` (explanation); ``unsatisfied`` (false preconditions or
       unreached goals); ``state`` (state at the failure, or final
       state); ``steps_applied``; ``cost``; ``report_json``.
   * - ``analyze(plan, query)``
     - Causal analysis of a valid plan: for each step, what it provides
       (links "literal produced by step i, required by step j or by the
       goal", with the steps that threaten it) and whether it is
       **useless** (the plan stays valid without it);
       ``removableSteps()``.
   * - ``deorder(planner, start, plan)``
     - Partial order of a valid plan: for each step, the steps to finish
       before it. Any sequence that respects it is valid and leads to the
       same final state. An action with conditional effects (``when``) keeps
       its place. ``std::invalid_argument`` if the plan is not valid. With an
       S-Planner without the PDDL reading API (``S-Planner/Pddl.hpp``), a
       domain that contains a ``when`` keeps the full order.
   * - ``solve(query, options)``
     - Computes a plan. Result: ``status`` (``solved``, ``unsolvable``,
       ``limit-reached``, ``cancelled``), ``steps``, ``cost``,
       ``result_json``. Options: ``algorithm`` (``astar``, ``gbfs``,
       ``bfs``), ``heuristic`` (``hadd``, ``hmax``, ``hff``, ``blind``),
       ``time_limit_ms``, ``node_limit``. Throws
       ``std::invalid_argument`` if the query is invalid (unknown
       predicate, object or arity, badly written literal, static fact
       changed without retry: see `Static facts`_); never for the outcome
       of the search.
   * - ``PddlPlanValidator(planner, options)``
     - Guard validator (name ``pddl``). Checks the actions of the
       ``options.tool`` tool (``execute_plan``); other actions are
       accepted without examination. The plan is read from
       ``options.plan_field`` (``plan``): a list of strings, or text with
       one action per line. Refusal: the ``message`` of ``validate``.
       ``reject_removable_steps``: also refuses a valid plan that
       contains useless steps.
   * - ``addPlanTool(tools, planner, options)``
     - Adds the ``pddl_plan`` tool (long, without effect on the world);
       optional ``goal`` argument (list of literals); it returns
       ``{"status":..., "plan":[...], "cost":...}``. By default at most
       10 s per computation; ``sim_duration`` in simulation.

Query: current state and another goal
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

By default, a plan starts from the initial state and aims at the goal
written in the problem. A query (``Query``) can change either:

.. code-block:: cpp

   planning::Query q;
   q.state = std::vector<std::string>{"(on b c)", "(ontable a)", "(clear a)",
                                      "(clear b)", "(handempty)"};   // true atoms
   q.goal  = std::vector<std::string>{"(on a b)", "(not (ontable a))"};  // literals
   auto plan = pddl->solve(q);

In the validator and the tool, ``current_state`` and ``current_goal``
are functions that return these lists at the time of the check; the
``goal`` argument given by the LLM to ``pddl_plan`` replaces
``current_goal``. For the tool, these functions are called on a worker:
they must be thread-safe.

Static facts
~~~~~~~~~~~~

A fact is **static** when no action changes it, for example a road
``(road a b)``. At loading time, S-Planner discards the actions that a
static fact makes impossible: much faster on large problems, identical
search (``LoadOptions::prune_static_actions``, enabled by default).

A current state is refused by S-Planner when it gives **the other
value** to a static fact on which a discarded action depended, because
that action was never prepared. Two cases:

- **a road that opens**: an action requires ``(road a b)``, absent from
  the problem, and the current state adds it;
- **a block that is lifted**: an action requires ``(not (blocked a
  b))``, while ``(blocked a b)`` is in the problem, and the current state
  removes it.

Changing a static fact on which no discarded action depended is not a
problem: closing a road that existed, for example, keeps the prepared
action; it is simply no longer applicable.

In both refused cases, by default (``LoadOptions::retry_without_pruning``),
gAgent reloads the problem **once** without pruning and tries again: the
call is slower the first time, but it succeeds; the trace records
``pddl_unpruned_load``, and the result ``unpruned``. Without retry, the
refusal says which case it is: "Initial state adds (road a c) ..." or
"Initial state removes (blocked a b) ...".

Rule of thumb: if static facts of the domain can change in the real
world (road opened, door unlocked...), load without pruning from the
start:

.. code-block:: cpp

   planning::LoadOptions o;
   o.prune_static_actions = false;
   auto pddl = planning::PddlPlanner::fromFiles("domain.pddl", "problem.pddl", o);

An agent whose state never touches these facts has nothing to change.

Examples
--------

Two examples, built with the option (and run by ``ctest``). Their
output is in French:

**pddl_check** - without an LLM or Python: compute, check, protect a
tool.

.. code-block:: text

   $ ./build/examples/pddl_check
   Domaine "blocks", problème "tour-abc"

   Plan calculé (solved, coût 4) : (pickup b) (stack b c) (pickup a) (stack a b)
   ...
   Étapes dans le désordre : (stack b c) (pickup b)
     -> refusé (preconditions-false) : step 1 (line 1) (stack b c): not applicable: unsatisfied precondition(s) (holding b)

   Action inconnue : (voler a)
     -> refusé (unknown-action) : step 1 (line 1) (voler a): unknown action: no action named 'voler'

   Plan incomplet : (pickup b) (stack b c)
     -> refusé (goal-not-reached) : plan applied but goal not reached: unsatisfied goal(s) (on a b)
   ...
   Garde-fou, plan faux :
     ok=0 - refusé par pddl : step 1 (line 1) (stack a b): not applicable: unsatisfied precondition(s) (holding a)

**llm_planner** - an LLM agent that builds the tower under the control
of S-Planner. Without a key, a demonstration LLM makes a deliberate
mistake, then corrects itself; with ``GAGENT_LLM=anthropic`` (or
``openai``, ``ollama``), a real LLM. Walkthrough:
:doc:`../tutorials/llm_planification`.

Troubleshooting
---------------

.. list-table::
   :header-rows: 1
   :widths: 40 60

   * - Symptom
     - What to do
   * - ``Could not find a package configuration file provided by "S-Planner"``
     - S-Planner is not installed, or is installed elsewhere: ``sudo
       cmake --install build`` in S-Planner, or
       ``-DCMAKE_PREFIX_PATH=<prefix>``.
   * - ``Could NOT find Catch2`` when building S-Planner
     - ``-DSPLANNER_BUILD_TESTS=OFF`` (only the tests need Catch2 v3).
   * - ``target "gAgent::gagent_splanner" not found`` in your project
     - gAgent installed without the option: rebuild with
       ``-DGAGENT_WITH_SPLANNER=ON``, or use ``dist/``.
   * - ``libgagent_splanner.so: cannot open shared object file``
     - Library outside the search path: ``LD_LIBRARY_PATH=<...>/lib``, or
       an ``RPATH`` in your project.
   * - ``unknown action: no action named ...``
     - Action name absent from the domain, or wrong number of arguments;
       check the spelling (``(stack b c)``).
   * - ``erreur du LLM : process() takes no keyword arguments`` (OpenAI)
     - The recent ``openai`` SDK needs a recent ``brotli``; the one from
       the system package (``python3-brotli`` 1.0.9, Ubuntu 22.04) is too
       old: ``pip install --user -U brotli``.
   * - ``std::runtime_error`` "PDDL : ..." at loading time
     - Missing file ("Cannot open file: ...") or invalid PDDL: the
       message says whether it is the domain or the problem, and gives
       the line and column ("Failed to parse domain: 4.1: syntax error
       ...").
