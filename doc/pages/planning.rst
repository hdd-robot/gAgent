Planification PDDL avec S-Planner
=================================

Un agent LLM propose souvent une **suite d'actions** : un plan. Avant
d'exécuter la première étape, gAgent peut faire vérifier ce plan par un
planificateur symbolique, **S-Planner**. Si le plan est impossible, rien
n'est exécuté et le LLM reçoit la raison (quelle étape échoue, quelle
précondition est fausse, quel but n'est pas atteint). Le LLM peut aussi
demander à S-Planner de calculer un plan.

C'est le garde-fou des agents LLM (:doc:`python_agent`, section
"Garde-fou") appliqué aux plans : **le LLM propose, S-Planner vérifie,
l'agent exécute.**

Ce module est **optionnel** : la bibliothèque ``gagent_splanner`` n'est
construite qu'avec ``-DGAGENT_WITH_SPLANNER=ON``. Le coeur de gAgent ne
dépend jamais de S-Planner.

.. contents:: Sur cette page
   :local:
   :depth: 1

Le monde en PDDL
----------------

S-Planner lit le monde dans deux fichiers PDDL (*Planning Domain Definition
Language*) :

- le **domaine** : les actions possibles, avec leurs préconditions (ce qui
  doit être vrai avant) et leurs effets (ce qui devient vrai ou faux) ;
- le **problème** : les objets, l'état initial et le but.

Exemple fourni, le monde des blocs (``examples/pddl/``) : trois blocs sur
la table ; but : ``a`` sur ``b``, et ``b`` sur ``c``.

.. code-block:: lisp

   (:action stack
     :parameters (?x ?y)
     :precondition (and (holding ?x) (clear ?y))
     :effect (and (on ?x ?y) (clear ?x) (handempty) (not (holding ?x)) (not (clear ?y))))

Un plan est une liste d'actions, écrites ``(pickup b)`` ou ``pickup(b)``
(majuscules ou minuscules) : ``(pickup b) (stack b c) (pickup a) (stack a b)``.

Installer
---------

Deux façons de faire : utiliser le kit ``dist/`` (rien à installer), ou
construire gAgent avec S-Planner.

Avec le kit dist/
~~~~~~~~~~~~~~~~~

``dist/`` contient déjà ``libgagent_splanner.so`` et ses en-têtes
(``dist/include/gagent/planning/``). S-Planner est copié dans la
bibliothèque : **il n'est pas nécessaire de l'installer** pour l'utiliser.
Passer directement à `Utiliser dans son projet`_.

Construire gAgent avec S-Planner
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

**1. Installer S-Planner.** Il se construit avec CMake, Flex et Bison ; ses
tests (Catch2 v3) ne sont pas nécessaires :

.. code-block:: bash

   sudo apt install cmake flex bison nlohmann-json3-dev
   cd S-Planner
   cmake -S . -B build -DSPLANNER_BUILD_TESTS=OFF
   cmake --build build -j
   sudo cmake --install build            # dans /usr/local

Vérifier l'installation :

.. code-block:: bash

   ls /usr/local/include/S-Planner/Planner.hpp
   ls /usr/local/lib/cmake/S-Planner/S-PlannerConfig.cmake
   s-planner examples/blocks-domain.pddl examples/blocks-problem.pddl

**2. Construire gAgent avec l'option :**

.. code-block:: bash

   cd gAgent
   cmake -S . -B build -DGAGENT_WITH_SPLANNER=ON
   cmake --build build -j
   ctest --test-dir build -R "pddl|planner"

À la configuration, CMake affiche :

.. code-block:: text

   -- gagent_splanner : activé (S-Planner 0.1.0)

S-Planner installé ailleurs que dans ``/usr/local`` (par exemple avec
``-DCMAKE_INSTALL_PREFIX=/opt/s-planner``) : l'indiquer à CMake avec
``-DCMAKE_PREFIX_PATH=/opt/s-planner``.

**3. Installer gAgent** (facultatif) : ``cmake --install build`` installe
aussi ``libgagent_splanner.so`` et ``include/gagent/planning/``.

Utiliser dans son projet
------------------------

.. code-block:: cmake

   cmake_minimum_required(VERSION 3.16)
   project(mon_projet CXX)
   set(CMAKE_CXX_STANDARD 17)

   find_package(gAgent REQUIRED)                 # dist/ : -DCMAKE_PREFIX_PATH=<chemin>/dist
   add_executable(mon_agent main.cpp)
   target_link_libraries(mon_agent gAgent::gagent_splanner)   # gagent est inclus

.. code-block:: cpp

   #include <gagent/planning/PddlPlanner.hpp>

   auto pddl = gagent::planning::PddlPlanner::fromFiles("domaine.pddl", "probleme.pddl");

   auto plan = pddl->solve();                    // calculer un plan
   auto c    = pddl->validate({"(stack b c)"});  // vérifier un plan
   if (!c.valid) std::cout << c.message << "\n";

L'en-tête ``<gagent/planning/PddlPlanner.hpp>`` n'expose aucun type de
S-Planner : le programme n'a besoin que de gAgent.

Dans un agent LLM
~~~~~~~~~~~~~~~~~

.. code-block:: cpp

   class Constructeur : public python::LlmAgent {
       std::shared_ptr<planning::PddlPlanner> pddl_ =
           planning::PddlPlanner::fromFiles("domaine.pddl", "probleme.pddl");
   protected:
       void configure(python::PythonConfig& cfg) override { cfg.script = "constructeur.py"; }

       void declareTools(tools::ToolRegistry& outils) override {
           tools::ToolSpec exec;
           exec.name         = "execute_plan";
           exec.world_effect = true;             // contrôlé par le garde-fou
           exec.input_schema = R"({"type":"object","properties":{
               "plan":{"type":"array","items":{"type":"string"}}},"required":["plan"]})";
           outils.add(exec, executer);
           planning::addPlanTool(outils, pddl_);  // outil "pddl_plan"
       }
       void declareValidators(tools::ToolRegistry& outils) override {
           outils.addValidator(std::make_shared<planning::PddlPlanValidator>(pddl_));
       }
   };

Tutoriel complet : :doc:`../tutorials/llm_planification`.

Référence
---------

.. list-table::
   :header-rows: 1
   :widths: 35 65

   * - Élément
     - Rôle
   * - ``PddlPlanner::fromFiles(domaine, problème, chargement)`` / ``fromStrings``
     - Charge et prépare le problème une fois ; ``std::runtime_error``
       ("PDDL : ...") si le PDDL est illisible. Immuable ensuite :
       ``validate``, ``analyze`` et ``solve`` peuvent être appelés depuis
       plusieurs threads. ``LoadOptions`` : voir `Faits statiques`_.
   * - ``validate(plan, requête)``
     - Rejoue le plan et vérifie le but. Résultat : ``valid`` ; ``error``
       (``syntax``, ``unknown-action``, ``preconditions-false``,
       ``goal-not-reached``, ou ``query`` si l'état ou le but est refusé) ;
       ``failed_step`` (0 = première étape) ; ``failed_action`` ;
       ``message`` (explication) ; ``unsatisfied`` (préconditions fausses ou
       buts non atteints) ; ``state`` (état au moment de l'échec, ou état
       final) ; ``steps_applied`` ; ``cost`` ; ``report_json``.
   * - ``analyze(plan, requête)``
     - Analyse causale d'un plan valide : pour chaque étape, ce qu'elle
       apporte (liens "littéral produit par l'étape i, requis par l'étape
       j ou par le but", avec les étapes qui le menacent) et si elle est
       **inutile** (le plan reste valide sans elle) ; ``removableSteps()``.
   * - ``deorder(planificateur, départ, plan)``
     - Ordre partiel d'un plan valide : pour chaque étape, celles à finir
       avant. Toute suite qui le respecte est valide et mène au même état
       final. Une action à effets conditionnels (``when``) garde sa place.
       ``std::invalid_argument`` si le plan n'est pas valide. Avec un
       S-Planner sans l'API de lecture PDDL (``S-Planner/Pddl.hpp``), un
       domaine qui contient un ``when`` garde l'ordre complet.
   * - ``solve(requête, options)``
     - Calcule un plan. Résultat : ``status`` (``solved``, ``unsolvable``,
       ``limit-reached``, ``cancelled``), ``steps``, ``cost``,
       ``result_json``. Options : ``algorithm`` (``astar``, ``gbfs``,
       ``bfs``), ``heuristic`` (``hadd``, ``hmax``, ``hff``, ``blind``),
       ``time_limit_ms``, ``node_limit``. Lève ``std::invalid_argument`` si
       la requête est invalide (prédicat, objet ou arité inconnus, littéral
       mal écrit, fait statique changé sans relance : voir `Faits
       statiques`_) ; jamais pour
       l'issue de la recherche.
   * - ``PddlPlanValidator(planner, options)``
     - Validateur du garde-fou (nom ``pddl``). Contrôle les actions de
       l'outil ``options.tool`` (``execute_plan``) ; les autres sont
       acceptées sans examen. Plan lu dans ``options.plan_field``
       (``plan``) : liste de chaînes, ou texte d'une action par ligne.
       Refus : le ``message`` de ``validate``. ``reject_removable_steps`` :
       refuse aussi un plan valide qui contient des étapes inutiles.
   * - ``addPlanTool(outils, planner, options)``
     - Ajoute l'outil ``pddl_plan`` (long, sans effet sur le monde) ;
       argument facultatif ``goal`` (liste de littéraux) ; il rend
       ``{"status":..., "plan":[...], "cost":...}``. Par défaut 10 s au plus par
       calcul ; ``sim_duration`` en simulation.

Requête : état courant et autre but
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Par défaut, un plan part de l'état initial et vise le but écrits dans le
problème. Une requête (``Query``) peut changer l'un ou l'autre :

.. code-block:: cpp

   planning::Query q;
   q.state = std::vector<std::string>{"(on b c)", "(ontable a)", "(clear a)",
                                      "(clear b)", "(handempty)"};   // atomes vrais
   q.goal  = std::vector<std::string>{"(on a b)", "(not (ontable a))"};  // littéraux
   auto plan = pddl->solve(q);

Dans le validateur et l'outil, ``current_state`` et ``current_goal`` sont
des fonctions qui rendent ces listes au moment du contrôle ; l'argument
``goal`` donné par le LLM à ``pddl_plan`` remplace ``current_goal``. Pour
l'outil, ces fonctions sont appelées sur un worker : elles doivent être
sûres entre threads.

Faits statiques
~~~~~~~~~~~~~~~

Un fait est **statique** quand aucune action ne le modifie, par exemple une
route ``(road a b)``. Au chargement, S-Planner écarte les actions qu'un fait
statique rend impossibles : beaucoup plus rapide sur les gros problèmes,
recherche identique (``LoadOptions::prune_static_actions``, activé par
défaut).

Un état courant est refusé par S-Planner quand il donne **l'autre valeur** à
un fait statique dont dépendait une action écartée, car cette action n'a
jamais été préparée. Deux cas :

- **une route qui s'ouvre** : une action exige ``(road a b)``, absent du
  problème, et l'état courant l'ajoute ;
- **un blocage qui se lève** : une action exige ``(not (blocked a b))``,
  alors que ``(blocked a b)`` est dans le problème, et l'état courant le
  retire.

Changer un fait statique dont aucune action écartée ne dépendait ne pose pas
de problème : fermer une route qui existait, par exemple, laisse l'action
préparée ; elle n'est simplement plus applicable.

Dans les deux cas refusés, par défaut (``LoadOptions::retry_without_pruning``),
gAgent recharge **une fois** le problème sans élagage et recommence : l'appel
est plus lent la première fois, mais il réussit ; la trace note
``pddl_unpruned_load``, et le résultat ``unpruned``. Sans relance, le refus
dit lequel : "Initial state adds (road a c) ..." ou "Initial state removes
(blocked a b) ...".

Règle pratique : si des faits statiques du domaine peuvent changer dans le
monde réel (route ouverte, porte débloquée...), charger directement sans
élagage :

.. code-block:: cpp

   planning::LoadOptions o;
   o.prune_static_actions = false;
   auto pddl = planning::PddlPlanner::fromFiles("domaine.pddl", "probleme.pddl", o);

Un agent dont l'état ne touche jamais ces faits n'a rien à changer.

Exemples
--------

Deux exemples, construits avec l'option (et lancés par ``ctest``) :

**pddl_check** - sans LLM ni Python : calculer, vérifier, protéger un outil.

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

**llm_planner** - un agent LLM qui construit la tour, sous le contrôle de
S-Planner. Sans clé, un LLM de démonstration se trompe exprès, puis se
corrige ; avec ``GAGENT_LLM=anthropic`` (ou ``openai``, ``ollama``), un
vrai LLM. Déroulé : :doc:`../tutorials/llm_planification`.

Dépannage
---------

.. list-table::
   :header-rows: 1
   :widths: 40 60

   * - Symptôme
     - Que faire
   * - ``Could not find a package configuration file provided by "S-Planner"``
     - S-Planner n'est pas installé, ou ailleurs : ``sudo cmake --install
       build`` dans S-Planner, ou ``-DCMAKE_PREFIX_PATH=<préfixe>``.
   * - ``Could NOT find Catch2`` en construisant S-Planner
     - ``-DSPLANNER_BUILD_TESTS=OFF`` (les tests seuls demandent Catch2 v3).
   * - ``target "gAgent::gagent_splanner" not found`` dans son projet
     - gAgent installé sans l'option : reconstruire avec
       ``-DGAGENT_WITH_SPLANNER=ON``, ou utiliser ``dist/``.
   * - ``libgagent_splanner.so: cannot open shared object file``
     - Bibliothèque hors du chemin de recherche : ``LD_LIBRARY_PATH=<...>/lib``,
       ou un ``RPATH`` dans son projet.
   * - ``unknown action: no action named ...``
     - Nom d'action absent du domaine, ou mauvais nombre d'arguments ; vérifier
       l'écriture (``(stack b c)``).
   * - ``erreur du LLM : process() takes no keyword arguments`` (OpenAI)
     - Le SDK ``openai`` récent demande un ``brotli`` récent ; celui du
       paquet système (``python3-brotli`` 1.0.9, Ubuntu 22.04) est trop
       ancien : ``pip install --user -U brotli``.
   * - ``std::runtime_error`` "PDDL : ..." au chargement
     - Fichier absent ("Cannot open file: ...") ou PDDL invalide : le
       message dit si c'est le domaine ou le problème, et donne la ligne et
       la colonne ("Failed to parse domain: 4.1: syntax error ...").
