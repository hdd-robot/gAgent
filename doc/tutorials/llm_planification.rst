17 ter - Un agent LLM qui planifie : PDDL et S-Planner
======================================================

Dans ce tutoriel, un agent LLM, le **constructeur**, doit empiler des blocs.
Il propose un plan ; **S-Planner vérifie** ce plan avant toute exécution.
Si le plan est faux, l'agent ne fait rien et le LLM reçoit la raison ; il
peut alors corriger, ou demander un plan à S-Planner.

L'exemple complet est dans le dépôt : ``examples/llm_planner.cpp`` (les
agents) et ``examples/llm_planner.py`` (le script du LLM). Il fonctionne
sans clé API, avec un LLM de démonstration.

Prérequis : gAgent construit avec ``-DGAGENT_WITH_SPLANNER=ON`` (voir
:doc:`../pages/planning`), et le tutoriel :doc:`llm_outils` pour les notions
d'outil et de garde-fou.

Étape 1 - Décrire le monde
--------------------------

Le monde est décrit en PDDL, dans deux fichiers (``examples/pddl/``).

Le **domaine** dit ce que le bras peut faire. Chaque action a des
préconditions (ce qui doit être vrai avant) et des effets :

.. code-block:: lisp

   (:action pickup                    ; prendre un bloc posé sur la table
     :parameters (?x)
     :precondition (and (clear ?x) (ontable ?x) (handempty))
     :effect (and (holding ?x) (not (ontable ?x)) (not (clear ?x)) (not (handempty))))

   (:action stack                     ; poser le bloc tenu sur un autre bloc
     :parameters (?x ?y)
     :precondition (and (holding ?x) (clear ?y))
     :effect (and (on ?x ?y) (clear ?x) (handempty) (not (holding ?x)) (not (clear ?y))))

(et ``putdown``, ``unstack``.) Le **problème** donne l'état de départ et le
but :

.. code-block:: lisp

   (:init (ontable a) (ontable b) (ontable c) (clear a) (clear b) (clear c) (handempty))
   (:goal (and (on a b) (on b c)))

Étape 2 - Charger le monde
--------------------------

.. code-block:: cpp

   #include <gagent/planning/PddlPlanner.hpp>

   auto pddl = planning::PddlPlanner::fromFiles("examples/pddl/blocks-domain.pddl",
                                                "examples/pddl/blocks-problem.pddl");

Le chargement se fait une fois ; l'objet est ensuite immuable. Un fichier
absent ou un PDDL invalide lève ``std::runtime_error``.

Étape 3 - L'agent LLM, ses outils et son garde-fou
--------------------------------------------------

Le constructeur hérite de ``LlmAgent``. Il a deux outils :

- ``execute_plan`` **agit sur le monde** (``world_effect``) : il passe donc
  par le garde-fou ;
- ``pddl_plan`` **calcule** un plan (fourni par gAgent, sans effet sur le
  monde).

Le garde-fou est ``PddlPlanValidator`` : il vérifie tout plan donné à
``execute_plan``.

.. code-block:: cpp

   class Constructeur : public python::LlmAgent {
   public:
       explicit Constructeur(std::shared_ptr<planning::PddlPlanner> pddl) : pddl_(std::move(pddl)) {
           setAgentName("constructeur");
       }

   protected:
       void configure(python::PythonConfig& cfg) override {
           cfg.script        = "examples/llm_planner.py";
           cfg.system_prompt =
               "Tu commandes un bras qui empile des blocs (monde PDDL "blocks" : "
               "actions pickup, putdown, stack, unstack). Pour agir, appelle l'outil "
               "execute_plan avec la liste des actions. Si le plan est refusé, lis la "
               "raison et corrige-le, ou demande un plan avec l'outil pddl_plan.";
       }

       void declareTools(tools::ToolRegistry& outils) override {
           tools::ToolSpec exec;
           exec.name         = "execute_plan";
           exec.description  = "Exécute un plan : liste d'actions PDDL, dans l'ordre";
           exec.world_effect = true;
           exec.input_schema = R"({"type":"object","properties":{
               "plan":{"type":"array","items":{"type":"string"}}},"required":["plan"]})";
           outils.add(exec, [](const std::string& args) {
               std::cout << "[constructeur] exécute le plan " << args << "\n";
               return tools::ToolResult::success(R"({"executed":true})");
           });
           planning::addPlanTool(outils, pddl_);
       }

       void declareValidators(tools::ToolRegistry& outils) override {
           outils.addValidator(std::make_shared<planning::PddlPlanValidator>(pddl_));
       }

   private:
       std::shared_ptr<planning::PddlPlanner> pddl_;
   };

Dans une vraie application, ``execute_plan`` commanderait le bras (ou
enverrait les étapes à d'autres agents) ; ici, il affiche le plan.

Étape 4 - Le script du LLM
--------------------------

Le script branche le LLM avec ``gagent_py.llm`` : il passe au LLM la
demande reçue et la liste des outils, et transforme ses demandes d'outils
en appels à l'agent C++.

.. code-block:: python

   from gagent_py.llm import Assistant, connect

   llm = connect("anthropic")          # ou "openai" / "ollama" (model=...)

   class Constructeur(Assistant):
       def on_message(self, msg):
           if msg.performative == "cancel":
               return self.delete()
           return super().on_message(msg)

   Constructeur(llm).run()

Dans l'exemple, ``GAGENT_LLM`` choisit le fournisseur ; sans elle, un LLM
de démonstration (une suite de réponses écrite d'avance) joue le rôle du
LLM et se trompe exprès au premier essai.

Étape 5 - Lancer
----------------

.. code-block:: bash

   ./build/examples/llm_planner

Sortie (LLM de démonstration ; lignes de démarrage omises) :

.. code-block:: text

   [client] demande : Construis la tour : a sur b, et b sur c.
   [llm] appelle execute_plan {"plan": ["(stack a b)", "(stack b c)"]}
   [llm] reçoit le résultat de execute_plan : erreur : refusé par pddl : step 1 (line 1) (stack a b): not applicable: unsatisfied precondition(s) (holding a)
   [llm] appelle pddl_plan {}
   [llm] reçoit le résultat de pddl_plan : {"cost": 4.0, "plan": ["(pickup b)", "(stack b c)", "(pickup a)", "(stack a b)"], "status": "solved"}
   [llm] appelle execute_plan {"plan": ["(pickup b)", "(stack b c)", "(pickup a)", "(stack a b)"]}
   [constructeur] exécute le plan {"plan":["(pickup b)","(stack b c)","(pickup a)","(stack a b)"]}
   [llm] reçoit le résultat de execute_plan : {"executed": true}
   [llm] répond : Tour construite en 4 étapes : (pickup b) (stack b c) (pickup a) (stack a b)
   [client] réponse (inform) : Tour construite en 4 étapes : (pickup b) (stack b c) (pickup a) (stack a b)

Ce qui s'est passé :

1. le LLM propose ``(stack a b)`` alors que le bras ne tient pas ``a`` ;
2. le garde-fou refuse : **rien n'est exécuté** (pas de ligne
   ``[constructeur] exécute``), et le LLM reçoit la raison ;
3. le LLM demande un plan à S-Planner (``pddl_plan``) ;
4. il propose ce plan, que le garde-fou accepte ; l'agent l'exécute.

Avec un vrai LLM :

.. code-block:: bash

   pip install anthropic && export ANTHROPIC_API_KEY=...
   GAGENT_LLM=anthropic ./build/examples/llm_planner

   GAGENT_LLM=ollama GAGENT_LLM_MODEL=llama3.1 ./build/examples/llm_planner

Le déroulé dépend alors du modèle : il peut réussir du premier coup,
corriger lui-même son plan après un refus, ou demander ``pddl_plan``. Dans
tous les cas, aucun plan faux n'est exécuté.

Étape 6 - Partir de l'état courant
----------------------------------

Le plan est vérifié depuis l'état initial du problème. Quand le monde
change (des blocs ont déjà été déplacés), on donne au validateur et à
l'outil une fonction qui rend l'état courant :

.. code-block:: cpp

   planning::PddlPlanValidator::Options o;
   o.current_state = [this] { return monde_.atomesVrais(); };   // {"(on b c)", "(clear b)", ...}
   outils.addValidator(std::make_shared<planning::PddlPlanValidator>(pddl_, o));

   planning::PlanToolOptions t;
   t.current_state = [this] { return monde_.atomesVrais(); };   // appelée sur un worker
   planning::addPlanTool(outils, pddl_, t);

La fonction de l'outil ``pddl_plan`` est appelée hors du thread de l'agent :
elle doit être sûre entre threads (un ``std::mutex`` autour de l'état, par
exemple). De même, ``current_goal`` change le but ; et le LLM peut demander
un plan vers un but intermédiaire : ``pddl_plan`` avec ``{"goal": ["(on b c)"]}``.

Si un fait qu'aucune action ne modifie (une route, une porte) peut changer
dans le monde réel, lire la section "Faits statiques" de
:doc:`../pages/planning`.

Étape 7 - Refuser les étapes inutiles
-------------------------------------

Un plan peut être valide mais contenir des actions inutiles. Avec
``reject_removable_steps``, le garde-fou le refuse aussi, en nommant ces
étapes :

.. code-block:: cpp

   planning::PddlPlanValidator::Options o;
   o.reject_removable_steps = true;
   outils.addValidator(std::make_shared<planning::PddlPlanValidator>(pddl_, o));

.. code-block:: text

   refusé par pddl : plan valide mais avec des étapes inutiles (le plan reste
   valide sans elles) : étape 1 (look a)

``pddl->analyze(plan)`` donne le détail : ce que chaque étape apporte, et à
quelle étape suivante (ou au but).

À retenir
---------

- Le LLM **propose** un plan, ``PddlPlanValidator`` le **vérifie**, l'agent
  **exécute** seulement s'il est valide.
- Un refus dit quelle étape échoue et pourquoi : le LLM peut corriger.
- ``pddl_plan`` donne au LLM un plan sûr quand il n'en trouve pas.
- Le même agent tourne en simulation, avec les échanges LLM rejoués
  (``record_path`` / ``replay_path``) : S-Planner, lui, s'exécute vraiment.

Référence et installation : :doc:`../pages/planning`.
