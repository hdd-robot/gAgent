Agents Python et LLM
=====================

``PythonBehaviour`` permet de déléguer la logique d'un agent C++ à un script
Python. Le script peut appeler n'importe quel LLM (OpenAI, Anthropic, Ollama...)
pour prendre des décisions basées sur des messages FIPA ACL.

Architecture
------------

.. figure:: /figures/fr/llm-architecture.svg
   :align: center

Le processus Python est lancé par ``fork + exec`` au démarrage du behaviour.
L'agent **n'attend pas** le script : un thread lit sa sortie et remet chaque
réponse au thread de l'agent. Pendant un appel LLM de plusieurs secondes,
les autres behaviours de l'agent continuent de tourner.

LlmAgent : un agent LLM par héritage
------------------------------------

Un agent LLM est un agent gAgent comme les autres. Le plus simple est
d'hériter de ``python::LlmAgent``, qui assemble le behaviour du LLM, ses
outils et son garde-fou ; seule ``configure()`` est obligatoire.

.. code-block:: cpp

   #include <gagent/python/LlmAgent.hpp>

   class Coordinateur : public python::LlmAgent {
   public:
       Coordinateur() { setAgentName("coordinateur"); }
   protected:
       void configure(python::PythonConfig& cfg) override {
           cfg.script        = "coordinateur.py";
           cfg.system_prompt = "Tu répartis des tâches entre des exécutants.";
       }
       void declareTools(tools::ToolRegistry& outils) override {
           outils.add(specAssign(), [this](const std::string& args) { return confier(args); });
       }
       void declareValidators(tools::ToolRegistry& outils) override {
           outils.addValidator(std::make_shared<tools::FunctionValidator>("capacite", regle));
       }
       void setupBehaviours() override {
           addBehaviour(new MonProtocole(this));   // facultatif : d'autres behaviours
       }
   };

.. list-table::
   :header-rows: 1
   :widths: 30 70

   * - Méthode
     - Rôle
   * - ``configure(cfg)``
     - Obligatoire. Script, interpréteur, prompt, modèle, délais, cassette
       (champs de ``PythonConfig``, ci-dessous).
   * - ``declareTools(outils)``
     - Outils proposés au LLM (section "Outils").
   * - ``declareValidators(outils)``
     - Garde-fou des outils qui agissent sur le monde.
   * - ``setupBehaviours()``
     - Autres behaviours de l'agent, ajoutés après celui du LLM.

``LlmAgent`` remplace ``setup()`` (déclaré ``final``). Les messages
réclamés par aucun autre behaviour de l'agent vont au LLM : un protocole
ajouté dans ``setupBehaviours()`` garde ses conversations, le LLM reçoit le
reste. ``tools()`` et ``llm()`` donnent accès aux outils et au behaviour.
Le même agent tourne en mode réel (``init()``) et en simulation, en rejeu
(``replay_path``). Exemple : ``examples/llm_agent.cpp``.

Pour ajouter un LLM à un agent quelconque, à côté d'autres comportements,
``PythonBehaviour`` (section suivante) s'utilise directement.

Protocole JSON (v2)
-------------------

**C++ -> Python** : une ligne JSON par événement sur stdin, chacune avec un
``id``.

.. code-block:: json

   {"event":"start","id":0,"protocol":2,"system_prompt":"Tu es...","model":"gpt-4o-mini","max_tokens":200,"max_history":20}
   {"event":"message","id":7,"msg":{"performative":"request","sender":"alice","content":"...","conversation_id":"..."}}
   {"event":"tick","id":8}
   {"event":"timeout","id":7}
   {"event":"stop","id":9}

**Python -> C++** : la réponse rappelle l'``id`` (``re``) et porte une
**liste** d'actions ; sans ``re``, les actions sont spontanées.

.. code-block:: json

   {"re":7,"actions":[{"action":"send","to":"bob","msg":{"performative":"inform","content":"..."}}]}
   {"actions":[{"action":"send","to":"bob","msg":{"performative":"inform","content":"..."}}]}

Actions : ``noop``, ``send``, ``delete``, ``suspend``, ``wake``, ``call``
(appel d'outil, section suivante).

**Réponse trop lente.** Chaque événement a un délai
(``PythonConfig::request_timeout_ms``, 30 s par défaut). À expiration, le
script reçoit ``{"event":"timeout","id":...}`` et une réponse arrivée ensuite
pour cet ``id`` est **ignorée** (tracée ``llm_late_response``) : une réponse
n'est jamais attribuée au mauvais événement.

**Protocole v1** (gAgent 1.x : une action par événement, sans ``id``) :
toujours accepté, avec un avertissement (``python_protocol_v1``). Un seul
événement est alors en vol à la fois, et après une expiration la réponse
tardive suivante est écartée. ``gagent_py`` choisit le format tout seul.

Traces JSON : ``python_start``, ``python_exit``, ``llm_request``,
``llm_response``, ``llm_timeout``, ``llm_late_response``,
``llm_spontaneous``, ``llm_bad_json``, ``llm_bad_action``, ``tool_call``,
``tool_result``, ``action_validated``, ``action_rejected``.

Outils
------

L'agent C++ peut proposer des **outils** au LLM : des fonctions nommées que
le script demande d'exécuter, et dont il reçoit le résultat. Les outils
sont déclarés dans un ``tools::ToolRegistry``, indépendant de Python, et
décrits au format des outils MCP (``name``, ``description``,
``inputSchema``).

.. code-block:: cpp

   #include <gagent/tools/ToolRegistry.hpp>

   auto outils = std::make_shared<tools::ToolRegistry>();
   tools::ToolSpec add;
   add.name         = "add";
   add.description  = "Additionne deux nombres";
   add.input_schema = R"({"type":"object",
       "properties":{"a":{"type":"number"},"b":{"type":"number"}},
       "required":["a","b"]})";
   outils->add(add, [](const std::string& args) {      // args : texte JSON
       return tools::ToolResult::success(somme(args));   // résultat : texte JSON
   });

   PythonConfig cfg;
   cfg.script = "mon_agent.py";
   cfg.tools  = outils;          // avec LlmAgent : declareTools(), sans PythonConfig::tools

Le script reçoit la liste dans l'événement ``start`` (``self.tools`` dans
``gagent_py``), appelle un outil par une action, et reçoit le résultat dans
un événement ``tool_result``, auquel il répond comme aux autres :

.. code-block:: json

   {"action":"call","tool":"add","args":{"a":2,"b":3},"call_id":"c1"}
   {"event":"tool_result","id":12,"call_id":"c1","tool":"add","ok":true,"content":5}
   {"event":"tool_result","id":13,"call_id":"c2","tool":"add","ok":false,"error":"argument manquant : b"}

.. code-block:: python

   class Calculateur(gagent_py.Agent):
       def on_message(self, msg):
           self.question = msg
           return self.call_tool("add", {"a": 2, "b": 3})

       def on_tool_result(self, r):
           texte = str(r.content) if r.ok else "erreur : " + r.error
           return self.reply(self.question, "inform", texte)

Ce que vérifie gAgent avant d'appeler la fonction : l'outil existe, les
arguments forment un objet JSON, les champs de ``required`` sont présents
et les champs décrits dans ``properties`` ont le bon type simple (``string``,
``number``, ``integer``, ``boolean``, ``object``, ``array``, ``null``). Le
reste du schéma est transmis au LLM sans être vérifié. Toute erreur - outil
inconnu, arguments invalides, exception levée par la fonction, résultat qui
n'est pas du JSON - revient au script avec ``ok: false`` et la raison : le
LLM peut corriger son appel.

**Outil long.** Avec ``spec.long_running = true``, la fonction s'exécute sur
un worker (``runAsync``) : l'agent continue de traiter ses messages pendant
le calcul. La fonction doit alors pouvoir tourner hors du thread de
l'agent. En simulation, le résultat arrive après ``spec.sim_duration``
(temps virtuel).

**Rejeu.** En rejeu, les outils s'exécutent réellement ; seules les
réponses du LLM viennent de la cassette. Les résultats d'outils sont des
questions comme les autres : si un outil rend un autre résultat qu'à
l'enregistrement, le rejeu le signale (``llm_replay_miss``).

Garde-fou : le LLM propose, les validateurs vérifient, l'agent exécute
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Un LLM peut proposer une action impossible ou interdite. Un outil marqué
``world_effect`` (il agit sur le monde : confier une tâche, accepter un
contrat, déplacer un objet...) n'est exécuté que si **tous les validateurs**
du registre l'acceptent. Sinon, la fonction de l'outil n'est pas appelée,
et le LLM reçoit la raison du refus pour proposer autre chose.

.. code-block:: cpp

   tools::ToolSpec assign;
   assign.name         = "assign";
   assign.description  = "Confie une tâche à un exécutant";
   assign.world_effect = true;                     // soumis aux validateurs
   outils->add(assign, confier);

   // Un validateur : une règle de l'application, écrite en C++.
   outils->addValidator(std::make_shared<tools::FunctionValidator>(
       "capacite", [&](const tools::ProposedAction& a) {
           const std::string qui = executant(a.args_json);
           return charge[qui] < 2 ? tools::Verdict::accept()
                                  : tools::Verdict::reject(qui + " est plein");
       }));

Le script reçoit alors :

.. code-block:: json

   {"event":"tool_result","id":6,"call_id":"c3","tool":"assign","ok":false,
    "rejected_by":"capacite","error":"refusé par capacite : A est plein"}

Règles :

- les validateurs sont consultés dans l'ordre où ils ont été ajoutés ; le
  premier refus l'emporte et les suivants ne sont pas consultés ;
- un validateur qui lève une exception **refuse** ;
- les arguments sont vérifiés (schéma) avant les validateurs ;
- un outil sans ``world_effect`` n'est pas contrôlé ; un outil
  ``world_effect`` sans validateur s'exécute ;
- les validateurs s'exécutent sur le thread de l'agent, avant un éventuel
  ``runAsync`` : un refus ne coûte pas de durée simulée.

Un validateur est une implémentation de ``tools::IActionValidator``
(``name()``, ``validate(action)``) ; ``FunctionValidator`` en fait un à
partir d'une simple fonction. Il voit l'agent, l'outil et les arguments
(``ProposedAction``).

**Messages ACL.** Par défaut, les messages envoyés par le script (action
``send``) ne sont pas contrôlés. Avec ``PythonConfig::validate_send =
true``, ils passent aussi par les validateurs, comme une action ``send``
(arguments ``{"to": ..., "msg": {...}}``). Un message refusé n'est pas envoyé ;
le script reçoit ``{"event":"action_rejected","action":"send",...}``
(``on_action_rejected()`` dans ``gagent_py``).

Traces : ``action_validated`` (action acceptée par les validateurs),
``action_rejected`` (validateur et raison).

PythonBehaviour (C++)
---------------------

Inclusion :

.. code-block:: cpp

   #include <gagent/python/PythonBehaviour.hpp>
   using namespace gagent::python;

Constructeur :

.. code-block:: cpp

   PythonBehaviour(Agent*             ag,
                   const std::string& my_name,
                   const std::string& script_path,
                   const std::string& system_prompt = "",
                   const std::string& model         = "gpt-4o-mini",
                   int                max_tokens     = 200,
                   int                max_history    = 20,
                   int                tick_ms        = 200);

.. list-table::
   :header-rows: 1
   :widths: 25 75

   * - Paramètre
     - Description
   * - ``my_name``
     - Nom de la queue ACL (``/acl_<my_name>``) - pour recevoir des messages
   * - ``script_path``
     - Chemin vers le script Python à exécuter
   * - ``system_prompt``
     - Prompt système envoyé au LLM - définit le rôle / la personnalité de l'agent
   * - ``model``
     - Modèle LLM (transmis au script Python via l'événement ``start``)
   * - ``max_tokens``
     - Longueur maximale de la réponse LLM
   * - ``max_history``
     - Nombre de tours de conversation conservés en mémoire
   * - ``tick_ms``
     - Intervalle en ms entre deux ticks quand aucun message n'arrive

Configuration complète (gAgent 2.0) - choisir son Python (venv, conda),
passer des variables d'environnement, régler le délai :

.. code-block:: cpp

   PythonConfig cfg;
   cfg.script             = "agents/planificateur.py";
   cfg.python             = "/home/moi/venvs/llm/bin/python";   // ou "python3" (PATH)
   cfg.args               = {"--verbose"};
   cfg.env["OPENAI_API_KEY"] = cle;
   cfg.cwd                = "agents";
   cfg.request_timeout_ms = 60000;   // appels LLM longs
   cfg.tick_ms            = 0;       // pas de tick
   cfg.system_prompt      = "Tu es un planificateur.";
   addBehaviour(new PythonBehaviour(this, "planif", cfg));

Le script reçoit l'environnement de l'agent, complété par ``cfg.env``
(``cfg.clear_env = true`` : seulement ``cfg.env`` et ``PATH``). La valeur
d'une variable de ``cfg.env`` dont le nom contient ``KEY``, ``TOKEN``,
``SECRET`` ou ``PASSWORD`` est remplacée par ``***`` dans les journaux
(voir « Secrets », :doc:`logging`).
``PythonBehaviour`` avec un vrai script est refusé en simulation (non
déterministe) ; il y est accepté en **rejeu** (section suivante).

Enregistrer et rejouer (cassette)
---------------------------------

Pour mettre un agent LLM dans une expérience reproductible : on enregistre
ses échanges une fois, en mode réel, puis on les rejoue en simulation, sans
Python ni LLM.

.. code-block:: cpp

   // 1. Mode réel : enregistrer
   PythonConfig cfg;
   cfg.script      = "agents/negociateur.py";
   cfg.record_path = "negociateur.cassette.jsonl";
   addBehaviour(new PythonBehaviour(this, "negociateur", cfg));

   // 2. Simulation : rejouer (aucun script lancé)
   PythonConfig rejeu;
   rejeu.replay_path = "negociateur.cassette.jsonl";
   rejeu.tick_ms     = 0;
   addBehaviour(new PythonBehaviour(this, "negociateur", rejeu));

La cassette contient une ligne JSON par échange :

.. code-block:: json

   {"request":{"event":"message","msg":{"content":"bonjour","performative":"request","sender":"client"}},
    "conversation_id":"conv-rec-0","reply_with":"rw-rec-0",
    "response":[{"action":"send","to":"client","msg":{"performative":"inform","content":"...","conversation_id":"conv-rec-0","in_reply_to":"rw-rec-0"}}],
    "latency_us":50213}

- **La question** est enregistrée sans ce qui varie d'une exécution à
  l'autre (id, ``conversation_id``, ``reply_with``, ``in_reply_to``). Au
  rejeu, une question est reconnue à ce contenu ; si elle revient plusieurs
  fois, ses réponses sont rejouées dans l'ordre.
- **Les identifiants de conversation** de l'enregistrement sont remplacés,
  dans la réponse, par ceux de la conversation en cours.
- **Le temps de réponse** enregistré est respecté en temps virtuel :
  réponse livrée à t + latence. ``replay_latency`` permet de le tirer d'une
  loi à la place (par exemple ``laws::exponential(800ms)``).
- **Une requête expirée** pendant l'enregistrement (``"response": null``)
  expire aussi au rejeu.
- **Une question absente** de la cassette est tracée ``llm_replay_miss`` et
  traitée comme une absence de réponse. Un ``tick`` absent est ignoré (leur
  nombre dépend du déroulement) : mettre ``tick_ms = 0`` au rejeu.
- **Limite** : les actions spontanées (``emit``) ne sont pas enregistrées.

Même cassette et même graine donnent la même trace, octet pour octet.

Exemple d'agent C++ :

.. code-block:: cpp

   class MonAgent : public Agent {
       std::string script_;
   public:
       explicit MonAgent(std::string script) : script_(std::move(script)) {}

       void setup() override {
           addBehaviour(new PythonBehaviour(
               this, "mon-agent", script_,
               "Tu es un agent spécialisé en planification logistique.",
               "gpt-4o-mini", 300, 20
           ));
       }

       void takeDown() override {
           messaging::acl_unlink("mon-agent");
       }
   };

Librairie Python - gagent_py
-----------------------------

Le package ``python/gagent_py/`` fournit la classe de base ``Agent`` à utiliser
dans les scripts Python.

Utilisation :

.. code-block:: python

   import sys, os
   sys.path.insert(0, "/chemin/vers/gAgent/python")
   import gagent_py

Classe Agent
~~~~~~~~~~~~

.. code-block:: python

   class MonAgent(gagent_py.Agent):

       def on_start(self):
           # self.system_prompt, self.model, self.max_tokens,
           # self.max_history sont disponibles ici
           pass

       def on_message(self, msg: gagent_py.ACLMessage):
           if msg.performative == "request":
               return self.reply(msg, "inform", "réponse")
           if msg.performative == "cancel":
               return self.delete()
           return self.noop()

       def on_tick(self):
           return self.noop()

   MonAgent().run()

Méthodes à surcharger :

.. list-table::
   :header-rows: 1
   :widths: 30 70

   * - Méthode
     - Description
   * - ``on_start()``
     - Appelé une fois au démarrage. ``self.config`` est disponible.
   * - ``on_message(msg)``
     - Appelé à chaque message ACL reçu.
   * - ``on_tick()``
     - Appelé périodiquement quand aucun message n'arrive.
   * - ``on_tool_result(result)``
     - Un outil appelé par ``call_tool()`` a répondu : ``result.call_id``,
       ``tool``, ``ok``, ``content`` (si ``ok``) ou ``error`` (et
       ``rejected_by`` si un validateur a refusé).
   * - ``on_action_rejected(rejection)``
     - Un message (``send``) a été refusé par un validateur et n'a pas été
       envoyé : ``rejection.action``, ``args``, ``rejected_by``, ``error``.
   * - ``on_timeout(event_id)``
     - Le C++ a renoncé à la réponse à cet événement (trop lente).
   * - ``on_stop()``
     - Appelé avant l'arrêt propre.

Chaque méthode renvoie ``None`` (aucune action), une action ou une **liste**
d'actions. ``self.emit(actions)`` agit spontanément, à tout moment et depuis
n'importe quel thread du script.

Helpers d'action :

.. list-table::
   :header-rows: 1
   :widths: 40 60

   * - Méthode
     - Description
   * - ``send(to, performative, content, **kwargs)``
     - Envoyer un message ACL à un agent.
   * - ``reply(original, performative, content, **kwargs)``
     - Répondre en conservant le ``conversation_id``.
   * - ``noop()``
     - Ne rien faire (action par défaut).
   * - ``delete()``
     - Supprimer l'agent.
   * - ``suspend()`` / ``wake()``
     - Suspendre / réveiller l'agent.
   * - ``call_tool(tool, args, call_id=None)``
     - Appeler un outil de l'agent C++ (``call_id`` par défaut : ``c1``,
       ``c2``..., identique d'une exécution à l'autre).

Classe ACLMessage
~~~~~~~~~~~~~~~~~

.. list-table::
   :header-rows: 1
   :widths: 30 70

   * - Attribut
     - Description
   * - ``performative``
     - Type du message (``"request"``, ``"inform"``, ``"cfp"``...)
   * - ``sender``
     - Nom de l'agent émetteur
   * - ``content``
     - Contenu du message
   * - ``ontology``
     - Ontologie utilisée
   * - ``language``
     - Langage du contenu
   * - ``conversation_id``
     - Identifiant de la conversation
   * - ``reply_with`` / ``in_reply_to``
     - Corrélation de réponse

Validateur de plans PDDL (gagent_splanner)
------------------------------------------

Pour vérifier les **plans** proposés par le LLM avec un planificateur
symbolique (S-Planner) : ``planning::PddlPlanValidator`` (garde-fou) et
l'outil ``pddl_plan``, dans la bibliothèque optionnelle ``gagent_splanner``
(``-DGAGENT_WITH_SPLANNER=ON``). Installation, utilisation, référence et
exemples : :doc:`planning` ; tutoriel : :doc:`../tutorials/llm_planification`.

Intégration LLM
---------------

Fournisseurs prêts à l'emploi (gagent_py.llm)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Un fournisseur traduit entre gAgent et l'API d'un LLM : il envoie la
question et les outils de l'agent C++ dans le format du service, transforme
les demandes d'outils du LLM en actions ``call``, lui renvoie les résultats
(y compris les refus du garde-fou, en erreur avec leur raison) et répond au
message ACL d'origine. Changer de LLM revient à changer un mot.

.. code-block:: python

   from gagent_py.llm import connect, Assistant

   Assistant(connect("ollama", model="llama3.1")).run()     # agent prêt à l'emploi

Dans son propre agent :

.. code-block:: python

   llm = connect("anthropic")            # Claude ; modèle par défaut claude-opus-5-5

   class MonAgent(gagent_py.Agent):
       def on_message(self, msg):
           return llm.decide(self, msg)
       def on_tool_result(self, result):
           return llm.on_tool_result(self, result)

.. list-table::
   :header-rows: 1
   :widths: 20 45 35

   * - Fournisseur
     - Service
     - À installer / configurer
   * - ``anthropic``
     - Claude (API Messages, SDK officiel). Par défaut, ``claude-opus-5-5``
       et le repli côté serveur en cas de refus (``fallbacks="default"``) ;
       ``fallbacks=False`` pour le désactiver.
     - ``pip install anthropic`` ; ``ANTHROPIC_API_KEY``
   * - ``openai``
     - API Chat Completions ; ``model=`` obligatoire.
     - ``pip install openai`` ; ``OPENAI_API_KEY``
   * - ``ollama``
     - LLM local, par son API compatible OpenAI ; ``model=`` obligatoire.
     - ``pip install openai`` ; serveur Ollama (``OLLAMA_BASE_URL``, par
       défaut ``http://localhost:11434/v1``)
   * - ``echo``
     - Sans LLM : renvoie le message reçu (essais).
     - rien

Le SDK d'un fournisseur n'est importé que s'il est utilisé. Options de
``connect`` : ``system`` (prompt ; par défaut celui de ``PythonConfig``),
``max_rounds`` (tours d'outils au plus par message, 8 ; au-delà, réponse
``failure``), ``max_tokens``, ``client`` (faux client pour les tests), et
les arguments du client du SDK (``api_key``, ``base_url``...).

Comportement :

- chaque conversation ACL (``conversation_id``, sinon l'expéditeur) a son
  historique, gardé en entier ; ``llm.forget(conversation_id)`` l'oublie ;
- plusieurs outils demandés en même temps : la réponse attend tous les
  résultats ; un message arrivé pendant un tour d'outils est traité après ;
- panne du LLM (réseau, clé refusée, quota) ou refus du modèle : réponse
  ``failure`` avec la raison, le script continue ;
- arguments d'outil illisibles (JSON invalide) : erreur renvoyée au LLM,
  sans appeler l'agent C++.

À la main
~~~~~~~~~

Avec OpenAI :

.. code-block:: python

   import os
   from openai import OpenAI

   client = OpenAI(api_key=os.environ["OPENAI_API_KEY"])

   class MonAgent(gagent_py.Agent):

       def on_start(self):
           self._history = []

       def on_message(self, msg):
           if msg.performative != "request":
               return self.noop()

           self._history.append({"role": "user", "content": msg.content})

           # Limiter l'historique
           if len(self._history) > self.max_history * 2:
               self._history = self._history[-(self.max_history * 2):]

           response = client.chat.completions.create(
               model=self.model,
               messages=[
                   {"role": "system", "content": self.system_prompt},
               ] + self._history,
               max_tokens=self.max_tokens,
           )
           reply = response.choices[0].message.content.strip()
           self._history.append({"role": "assistant", "content": reply})

           return self.reply(msg, "inform", reply)

Avec Anthropic (Claude) :

.. code-block:: python

   import anthropic

   client = anthropic.Anthropic()

   class ClaudeAgent(gagent_py.Agent):
       def on_message(self, msg):
           if msg.performative != "request":
               return self.noop()
           response = client.messages.create(
               model="claude-opus-5-5",
               max_tokens=self.max_tokens,
               system=self.system_prompt,
               messages=[{"role": "user", "content": msg.content}],
           )
           return self.reply(msg, "inform", response.content[0].text)

Avec Ollama (local, sans clé API) :

.. code-block:: python

   import requests

   def ask_ollama(prompt, model="llama3"):
       r = requests.post("http://localhost:11434/api/generate",
           json={"model": model, "prompt": prompt, "stream": False})
       return r.json()["response"]

   class OllamaAgent(gagent_py.Agent):
       def on_message(self, msg):
           if msg.performative != "request":
               return self.noop()
           return self.reply(msg, "inform", ask_ollama(msg.content))

Une question, une réponse (llm::TextModel)
------------------------------------------

Pour un simple appel, **sans agent ni script** autour : un texte part au LLM,
un texte revient. C'est utile quand un seul agent parle au LLM.

.. code-block:: cpp

   #include <gagent/llm/TextModel.hpp>
   using namespace gagent;

   llm::PythonModelConfig cfg;
   cfg.provider   = "anthropic";              // anthropic, openai, ollama, echo
   cfg.module_dir = "/chemin/de/dist/python";  // là où est gagent_py
   auto live = std::make_shared<llm::PythonModel>(cfg);

   llm::Cassette model("passerelle.cassette", llm::Cassette::Mode::Auto, live);

   llm::TextRequest q;
   q.label  = "plan-1";                        // sa clé dans la cassette
   q.system = "Tu es concis.";
   q.prompt = "Résume ce plan : ...";
   std::string answer = model.complete(q);    // llm::LlmError en cas d'échec

``cfg.env`` ajoute des variables à l'environnement du script (une clé
d'API, par exemple). La valeur de celles dont le nom contient ``KEY``,
``TOKEN``, ``SECRET`` ou ``PASSWORD`` est remplacée par ``***`` dans les
journaux, dès la construction du ``PythonModel`` (voir « Secrets »,
:doc:`logging`).

La **cassette** enregistre chaque réponse sous son étiquette, puis la rejoue à
l'identique, sans réseau et sans coût :

- ``Record`` : tout va au LLM, et la cassette est réécrite ;
- ``Replay`` : rien ne va au LLM ; une réponse absente lève ``LlmError`` ;
- ``Auto`` : ce qui est enregistré est rejoué, le reste va au LLM et
  s'ajoute.

Une étiquette appelée plusieurs fois rend ses réponses dans l'ordre. Si la
question a changé depuis l'enregistrement, le rejeu la refuse
(``LlmError``) : la réponse ne lui correspondrait plus. Ce refus ne consomme
rien : la réponse reste là pour la question d'origine.

À savoir :

- en ``Record`` et en ``Auto``, un fichier impossible à écrire est refusé dès
  la construction de la cassette (``LlmError``), avant tout appel au LLM ; en
  ``Auto``, un fichier absent est créé, vide ;
- la question et la réponse sont de l'UTF-8, quelle que soit la locale ; un
  texte qui n'en est pas est refusé (``LlmError``), jamais modifié ;
- ``cfg.python`` sans ``/`` est cherché dans le ``PATH`` donné à
  l'interpréteur : celui du processus, ou celui de ``cfg.env`` s'il en fixe
  un ;
- ``cfg.timeout_ms`` couvre tout l'appel, envoi de la question compris.

``complete()`` attend la réponse : dans un behaviour, l'appeler par
``runAsync()``. En simulation, une cassette en ``Replay`` répond sans thread
ni réseau, et la trace reste reproductible. En Python, la même chose s'écrit
``gagent_py.complete.complete("anthropic", "Résume ce plan.")``.

Exemples : ``tests/test_text_model.cpp``.

Exemple complet
---------------

Voir ``examples/llm_agent.cpp`` et ``examples/llm_agent.py`` pour un exemple
fonctionnel : un ``TesterAgent`` envoie des questions en ACL REQUEST, le
``LLMAgent`` les traite via OpenAI et répond en INFORM.

.. code-block:: bash

   export OPENAI_API_KEY=sk-...
   ./build/examples/llm_agent

   # Sans LLM (mode echo)
   ./build/examples/llm_agent

Robustesse
----------

``PythonBehaviour`` gère les cas d'erreur :

- **SIGPIPE ignoré** - si Python meurt pendant un ``write()``, ``EPIPE`` est
  détecté et ``done_`` est mis à vrai (pas de crash du processus C++).
- **EOF sur stdout** - si Python ferme son stdout, ``read()`` retourne 0 et
  le behaviour se termine proprement.
- **Sortie inattendue** - ``waitpid(WNOHANG)`` vérifie à chaque tick que le
  processus Python est toujours vivant.
- **Timeout LLM** - les exceptions OpenAI/réseau sont catchées dans le script
  Python et retournent un message d'erreur sans rompre le protocole.
