Epistemic planning with E-Planner
=================================

In a multi-agent system, changing the world is not always enough: one must
often change **what the other agents know**. Who must be told, what, in
which order, and who must **not** be? This is epistemic planning. gAgent
hands it to the **E-Planner** planner, based on dynamic epistemic logic
(DEL).

An ACL ``inform`` message is an epistemic action: it changes what its
receiver knows, and what those who see it pass, or not, believe. With
E-Planner, an agent can:

- **compute** a plan for a goal on knowledge: "bob and carol know that the
  meeting is in room A, dave does not";
- **check** a plan and learn why it fails (a step not applicable, a part of
  the goal still false);
- **follow** what each agent knows, action after action, or update its
  beliefs from what it **observed**.

This module is **optional**: the ``gagent_eplanner`` library is built only
with ``-DGAGENT_WITH_EPLANNER=ON``. The core of gAgent never depends on
E-Planner.

.. contents:: On this page
   :local:
   :depth: 1

The world in EPDDL
------------------

E-Planner reads the world in EPDDL (*Epistemic PDDL*, the language of the
epistemic track of the International Planning Competition), in three kinds
of files:

- an **action type library**: how each kind of action is perceived. A
  private message is seen by the sender and the receiver, the others notice
  nothing; a public announcement is seen by all;
- the **domain**: the events (with their preconditions) and the actions,
  with the type of each and who observes it;
- the **problem**: the agents, the initial state (often a theory: "everyone
  knows that alice knows whether ...") and the goal.

Example provided, the meeting (``examples/epddl/``): alice knows that the
meeting is in room A; bob, carol and dave do not.

.. code-block:: text

   (:action tell                                ; tell privately
       :parameters (?i ?j - agent | (/= ?i ?j))
       :action-type (private-announcement (e-tell ?i) (nil))
       :observability-conditions (:and (?i Fully) (?j Fully) (default Oblivious)))

   (:goal (and ([bob] (room-a)) ([carol] (room-a)) (not ([Kw. dave] (room-a)))))

``[bob] f``: bob believes (knows) f; ``[Kw. dave] f``: dave knows whether
f; ``<bob> f``: f is possible for bob; ``[C. All] f``: f is common
knowledge.

Installing
----------

Two ways: use the ``dist/`` kit (nothing to install), or build gAgent with
E-Planner.

With the dist/ kit
~~~~~~~~~~~~~~~~~~

A ``dist/`` kit built with the option contains ``libgagent_eplanner.so``
and its header (``dist/include/gagent/planning/EpistemicPlanner.hpp``).
E-Planner is copied into the library: **it does not need to be installed**
to use it. Go directly to `Using it in a project`_.

Building gAgent with E-Planner
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

**1. Install E-Planner.** It needs a C++17 compiler, CMake 3.16, Flex,
Bison and nlohmann/json; its tests (Catch2 v3) are not needed:

.. code-block:: bash

   sudo apt install cmake flex bison nlohmann-json3-dev
   cd E-Planner
   cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DEPLANNER_BUILD_TESTS=OFF
   cmake --build build -j
   sudo cmake --install build            # into /usr/local

Check the installation:

.. code-block:: bash

   ls /usr/local/include/eplanner/EPlanner.hpp
   ls /usr/local/lib/libeplanner.a
   ls /usr/local/lib/cmake/E-Planner/E-PlannerConfig.cmake

**2. Build gAgent with the option:**

.. code-block:: bash

   cd gAgent
   cmake -S . -B build -DGAGENT_WITH_EPLANNER=ON
   cmake --build build -j
   ctest --test-dir build -R epistemic

At configuration time, CMake prints:

.. code-block:: text

   -- gagent_eplanner : activé (E-Planner 0.9.0)

E-Planner installed somewhere other than ``/usr/local``: tell CMake with
``-DCMAKE_PREFIX_PATH=<prefix>``. The three planning modules can be built
together.

**3. Install gAgent** (optional): ``cmake --install build`` also installs
``libgagent_eplanner.so`` and ``include/gagent/planning/EpistemicPlanner.hpp``.

As with S-Planner and H-Planner, E-Planner (static library) is copied into
``libgagent_eplanner.so``: the library exports only the gAgent API, and the
header exposes no E-Planner type.

Using it in a project
---------------------

.. code-block:: cmake

   cmake_minimum_required(VERSION 3.16)
   project(my_project CXX)
   set(CMAKE_CXX_STANDARD 17)

   find_package(gAgent REQUIRED)                 # dist/: -DCMAKE_PREFIX_PATH=<path>/dist
   add_executable(my_agent main.cpp)
   target_link_libraries(my_agent gAgent::gagent_eplanner)   # gagent is included

.. code-block:: cpp

   #include <gagent/planning/EpistemicPlanner.hpp>

   gagent::planning::EpistemicLoadOptions o;
   o.library_dirs = {"examples/epddl"};          // where to find the 'messages' library
   auto ep = gagent::planning::EpistemicPlanner::fromFiles(
       {"meeting-domain.epddl", "meeting-problem.epddl"}, o);

   auto r = ep->solve();                         // tell_alice_bob, tell_alice_carol
   for (const auto& a : r.plan) std::cout << a << "\n";

The planner chooses two private messages: a public announcement
(``announce_alice``) would be shorter, but dave would hear it.
``fromSources`` loads the same files from texts, with no file on disk.

Another goal, another state
---------------------------

By default, a computation starts from the initial state of the problem and
aims at its goal. A query (``EpistemicQuery``) can change either; the goal
is an EPDDL formula:

.. code-block:: cpp

   planning::EpistemicQuery q;
   q.goal = "(and ([bob] ([carol] (room-a))) (not ([Kw. dave] (room-a))))";
   auto r = ep->solve(q);                        // tell_alice_bob, tell_bob_carol

   q.state = ep->state("(:and (room-a) ([C. All] ([Kw. alice] (room-a)))"
                       "      ([C. All] ([Kw. bob] (room-a))))");   // bob already knows
   r = ep->solve(q);

``state()`` reads a state written as an ``:init`` (with or without
``(:init ...)``), with no new grounding.

Following what the agents know
------------------------------

States are immutable values. An agent can apply the actions one by one and
query the state:

.. code-block:: cpp

   auto s = ep->initialState();
   s = ep->apply(s, "tell_alice_bob");
   ep->holds(s, "([bob] (room-a))");                     // true: bob knows
   ep->holds(s, "(not ([carol] ([bob] (room-a))))");     // true: carol saw nothing
   ep->applicableActions(s);                             // what is possible now

An agent that **observes** an event updates its own beliefs with
``progress``: what ``observer`` believes after the action, knowing that
event ``observed`` happened.

.. code-block:: cpp

   auto seen_by_bob = ep->progress(s0, "tell_alice_bob", "e-tell", "bob");

Knowledge and belief
~~~~~~~~~~~~~~~~~~~~

``[bob] f`` is a **belief**. An agent that receives information contrary to
what it believed has no possible world left: its beliefs are
**inconsistent**, and ``[bob] f`` holds for every formula ``f``. Example:
alice tells carol privately; bob, who saw nothing, believes that carol
knows nothing; then carol tells bob. Bob then "believes" both ``(room-a)``
and ``(not (room-a))``.

The planner may exploit this situation. For a goal on beliefs, require that
they stay consistent:

.. code-block:: text

   (and ([bob] (room-a)) (<bob> (room-a)))     ; bob believes room-a, and it is possible for him

Reference
---------

.. list-table::
   :header-rows: 1
   :widths: 35 65

   * - Element
     - Role
   * - ``EpistemicPlanner::fromFiles(files, loading)`` / ``fromSources``
     - Problem, domain and libraries, in any order.
       ``EpistemicLoadOptions``: ``library_dirs`` (where to look for the
       libraries cited), ``time_limit_ms``, ``memory_limit_bytes``.
       ``std::runtime_error`` ("EPDDL : ...", with the file and the line of
       each error). Immutable afterwards: every method may be called from
       several threads.
   * - ``solve(query, options)``
     - Computes a plan. Result: ``status`` (``solved``, ``unsolvable``,
       ``limit-reached``, ``cancelled``), ``stop``, ``plan`` (names
       ``tell_alice_bob``), ``seconds``, ``expanded``. Options:
       ``algorithm``, ``heuristic`` (``algorithms()``, ``heuristics()``),
       ``time_limit_ms``, ``memory_limit_bytes``, ``node_limit``, ``cancel``
       (``EpistemicCancel``). ``std::invalid_argument`` if the query is
       invalid (formula, state of another planner); never for the outcome
       of the search.
   * - ``validate(plan, query)``
     - Replays the plan and tests the goal. ``Check``: ``valid``,
       ``failed_step`` (-1 if every step applies), ``world_atoms``,
       ``false_subgoals``, ``explanation`` (in English). An action is
       written ``tell_alice_bob`` or ``(tell alice bob)``.
   * - ``initialState()``, ``state(text)``
     - The initial state of the problem; a state written as an ``:init``.
   * - ``holds(state, formula)``, ``satisfiesGoal(state)``
     - The formula holds in every designated world of the state.
   * - ``applicableActions(state)``, ``apply(state, action)``
     - The possible actions; the state after an action
       (``std::invalid_argument`` if it is not applicable).
   * - ``events(action)``, ``progress(state, action, event, observer)``
     - The events of an action (``e-tell_alice``, ``nil``); what the
       observer believes after observing the event (ground name, or domain
       name if unambiguous).
   * - ``EpistemicState``
     - ``worlds()``, ``designatedWorlds()``, ``hash()``, ``==`` (bisimilar
       states); ``describe(state)``: the worlds, their facts, the
       relations.
   * - ``goal()``, ``agents()``, ``actions()``, ``atoms()``
     - The goal of the problem (EPDDL), the names and the sizes.

Example
-------

**epistemic_check**, built with the option (and run by ``ctest``):

.. code-block:: text

   $ ./build/examples/epistemic_check
   Agents : alice bob carol dave
   But : (and ([bob] (room-a)) ([carol] (room-a)) (not ([Kw. dave] (room-a))))

   Plan calculé (solved) : tell_alice_bob tell_alice_carol

   Annonce publique : announce_alice
     -> refusé : Every step applies, but the goal is false after the last one. Subgoals still false: (not ([Kw. dave] (room-a))).

   bob parle avant de savoir : tell_bob_carol
     -> refusé : Step 1 (tell_bob_carol) is not applicable: ...

   Après tell_alice_bob : bob sait carol ne sait pas dave ne sait pas ; carol sait que bob sait : non
   Après tell_alice_carol : bob sait carol sait dave ne sait pas ; carol sait que bob sait : non
   But atteint : oui

   But (and ([bob] ([carol] (room-a))) (not ([Kw. dave] (room-a)))) (solved) : tell_alice_bob tell_bob_carol

Troubleshooting
---------------

.. list-table::
   :header-rows: 1
   :widths: 40 60

   * - Symptom
     - What to do
   * - ``Could not find a package configuration file provided by "E-Planner"``
     - E-Planner is not installed, or elsewhere: ``sudo cmake --install
       build`` in E-Planner, or ``-DCMAKE_PREFIX_PATH=<prefix>``.
   * - ``target "gAgent::gagent_eplanner" not found`` in a project
     - gAgent installed without the option: rebuild with
       ``-DGAGENT_WITH_EPLANNER=ON``, or use ``dist/``.
   * - Action type library not found when loading
     - Give its directory in ``library_dirs``, or pass the library file
       with the domain and the problem.
   * - ``... requires :negative-goals`` (or another requirement)
     - The problem must declare the requirements of its goal in
       ``:requirements`` (``:negative-goals``, ``:knowing-whether``...).
   * - A plan reaches a belief goal in an absurd way
     - Inconsistent beliefs: see `Knowledge and belief`_.
