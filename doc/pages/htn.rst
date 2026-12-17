Planification hiérarchique (HTN) avec H-Planner
===============================================

Un agent reçoit souvent une **tâche de haut niveau** : « livrer le colis
box1 au bureau ». Pour l'accomplir, il doit la **décomposer** en
sous-tâches, puis en actions qu'il sait exécuter : aller à la cuisine,
charger le colis, aller au bureau, le décharger. C'est la planification
hiérarchique (HTN, *Hierarchical Task Network*). gAgent la confie au
planificateur **H-Planner**.

Un agent peut :

- **calculer** un plan pour des tâches abstraites, avec la hiérarchie qui
  l'a produit (quelle méthode a décomposé quelle tâche) ;
- **vérifier** un plan et sa hiérarchie, ou seulement qu'une suite
  d'actions s'exécute ;
- **exécuter** le plan action par action et, si le monde observé n'est pas
  celui qu'il attendait, **replanifier ce qui reste sans abandonner la
  hiérarchie** : une tâche abstraite non commencée garde toutes ses
  méthodes, une tâche commencée laisse la place à ses parties non faites.

Ce module est **optionnel** : la bibliothèque ``gagent_hplanner`` n'est
construite qu'avec ``-DGAGENT_WITH_HPLANNER=ON``. Le coeur de gAgent ne
dépend jamais de H-Planner.

.. contents:: Sur cette page
   :local:
   :depth: 1

Le monde en HDDL
----------------

H-Planner lit le monde dans deux fichiers HDDL (*Hierarchical Domain
Definition Language*, le langage des pistes HTN de la compétition
internationale de planification) :

- le **domaine** : les **actions** (tâches primitives, avec préconditions et
  effets, comme en PDDL), les **tâches abstraites** et les **méthodes** qui
  les décomposent en sous-tâches ;
- le **problème** : les objets, l'état initial, les **tâches à réaliser**
  et, facultatif, un but d'état.

Exemple fourni, la livraison (``examples/hddl/``) : un robot dans le hall ;
le hall dessert la cuisine, le bureau et le labo ; box1 va de la cuisine au
bureau, box2 du labo à la cuisine.

.. code-block:: lisp

   (:method m-deliver
     :parameters (?p - parcel ?from ?to - room)
     :task (deliver ?p ?to)
     :precondition (parcel-at ?p ?from)
     :ordered-subtasks (and (goto ?from) (load ?p ?from) (goto ?to) (unload ?p ?to)))

Un fait, une action ou une tâche s'écrit ``(robot-at hall)`` ou
``robot-at hall`` (majuscules ou minuscules).

Installer
---------

Deux façons de faire : utiliser le kit ``dist/`` (rien à installer), ou
construire gAgent avec H-Planner.

Avec le kit dist/
~~~~~~~~~~~~~~~~~

Un kit ``dist/`` construit avec l'option contient ``libgagent_hplanner.so``
et son en-tête (``dist/include/gagent/planning/HtnPlanner.hpp``).
H-Planner est copié dans la bibliothèque : **il n'est pas nécessaire de
l'installer** pour l'utiliser. Passer directement à `Utiliser dans son
projet`_.

Construire gAgent avec H-Planner
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

**1. Installer H-Planner** (1.0.1 ou plus). Il demande un compilateur C++20 (GCC 11 ou
Clang 14), CMake 3.22, Flex et Bison ; ses tests (Catch2 v3) ne sont pas
nécessaires :

.. code-block:: bash

   sudo apt install cmake ninja-build flex bison
   cd H-Planner
   cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DHPLANNER_BUILD_TESTS=OFF
   cmake --build build
   sudo cmake --install build            # dans /usr/local

Vérifier l'installation :

.. code-block:: bash

   ls /usr/local/include/hplanner/HPlanner.hpp
   ls /usr/local/lib/libhplanner.a
   ls /usr/local/lib/cmake/H-Planner/H-PlannerConfig.cmake

**2. Construire gAgent avec l'option :**

.. code-block:: bash

   cd gAgent
   cmake -S . -B build -DGAGENT_WITH_HPLANNER=ON
   cmake --build build -j
   ctest --test-dir build -R htn

À la configuration, CMake affiche :

.. code-block:: text

   -- gagent_hplanner : activé (H-Planner 1.0.1)

H-Planner installé ailleurs que dans ``/usr/local`` : l'indiquer à CMake
avec ``-DCMAKE_PREFIX_PATH=<préfixe>``. Les deux modules de planification
peuvent être construits ensemble (``-DGAGENT_WITH_SPLANNER=ON
-DGAGENT_WITH_HPLANNER=ON``).

**3. Installer gAgent** (facultatif) : ``cmake --install build`` installe
aussi ``libgagent_hplanner.so`` et ``include/gagent/planning/HtnPlanner.hpp``.

C++17 et C++20
~~~~~~~~~~~~~~

H-Planner est écrit en C++20, gAgent en C++17. Seul le fichier qui fait le
lien (``src/planning/HtnPlanner.cpp``) est compilé en C++20 ; l'en-tête
public ``<gagent/planning/HtnPlanner.hpp>`` est en C++17 et n'expose aucun
type de H-Planner. Un projet qui utilise le module reste en C++17.

Comme pour S-Planner, H-Planner (bibliothèque statique) est copié dans
``libgagent_hplanner.so`` : la bibliothèque n'exporte que l'API de gAgent,
et le code de H-Planner qu'elle contient ne peut pas se mélanger avec une
autre copie de H-Planner chargée par le programme.

Utiliser dans son projet
------------------------

.. code-block:: cmake

   cmake_minimum_required(VERSION 3.16)
   project(mon_projet CXX)
   set(CMAKE_CXX_STANDARD 17)

   find_package(gAgent REQUIRED)                 # dist/ : -DCMAKE_PREFIX_PATH=<chemin>/dist
   add_executable(mon_agent main.cpp)
   target_link_libraries(mon_agent gAgent::gagent_hplanner)   # gagent est inclus

.. code-block:: cpp

   #include <gagent/planning/HtnPlanner.hpp>

   auto htn = gagent::planning::HtnPlanner::fromFiles("domaine.hddl", "probleme.hddl");
   // problème fabriqué en mémoire : HtnPlanner::fromStrings(texte_domaine, texte_probleme)

   auto r = htn->solve();                        // les tâches du problème
   if (r.solved())
       for (const auto& a : r.plan->steps())     // '(move hall kitchen)', ...
           std::cout << a << "\n";

Exécuter, observer, replanifier
-------------------------------

Un agent exécute le plan **une action à la fois**. Après chaque action, il
compare le monde observé à l'état attendu ; s'ils diffèrent, il replanifie
ce qui reste :

.. code-block:: cpp

   const planning::HtnPlan plan = *htn->solve().plan;
   std::size_t k = 0;                                   // actions faites
   while (k < plan.actions.size()) {
       executer(plan.actions[k]);                       // moteur, message, environnement...
       ++k;
       auto observe = observer();                       // faits vrais, '(robot-at lab)'
       if (observe != htn->stateAfter(plan, k)) {       // une surprise
           auto r = htn->replan(plan, k, observe);      // garde la hiérarchie
           // ... continuer avec r.plan, depuis l'état observé
       }
   }

``remaining(plan, k)`` donne ce qui reste à faire. Dans l'exemple, après la
livraison de box1, il reste ``(deliver box2 kitchen)``, entière. Si le
robot a été déplacé au labo entre-temps, ``replan`` rend 4 actions au lieu
des 6 prévues ; si quelqu'un a déjà apporté box2 dans la cuisine, le plan
est vide et la hiérarchie dit pourquoi : la tâche est décomposée par la
méthode ``m-delivered``.

Requête : autre état, autres tâches
-----------------------------------

Par défaut, un calcul part de l'état et des tâches écrits dans le problème.
Une requête (``HtnQuery``) peut changer l'un ou l'autre :

.. code-block:: cpp

   planning::HtnQuery q;
   q.state   = std::vector<std::string>{"(robot-at office)", "(parcel-at box1 kitchen)",
                                        "(parcel-at box2 kitchen)"};      // faits vrais
   q.network = planning::HtnNetwork::sequence({"(deliver box1 office)"});  // dans cet ordre
   auto r = htn->solve(q);

Un réseau de tâches (``HtnNetwork``) peut aussi être partiellement ordonné :
``tasks`` et des couples ``(avant, après)`` dans ``ordering`` ; sans
couple, H-Planner choisit l'ordre.

Trois règles à connaître :

- **Le but d'état du problème vaut pour toute requête.** Si le problème a
  un ``:goal``, un plan n'est solution que s'il réalise les tâches **et**
  atteint ce but. Dans l'exemple, le but demande aussi box2 dans la
  cuisine : une requête qui ne livre que box1 alors que box2 est au labo est
  ``unsolvable``. Pour un agent qui change souvent de tâches, écrire un
  problème sans ``:goal`` : en HTN, les tâches suffisent.
- **Le problème fixe l'espace couvert.** H-Planner n'instancie que les
  faits, actions, tâches et méthodes atteignables depuis l'état et les
  tâches du problème. Une requête ne peut nommer que ceux-là : dans
  l'exemple, ``(parcel-at box1 lab)`` n'existe pas (aucune méthode ne mène
  box1 au labo) et il est refusé comme inconnu. Pour un monde plus ouvert,
  écrire un problème dont les tâches et l'état de départ couvrent les
  situations voulues, ou recharger un problème qui décrit la nouvelle
  situation (le chargement d'un petit problème prend quelques
  millisecondes).
- **Les faits statiques ne font pas partie d'un état.** Un fait qu'aucune
  action ne modifie (``(connected hall kitchen)``) est fixé par le problème.
  Une application qui décrit tout le monde peut les laisser dans l'état
  avec ``q.ignore_unknown_facts = true`` : les faits inconnus sont alors
  ignorés, y compris un fait vrai mais inatteignable, dont le plan ne tient
  alors pas compte.

Référence
---------

.. list-table::
   :header-rows: 1
   :widths: 35 65

   * - Élément
     - Rôle
   * - ``HtnPlanner::fromFiles(domaine, problème, chargement)``
     - Lit, analyse et instancie le problème une fois ; ``std::runtime_error``
       ("HDDL : ...", avec le code de H-Planner, le fichier et la ligne) si
       le HDDL est invalide. ``HtnLoadOptions`` : ``time_limit_ms``,
       ``memory_limit_bytes``. Immuable ensuite : toutes les méthodes peuvent
       être appelées depuis plusieurs threads.
   * - ``HtnPlanner::fromStrings(domaine, problème, chargement)``
     - Idem depuis deux textes HDDL, sans fichier ; les erreurs nomment les
       sources ``domain`` et ``problem``. Avec un H-Planner qui n'a pas encore
       ``fromStrings``, les textes passent par un dossier temporaire, effacé
       aussitôt.
   * - ``solve(requête, options)``
     - Calcule un plan. Résultat : ``status`` (``solved``, ``unsolvable``,
       ``limit-reached``, ``cancelled``), ``stop`` (``time``, ``memory``,
       ``nodes``, ``cancelled``), ``plan``, ``cost``, ``seconds``,
       ``expanded``. Options : ``algorithm`` (``gbfs``, ``astar``,
       ``wastar``, ``bfs``, ``dfs``), ``heuristic`` (``heuristics()``),
       ``weight``, ``time_limit_ms``, ``memory_limit_bytes``, ``node_limit``,
       ``partial_order``, ``cancel`` (``HtnCancel``, levé depuis un autre
       thread). Lève ``std::invalid_argument`` ("HTN : ...") si la requête
       est invalide ; jamais pour l'issue de la recherche.
   * - ``HtnPlan``
     - ``actions`` (``name``, ``arguments``, ``text()``), ``roots`` (les
       tâches de départ), ``decompositions`` (tâche, méthode, enfants) ;
       ``steps()`` : les actions ``(pick box1 hall)`` dans l'ordre ;
       ``toIpc()`` : le format des pistes HTN de l'IPC.
   * - ``verify(plan, requête)``
     - Vérifie le plan **et sa hiérarchie**. ``Check`` : ``valid``, ``code``
       (code stable de H-Planner : ``verify.*``, ``plan.unreadable``),
       ``message``. ``verifyText(texte)`` : un plan écrit au format de l'IPC.
   * - ``verifyActions(actions, requête)``
     - Vérifie seulement qu'une suite d'actions s'exécute et atteint le but
       d'état du problème ; les méthodes ne sont pas contrôlées. Action
       absente : code ``unknown-action``.
   * - ``stateAfter(plan, k, requête)``
     - L'état attendu après les ``k`` premières actions.
   * - ``remaining(plan, k, requête)``
     - Le réseau de ce qui reste à faire ; ``std::invalid_argument`` si le
       plan n'est pas valide depuis la requête.
   * - ``replan(plan, k, observé, requête, options)``
     - ``solve`` depuis l'état observé et ``remaining(plan, k)``.
   * - ``initialState()``, ``initialNetwork()``, ``loadStats()``
     - Le départ écrit dans le problème ; la taille du problème instancié et
       la durée du chargement.

Exemple
-------

**htn_check**, construit avec l'option (et lancé par ``ctest``) : calculer,
lire la hiérarchie, vérifier, exécuter et replanifier.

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

Dépannage
---------

.. list-table::
   :header-rows: 1
   :widths: 40 60

   * - Symptôme
     - Que faire
   * - ``Could not find a package configuration file provided by "H-Planner"``
     - H-Planner n'est pas installé, ou ailleurs : ``sudo cmake --install
       build`` dans H-Planner, ou ``-DCMAKE_PREFIX_PATH=<préfixe>``.
   * - ``CMake 3.22 or higher is required`` en construisant H-Planner
     - Mettre CMake à jour (ou construire par Guix : ``guix build -f guix.scm``).
   * - ``target "gAgent::gagent_hplanner" not found`` dans son projet
     - gAgent installé sans l'option : reconstruire avec
       ``-DGAGENT_WITH_HPLANNER=ON``, ou utiliser ``dist/``.
   * - ``HTN : fait inconnu '...'``
     - Faute de frappe, fait statique (voir ``ignore_unknown_facts``), ou fait
       que le problème ne permet jamais d'atteindre : voir `Requête : autre
       état, autres tâches`_.
   * - ``unsolvable`` sur une requête qui semble faisable
     - Le but d'état du problème (``:goal``) vaut aussi pour la requête :
       vérifier qu'il peut être atteint, ou l'enlever du problème.
