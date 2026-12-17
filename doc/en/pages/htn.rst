Hierarchical planning (HTN) with H-Planner
==========================================

An agent is often given a **high-level task**: "deliver parcel box1 to the
office". To carry it out, it must **decompose** it into subtasks, then into
actions it knows how to execute: go to the kitchen, load the parcel, go to
the office, unload it. This is hierarchical planning (HTN, *Hierarchical
Task Network*). gAgent hands it to the **H-Planner** planner.

An agent can:

- **compute** a plan for abstract tasks, together with the hierarchy that
  produced it (which method decomposed which task);
- **check** a plan and its hierarchy, or only that a sequence of actions
  can be executed;
- **execute** the plan one action at a time and, when the observed world
  is not the one it expected, **replan what is left without giving up the
  hierarchy**: an abstract task not yet started keeps all its methods, a
  task partly done gives way to its parts not done.

This module is **optional**: the ``gagent_hplanner`` library is built only
with ``-DGAGENT_WITH_HPLANNER=ON``. The core of gAgent never depends on
H-Planner.

.. contents:: On this page
   :local:
   :depth: 1

The world in HDDL
-----------------

H-Planner reads the world from two HDDL files (*Hierarchical Domain
Definition Language*, the language of the HTN tracks of the International
Planning Competition):

- the **domain**: the **actions** (primitive tasks, with preconditions and
  effects, as in PDDL), the **abstract tasks** and the **methods** that
  decompose them into subtasks;
- the **problem**: the objects, the initial state, the **tasks to carry
  out** and, optionally, a state goal.

Example provided, delivery (``examples/hddl/``): a robot in the hall; the
hall leads to the kitchen, the office and the lab; box1 goes from the
kitchen to the office, box2 from the lab to the kitchen.

.. code-block:: lisp

   (:method m-deliver
     :parameters (?p - parcel ?from ?to - room)
     :task (deliver ?p ?to)
     :precondition (parcel-at ?p ?from)
     :ordered-subtasks (and (goto ?from) (load ?p ?from) (goto ?to) (unload ?p ?to)))

A fact, an action or a task is written ``(robot-at hall)`` or
``robot-at hall`` (upper or lower case).

Installing
----------

Two ways: use the ``dist/`` kit (nothing to install), or build gAgent with
H-Planner.

With the dist/ kit
~~~~~~~~~~~~~~~~~~

A ``dist/`` kit built with the option contains ``libgagent_hplanner.so``
and its header (``dist/include/gagent/planning/HtnPlanner.hpp``).
H-Planner is copied into the library: **it does not need to be installed**
to use it. Go directly to `Using it in a project`_.

Building gAgent with H-Planner
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

**1. Install H-Planner** (1.0.1 or later). It needs a C++20 compiler (GCC 11 or Clang 14),
CMake 3.22, Flex and Bison; its tests (Catch2 v3) are not needed:

.. code-block:: bash

   sudo apt install cmake ninja-build flex bison
   cd H-Planner
   cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DHPLANNER_BUILD_TESTS=OFF
   cmake --build build
   sudo cmake --install build            # into /usr/local

Check the installation:

.. code-block:: bash

   ls /usr/local/include/hplanner/HPlanner.hpp
   ls /usr/local/lib/libhplanner.a
   ls /usr/local/lib/cmake/H-Planner/H-PlannerConfig.cmake

**2. Build gAgent with the option:**

.. code-block:: bash

   cd gAgent
   cmake -S . -B build -DGAGENT_WITH_HPLANNER=ON
   cmake --build build -j
   ctest --test-dir build -R htn

At configuration time, CMake prints:

.. code-block:: text

   -- gagent_hplanner : activé (H-Planner 1.0.1)

H-Planner installed somewhere other than ``/usr/local``: tell CMake with
``-DCMAKE_PREFIX_PATH=<prefix>``. Both planning modules can be built
together (``-DGAGENT_WITH_SPLANNER=ON -DGAGENT_WITH_HPLANNER=ON``).

**3. Install gAgent** (optional): ``cmake --install build`` also installs
``libgagent_hplanner.so`` and ``include/gagent/planning/HtnPlanner.hpp``.

C++17 and C++20
~~~~~~~~~~~~~~~

H-Planner is written in C++20, gAgent in C++17. Only the file that makes
the bridge (``src/planning/HtnPlanner.cpp``) is compiled as C++20; the
public header ``<gagent/planning/HtnPlanner.hpp>`` is C++17 and exposes no
H-Planner type. A project that uses the module stays in C++17.

As with S-Planner, H-Planner (static library) is copied into
``libgagent_hplanner.so``: the library exports only the gAgent API, and the
H-Planner code it contains cannot mix with another copy of H-Planner loaded
by the program.

Using it in a project
---------------------

.. code-block:: cmake

   cmake_minimum_required(VERSION 3.16)
   project(my_project CXX)
   set(CMAKE_CXX_STANDARD 17)

   find_package(gAgent REQUIRED)                 # dist/: -DCMAKE_PREFIX_PATH=<path>/dist
   add_executable(my_agent main.cpp)
   target_link_libraries(my_agent gAgent::gagent_hplanner)   # gagent is included

.. code-block:: cpp

   #include <gagent/planning/HtnPlanner.hpp>

   auto htn = gagent::planning::HtnPlanner::fromFiles("domain.hddl", "problem.hddl");
   // problem built in memory: HtnPlanner::fromStrings(domain_text, problem_text)

   auto r = htn->solve();                        // the tasks of the problem
   if (r.solved())
       for (const auto& a : r.plan->steps())     // '(move hall kitchen)', ...
           std::cout << a << "\n";

Execute, observe, replan
------------------------

An agent executes the plan **one action at a time**. After each action, it
compares the observed world with the expected state; if they differ, it
replans what is left:

.. code-block:: cpp

   const planning::HtnPlan plan = *htn->solve().plan;
   std::size_t k = 0;                                   // actions done
   while (k < plan.actions.size()) {
       execute(plan.actions[k]);                        // motor, message, environment...
       ++k;
       auto observed = observe();                       // true facts, '(robot-at lab)'
       if (observed != htn->stateAfter(plan, k)) {      // a surprise
           auto r = htn->replan(plan, k, observed);     // keeps the hierarchy
           // ... go on with r.plan, from the observed state
       }
   }

``remaining(plan, k)`` gives what is left to do. In the example, once box1
is delivered, ``(deliver box2 kitchen)`` is left, whole. If the robot was
moved to the lab in the meantime, ``replan`` returns 4 actions instead of
the 6 planned; if someone already brought box2 to the kitchen, the plan is
empty and the hierarchy says why: the task is decomposed by the method
``m-delivered``.

Query: another state, other tasks
---------------------------------

By default, a computation starts from the state and the tasks written in
the problem. A query (``HtnQuery``) can change either:

.. code-block:: cpp

   planning::HtnQuery q;
   q.state   = std::vector<std::string>{"(robot-at office)", "(parcel-at box1 kitchen)",
                                        "(parcel-at box2 kitchen)"};      // true facts
   q.network = planning::HtnNetwork::sequence({"(deliver box1 office)"});  // in this order
   auto r = htn->solve(q);

A task network (``HtnNetwork``) may also be partially ordered: ``tasks``
and ``(before, after)`` pairs in ``ordering``; with no pair, H-Planner
chooses the order.

Three rules to know:

- **The state goal of the problem holds for every query.** If the problem
  has a ``:goal``, a plan is a solution only if it carries out the tasks
  **and** reaches that goal. In the example, the goal also asks for box2 in
  the kitchen: a query that delivers only box1 while box2 is in the lab is
  ``unsolvable``. For an agent that often changes tasks, write a problem
  without ``:goal``: in HTN, the tasks are enough.
- **The problem sets the space covered.** H-Planner grounds only the facts,
  actions, tasks and methods reachable from the state and the tasks of the
  problem. A query may name only those: in the example,
  ``(parcel-at box1 lab)`` does not exist (no method takes box1 to the lab)
  and is refused as unknown. For a more open world, write a problem whose
  tasks and initial state cover the situations wanted, or reload a problem
  that describes the new situation (loading a small problem takes a few
  milliseconds).
- **Static facts are not part of a state.** A fact that no action changes
  (``(connected hall kitchen)``) is set by the problem. An application that
  describes the whole world can leave them in the state with
  ``q.ignore_unknown_facts = true``: unknown facts are then ignored,
  including a fact that is true but unreachable, which the plan then does
  not take into account.

Reference
---------

.. list-table::
   :header-rows: 1
   :widths: 35 65

   * - Element
     - Role
   * - ``HtnPlanner::fromFiles(domain, problem, loading)``
     - Reads, analyses and grounds the problem once; ``std::runtime_error``
       ("HDDL : ...", with the H-Planner code, the file and the line) if the
       HDDL is invalid. ``HtnLoadOptions``: ``time_limit_ms``,
       ``memory_limit_bytes``. Immutable afterwards: every method may be
       called from several threads.
   * - ``HtnPlanner::fromStrings(domain, problem, loading)``
     - The same from two HDDL texts, without any file; errors name the sources
       ``domain`` and ``problem``. With an H-Planner that does not have
       ``fromStrings`` yet, the texts go through a temporary folder, removed
       at once.
   * - ``solve(query, options)``
     - Computes a plan. Result: ``status`` (``solved``, ``unsolvable``,
       ``limit-reached``, ``cancelled``), ``stop`` (``time``, ``memory``,
       ``nodes``, ``cancelled``), ``plan``, ``cost``, ``seconds``,
       ``expanded``. Options: ``algorithm`` (``gbfs``, ``astar``,
       ``wastar``, ``bfs``, ``dfs``), ``heuristic`` (``heuristics()``),
       ``weight``, ``time_limit_ms``, ``memory_limit_bytes``, ``node_limit``,
       ``partial_order``, ``cancel`` (``HtnCancel``, raised from another
       thread). Throws ``std::invalid_argument`` ("HTN : ...") if the query
       is invalid; never for the outcome of the search.
   * - ``HtnPlan``
     - ``actions`` (``name``, ``arguments``, ``text()``), ``roots`` (the
       initial tasks), ``decompositions`` (task, method, children);
       ``steps()``: the actions ``(pick box1 hall)`` in order; ``toIpc()``:
       the format of the HTN tracks of the IPC.
   * - ``verify(plan, query)``
     - Checks the plan **and its hierarchy**. ``Check``: ``valid``, ``code``
       (stable H-Planner code: ``verify.*``, ``plan.unreadable``),
       ``message``. ``verifyText(text)``: a plan written in the IPC format.
   * - ``verifyActions(actions, query)``
     - Checks only that a sequence of actions can be executed and reaches
       the state goal of the problem; methods are not checked. Missing
       action: code ``unknown-action``.
   * - ``stateAfter(plan, k, query)``
     - The expected state after the first ``k`` actions.
   * - ``remaining(plan, k, query)``
     - The network of what is left to do; ``std::invalid_argument`` if the
       plan is not valid from the query.
   * - ``replan(plan, k, observed, query, options)``
     - ``solve`` from the observed state and ``remaining(plan, k)``.
   * - ``initialState()``, ``initialNetwork()``, ``loadStats()``
     - The start written in the problem; the size of the ground problem and
       the loading time.

Example
-------

**htn_check**, built with the option (and run by ``ctest``): compute, read
the hierarchy, check, execute and replan.

.. code-block:: text

   $ ./build/examples/htn_check
   Problème instancié : 27 actions, 5 tâches abstraites, 27 méthodes
   Tâches à réaliser : (deliver box1 office) (deliver box2 kitchen)

   Plan calculé (solved, coût 11) : (move hall kitchen) (load box1 kitchen) ...

   Hiérarchie (format IPC) :
   ==>
   0 move hall kitchen
   ...
   root 11 12
   11 deliver box1 office -> m-deliver 13 1 14 4
   ...
   Action inconnue : (move hall kitchen) (voler box1)
     -> refusé (unknown-action) : step 1 : action inconnue '(voler box1)'

   Exécution des 5 premières actions ; état attendu : (robot-at office) (parcel-at box1 office) (parcel-at box2 lab)
   État observé (le robot a été déplacé au labo) : (robot-at lab) (parcel-at box1 office) (parcel-at box2 lab)
   Ce qui reste à faire : (deliver box2 kitchen)
   Nouveau plan (solved) : (load box2 lab) (move lab hall) (move hall kitchen) (unload box2 kitchen)

Troubleshooting
---------------

.. list-table::
   :header-rows: 1
   :widths: 40 60

   * - Symptom
     - What to do
   * - ``Could not find a package configuration file provided by "H-Planner"``
     - H-Planner is not installed, or elsewhere: ``sudo cmake --install
       build`` in H-Planner, or ``-DCMAKE_PREFIX_PATH=<prefix>``.
   * - ``CMake 3.22 or higher is required`` when building H-Planner
     - Update CMake (or build through Guix: ``guix build -f guix.scm``).
   * - ``target "gAgent::gagent_hplanner" not found`` in a project
     - gAgent installed without the option: rebuild with
       ``-DGAGENT_WITH_HPLANNER=ON``, or use ``dist/``.
   * - ``HTN : fait inconnu '...'``
     - Typo, static fact (see ``ignore_unknown_facts``), or a fact the
       problem never lets the planner reach: see `Query: another state,
       other tasks`_.
   * - ``unsolvable`` on a query that looks feasible
     - The state goal of the problem (``:goal``) also holds for the query:
       check that it can be reached, or remove it from the problem.
