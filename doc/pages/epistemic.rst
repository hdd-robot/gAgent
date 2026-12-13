Planification épistémique avec E-Planner
========================================

Dans un système multi-agent, il ne suffit pas toujours de changer le monde :
il faut souvent changer **ce que savent les autres agents**. Qui doit être
informé, de quoi, dans quel ordre, et qui ne doit **pas** l'être ? C'est la
planification épistémique. gAgent la confie au planificateur **E-Planner**,
fondé sur la logique épistémique dynamique (DEL).

Un message ACL ``inform`` est une action épistémique : il change ce que sait
son destinataire, et ce que croient ceux qui le voient passer ou non. Avec
E-Planner, un agent peut :

- **calculer** un plan pour un but sur la connaissance : « bob et carol
  savent que la réunion est en salle A, dave ne le sait pas » ;
- **vérifier** un plan et savoir pourquoi il échoue (étape non applicable,
  partie du but encore fausse) ;
- **suivre** ce que sait chaque agent, action après action, ou mettre à jour
  ses croyances d'après ce qu'il a **observé**.

Ce module est **optionnel** : la bibliothèque ``gagent_eplanner`` n'est
construite qu'avec ``-DGAGENT_WITH_EPLANNER=ON``. Le coeur de gAgent ne
dépend jamais de E-Planner.

.. contents:: Sur cette page
   :local:
   :depth: 1

Le monde en EPDDL
-----------------

E-Planner lit le monde en EPDDL (*Epistemic PDDL*, le langage de la piste
épistémique de la compétition internationale de planification), en trois
sortes de fichiers :

- une **bibliothèque de types d'actions** : comment chaque sorte d'action
  est perçue. Un message privé est vu par l'émetteur et le destinataire, les
  autres ne remarquent rien ; une annonce publique est vue de tous ;
- le **domaine** : les événements (avec leurs préconditions) et les actions,
  avec le type de chacune et qui l'observe ;
- le **problème** : les agents, l'état initial (souvent une théorie : « tous
  savent qu'alice sait si ... ») et le but.

Exemple fourni, la réunion (``examples/epddl/``) : alice sait que la réunion
a lieu en salle A ; bob, carol et dave ne le savent pas.

.. code-block:: text

   (:action tell                                ; dire en privé
       :parameters (?i ?j - agent | (/= ?i ?j))
       :action-type (private-announcement (e-tell ?i) (nil))
       :observability-conditions (:and (?i Fully) (?j Fully) (default Oblivious)))

   (:goal (and ([bob] (room-a)) ([carol] (room-a)) (not ([Kw. dave] (room-a)))))

``[bob] f`` : bob croit (sait) f ; ``[Kw. dave] f`` : dave sait si f ;
``<bob> f`` : f est possible pour bob ; ``[C. All] f`` : f est connaissance
commune.

Installer
---------

Deux façons de faire : utiliser le kit ``dist/`` (rien à installer), ou
construire gAgent avec E-Planner.

Avec le kit dist/
~~~~~~~~~~~~~~~~~

Un kit ``dist/`` construit avec l'option contient ``libgagent_eplanner.so``
et son en-tête (``dist/include/gagent/planning/EpistemicPlanner.hpp``).
E-Planner est copié dans la bibliothèque : **il n'est pas nécessaire de
l'installer** pour l'utiliser. Passer directement à `Utiliser dans son
projet`_.

Construire gAgent avec E-Planner
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

**1. Installer E-Planner.** Il demande un compilateur C++17, CMake 3.16,
Flex, Bison et nlohmann/json ; ses tests (Catch2 v3) ne sont pas
nécessaires :

.. code-block:: bash

   sudo apt install cmake flex bison nlohmann-json3-dev
   cd E-Planner
   cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DEPLANNER_BUILD_TESTS=OFF
   cmake --build build -j
   sudo cmake --install build            # dans /usr/local

Vérifier l'installation :

.. code-block:: bash

   ls /usr/local/include/eplanner/EPlanner.hpp
   ls /usr/local/lib/libeplanner.a
   ls /usr/local/lib/cmake/E-Planner/E-PlannerConfig.cmake

**2. Construire gAgent avec l'option :**

.. code-block:: bash

   cd gAgent
   cmake -S . -B build -DGAGENT_WITH_EPLANNER=ON
   cmake --build build -j
   ctest --test-dir build -R epistemic

À la configuration, CMake affiche :

.. code-block:: text

   -- gagent_eplanner : activé (E-Planner 0.9.0)

E-Planner installé ailleurs que dans ``/usr/local`` : l'indiquer à CMake
avec ``-DCMAKE_PREFIX_PATH=<préfixe>``. Les trois modules de planification
peuvent être construits ensemble.

**3. Installer gAgent** (facultatif) : ``cmake --install build`` installe
aussi ``libgagent_eplanner.so`` et
``include/gagent/planning/EpistemicPlanner.hpp``.

Comme pour S-Planner et H-Planner, E-Planner (bibliothèque statique) est
copié dans ``libgagent_eplanner.so`` : la bibliothèque n'exporte que l'API
de gAgent, et l'en-tête n'expose aucun type de E-Planner.

Utiliser dans son projet
------------------------

.. code-block:: cmake

   cmake_minimum_required(VERSION 3.16)
   project(mon_projet CXX)
   set(CMAKE_CXX_STANDARD 17)

   find_package(gAgent REQUIRED)                 # dist/ : -DCMAKE_PREFIX_PATH=<chemin>/dist
   add_executable(mon_agent main.cpp)
   target_link_libraries(mon_agent gAgent::gagent_eplanner)   # gagent est inclus

.. code-block:: cpp

   #include <gagent/planning/EpistemicPlanner.hpp>

   gagent::planning::EpistemicLoadOptions o;
   o.library_dirs = {"examples/epddl"};          // où trouver la bibliothèque 'messages'
   auto ep = gagent::planning::EpistemicPlanner::fromFiles(
       {"meeting-domain.epddl", "meeting-problem.epddl"}, o);

   auto r = ep->solve();                         // tell_alice_bob, tell_alice_carol
   for (const auto& a : r.plan) std::cout << a << "\n";

Le planificateur choisit deux messages privés : une annonce publique
(``announce_alice``) serait plus courte, mais dave l'entendrait.
``fromSources`` charge les mêmes fichiers depuis des textes, sans fichier
sur disque.

Autre but, autre état
---------------------

Par défaut, un calcul part de l'état initial du problème et vise son but.
Une requête (``EpistemicQuery``) peut changer l'un ou l'autre ; le but est
une formule EPDDL :

.. code-block:: cpp

   planning::EpistemicQuery q;
   q.goal = "(and ([bob] ([carol] (room-a))) (not ([Kw. dave] (room-a))))";
   auto r = ep->solve(q);                        // tell_alice_bob, tell_bob_carol

   q.state = ep->state("(:and (room-a) ([C. All] ([Kw. alice] (room-a)))"
                       "      ([C. All] ([Kw. bob] (room-a))))");   // bob sait déjà
   r = ep->solve(q);

``state()`` lit un état écrit comme un ``:init`` (avec ou sans
``(:init ...)``), sans nouvelle instanciation.

Suivre ce que savent les agents
-------------------------------

Les états sont des valeurs immuables. Un agent peut appliquer les actions
une à une et interroger l'état :

.. code-block:: cpp

   auto s = ep->initialState();
   s = ep->apply(s, "tell_alice_bob");
   ep->holds(s, "([bob] (room-a))");                     // vrai : bob sait
   ep->holds(s, "(not ([carol] ([bob] (room-a))))");     // vrai : carol n'a rien vu
   ep->applicableActions(s);                             // ce qui est possible maintenant

Un agent qui **observe** un événement met à jour ses propres croyances avec
``progress`` : ce que croit ``observer`` après l'action, sachant que
l'événement ``observed`` s'est produit.

.. code-block:: cpp

   auto vu_par_bob = ep->progress(s0, "tell_alice_bob", "e-tell", "bob");

Connaissance et croyance
~~~~~~~~~~~~~~~~~~~~~~~~

``[bob] f`` est une **croyance**. Un agent qui reçoit une information
contraire à ce qu'il croyait n'a plus aucun monde possible : ses croyances
sont **incohérentes**, et ``[bob] f`` est vrai pour toute formule ``f``.
Exemple : alice le dit à carol en privé ; bob, qui n'a rien vu, croit que
carol ne sait rien ; puis carol le dit à bob. Bob « croit » alors à la fois
``(room-a)`` et ``(not (room-a))``.

Le planificateur peut exploiter cette situation. Pour un but sur les
croyances, exiger qu'elles restent cohérentes :

.. code-block:: text

   (and ([bob] (room-a)) (<bob> (room-a)))     ; bob croit room-a, et c'est possible pour lui

Référence
---------

.. list-table::
   :header-rows: 1
   :widths: 35 65

   * - Élément
     - Rôle
   * - ``EpistemicPlanner::fromFiles(fichiers, chargement)`` / ``fromSources``
     - Problème, domaine et bibliothèques, dans n'importe quel ordre.
       ``EpistemicLoadOptions`` : ``library_dirs`` (où chercher les
       bibliothèques citées), ``time_limit_ms``, ``memory_limit_bytes``.
       ``std::runtime_error`` ("EPDDL : ...", avec le fichier et la ligne de
       chaque erreur). Immuable ensuite : toutes les méthodes peuvent être
       appelées depuis plusieurs threads.
   * - ``solve(requête, options)``
     - Calcule un plan. Résultat : ``status`` (``solved``, ``unsolvable``,
       ``limit-reached``, ``cancelled``), ``stop``, ``plan`` (noms
       ``tell_alice_bob``), ``seconds``, ``expanded``. Options :
       ``algorithm``, ``heuristic`` (``algorithms()``, ``heuristics()``),
       ``time_limit_ms``, ``memory_limit_bytes``, ``node_limit``, ``cancel``
       (``EpistemicCancel``). ``std::invalid_argument`` si la requête est
       invalide (formule, état d'un autre planificateur) ; jamais pour
       l'issue de la recherche.
   * - ``validate(plan, requête)``
     - Rejoue le plan et teste le but. ``Check`` : ``valid``,
       ``failed_step`` (-1 si toutes les étapes s'appliquent),
       ``world_atoms``, ``false_subgoals``, ``explanation`` (en anglais).
       Une action s'écrit ``tell_alice_bob`` ou ``(tell alice bob)``.
   * - ``initialState()``, ``state(texte)``
     - L'état initial du problème ; un état écrit comme un ``:init``.
   * - ``holds(état, formule)``, ``satisfiesGoal(état)``
     - La formule est vraie dans tous les mondes désignés de l'état.
   * - ``applicableActions(état)``, ``apply(état, action)``
     - Les actions possibles ; l'état après une action
       (``std::invalid_argument`` si elle n'est pas applicable).
   * - ``events(action)``, ``progress(état, action, événement, observateur)``
     - Les événements d'une action (``e-tell_alice``, ``nil``) ; ce que
       croit l'observateur après avoir observé l'événement (nom instancié,
       ou nom du domaine s'il est sans ambiguïté).
   * - ``EpistemicState``
     - ``worlds()``, ``designatedWorlds()``, ``hash()``, ``==`` (états
       bisimilaires) ; ``describe(état)`` : les mondes, leurs faits, les
       relations.
   * - ``goal()``, ``agents()``, ``actions()``, ``atoms()``
     - Le but du problème (EPDDL), les noms et les tailles.

Exemple
-------

**epistemic_check**, construit avec l'option (et lancé par ``ctest``) :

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

Dépannage
---------

.. list-table::
   :header-rows: 1
   :widths: 40 60

   * - Symptôme
     - Que faire
   * - ``Could not find a package configuration file provided by "E-Planner"``
     - E-Planner n'est pas installé, ou ailleurs : ``sudo cmake --install
       build`` dans E-Planner, ou ``-DCMAKE_PREFIX_PATH=<préfixe>``.
   * - ``target "gAgent::gagent_eplanner" not found`` dans son projet
     - gAgent installé sans l'option : reconstruire avec
       ``-DGAGENT_WITH_EPLANNER=ON``, ou utiliser ``dist/``.
   * - Bibliothèque de types d'actions introuvable au chargement
     - Donner son répertoire dans ``library_dirs``, ou passer le fichier de
       la bibliothèque avec le domaine et le problème.
   * - ``... requires :negative-goals`` (ou une autre exigence)
     - Le problème doit déclarer les exigences de son but dans
       ``:requirements`` (``:negative-goals``, ``:knowing-whether``...).
   * - Un plan atteint un but de croyance de façon absurde
     - Croyances incohérentes : voir `Connaissance et croyance`_.
