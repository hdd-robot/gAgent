17 bis — Outils et garde-fou : le LLM propose, l'agent vérifie
================================================================

Un LLM raisonne bien en langage naturel, mais il peut se tromper avec
assurance : inventer une action impossible, oublier une étape, dépasser une
limite. Dans un système multi-agent, une telle erreur se propage : un
message envoyé ne se rattrape pas.

gAgent sépare donc trois rôles :

.. code-block:: text

   LLM : « je veux faire X »            (il propose)
           │
           ▼
   Validateurs de l'agent : X est-il correct ?   (ils vérifient)
           │
      oui ─┴─ non
      │        │
      ▼        ▼
   l'agent     rien n'est fait ; le LLM reçoit la raison
   exécute X   et peut proposer autre chose

Ce tutoriel construit pas à pas un **coordinateur** piloté par un LLM, qui
confie des tâches à des exécutants. Il dispose d'un outil ``assign`` ; un
validateur refuse de confier plus de deux tâches à un même exécutant.

Étape 1 — Un agent LLM
----------------------

Un agent LLM est un agent gAgent : on hérite de ``python::LlmAgent`` et on
indique le script Python qui parle au LLM.

.. code-block:: cpp

   #include <gagent/python/LlmAgent.hpp>
   #include <nlohmann/json.hpp>      // ou toute autre bibliothèque JSON
   using namespace gagent;

   class Coordinateur : public python::LlmAgent {
   public:
       Coordinateur() { setAgentName("coordinateur"); }

   protected:
       void configure(python::PythonConfig& cfg) override {
           cfg.script        = "coordinateur.py";
           cfg.system_prompt = "Tu répartis des tâches entre les exécutants A et B. "
                               "Utilise l'outil assign.";
       }
       // étapes 2 et 3 ci-dessous
   };

Étape 2 — Un outil
------------------

Un outil est une fonction C++ que le LLM peut demander d'exécuter. On le
décrit (nom, description, schéma JSON des arguments, au format des outils
MCP) et on le marque ``world_effect`` : il agit sur le monde, il passera
donc par le garde-fou.

.. code-block:: cpp

       std::map<std::string, int> charge_;   // tâches confiées, par exécutant

       void declareTools(tools::ToolRegistry& outils) override {
           tools::ToolSpec assign;
           assign.name         = "assign";
           assign.description  = "Confie une tâche à un exécutant (A ou B)";
           assign.world_effect = true;
           assign.input_schema = R"({"type":"object",
               "properties":{"task":{"type":"string"},"worker":{"type":"string"}},
               "required":["task","worker"]})";

           outils.add(assign, [this](const std::string& args) {
               auto a = nlohmann::json::parse(args);
               ++charge_[a["worker"]];
               // ... envoyer la tâche à l'exécutant (message ACL, protocole Propose…)
               return tools::ToolResult::success(R"({"ok":true})");
           });
       }

Avant d'appeler la fonction, gAgent vérifie que les arguments forment un
objet JSON, que ``task`` et ``worker`` sont présents et que ce sont des
chaînes. Sinon, le LLM reçoit l'erreur (« argument manquant : worker ») et
peut corriger son appel.

Étape 3 — Le garde-fou
----------------------

Un validateur est une règle de l'application. Il voit l'action proposée
(agent, outil, arguments) et répond « accepte » ou « refuse, parce que… ».

.. code-block:: cpp

       void declareValidators(tools::ToolRegistry& outils) override {
           outils.addValidator(std::make_shared<tools::FunctionValidator>(
               "capacite", [this](const tools::ProposedAction& a) {
                   if (a.tool != "assign") return tools::Verdict::accept();
                   const std::string qui = nlohmann::json::parse(a.args_json)["worker"];
                   if (charge_[qui] >= 2)
                       return tools::Verdict::reject(qui + " a déjà deux tâches");
                   return tools::Verdict::accept();
               }));
       }

Un refus empêche l'exécution : la fonction de l'outil n'est pas appelée.
Plusieurs validateurs peuvent être ajoutés ; ils sont consultés dans
l'ordre, le premier refus l'emporte, et un validateur qui lève une
exception refuse.

Étape 4 — Le script : brancher un LLM
-------------------------------------

Côté Python, ``gagent_py.llm`` fait la traduction avec le LLM choisi :
il lui passe la liste des outils, transforme ses demandes en appels
d'outils, lui renvoie les résultats et répond au message reçu.

.. code-block:: python

   # coordinateur.py
   from gagent_py.llm import connect, Assistant

   Assistant(connect("anthropic")).run()        # ou "openai", "ollama", "echo"

Lancement :

.. code-block:: cpp

   AgentCore::initAgentSystem();
   Coordinateur c;
   c.init();
   AgentCore::syncAgentSystem();

Ce qui se passe
---------------

Un agent envoie au coordinateur « confie la tâche t3 à A », alors que A en
a déjà deux :

.. code-block:: json

   {"action":"call","tool":"assign","args":{"task":"t3","worker":"A"},"call_id":"c3"}
   {"event":"tool_result","id":9,"call_id":"c3","tool":"assign","ok":false,
    "rejected_by":"capacite","error":"refusé par capacite : A a déjà deux tâches"}

Le LLM reçoit le refus comme une erreur d'outil, avec sa raison ; il peut
alors proposer B, ou répondre qu'aucun exécutant n'est libre.

La trace JSON garde chaque décision :

.. code-block:: bash

   jq -c 'select(.event == "action_rejected")' gagent.jsonl    # refus et raisons
   jq -c 'select(.event == "action_validated")' gagent.jsonl   # actions acceptées

Tester sans LLM
---------------

- ``connect("echo")`` : le script répond sans LLM (aucune clé).
- ``connect(..., client=faux_client)`` : un faux client écrit à la main
  rejoue des réponses du LLM, pour tester outils et garde-fou sans réseau.
- **Enregistrer puis rejouer** (``record_path`` / ``replay_path``, voir
  :doc:`../pages/python_agent`) : une fois enregistrés avec un vrai LLM,
  les échanges se rejouent en simulation, sans Python ni LLM. Les outils et
  les validateurs, eux, s'exécutent vraiment : le rejeu vérifie qu'ils
  rendent les mêmes résultats.

Vérifier un plan avec S-Planner
-------------------------------

Quand le LLM propose une **suite d'actions** (un plan), un validateur tout
prêt, ``planning::PddlPlanValidator``, la fait vérifier par le
planificateur S-Planner avant toute exécution ; un plan impossible est
refusé avec l'étape fautive et la raison. Tutoriel complet :
:doc:`llm_planification`.

Pour aller plus loin
--------------------

- Contrôler aussi les messages ACL envoyés par le LLM :
  ``cfg.validate_send = true`` dans ``configure()``.
- Outil long (planificateur, calcul) : ``spec.long_running = true`` ; il
  s'exécute sans bloquer l'agent, et en simulation son résultat arrive
  après ``spec.sim_duration``.
- Référence complète : :doc:`../pages/python_agent` (sections « Outils »,
  « Garde-fou » et « Fournisseurs »).
