Agents Python et LLM
=====================

``PythonBehaviour`` permet de déléguer la logique d'un agent C++ à un script
Python. Le script peut appeler n'importe quel LLM (OpenAI, Anthropic, Ollama…)
pour prendre des décisions basées sur des messages FIPA ACL.

Architecture
------------

.. code-block:: text

   Agent C++ (cycle de vie FIPA)
   ├── enregistré dans AMS / DF
   ├── reçoit / envoie des ACLMessage
   ├── gère suspend / wake / delete
   │
   └── PythonBehaviour::action()
           │  stdin / stdout  (JSON newline-delimited)
           ▼
       Script Python
       ├── reçoit les événements (message, tick…)
       ├── maintient l'historique de conversation
       ├── appelle un LLM
       └── retourne des actions (send, delete, noop…)

Le processus Python est lancé par ``fork + exec`` au démarrage du behaviour.
L'agent **n'attend pas** le script : un thread lit sa sortie et remet chaque
réponse au thread de l'agent. Pendant un appel LLM de plusieurs secondes,
les autres behaviours de l'agent continuent de tourner.

Protocole JSON (v2)
-------------------

**C++ → Python** : une ligne JSON par événement sur stdin, chacune avec un
``id``.

.. code-block:: json

   {"event":"start","id":0,"protocol":2,"system_prompt":"Tu es...","model":"gpt-4o-mini","max_tokens":200,"max_history":20}
   {"event":"message","id":7,"msg":{"performative":"request","sender":"alice","content":"...","conversation_id":"..."}}
   {"event":"tick","id":8}
   {"event":"timeout","id":7}
   {"event":"stop","id":9}

**Python → C++** : la réponse rappelle l'``id`` (``re``) et porte une
**liste** d'actions ; sans ``re``, les actions sont spontanées.

.. code-block:: json

   {"re":7,"actions":[{"action":"send","to":"bob","msg":{"performative":"inform","content":"..."}}]}
   {"actions":[{"action":"send","to":"bob","msg":{"performative":"inform","content":"..."}}]}

Actions : ``noop``, ``send``, ``delete``, ``suspend``, ``wake``.

**Réponse trop lente.** Chaque événement a un délai
(``PythonConfig::request_timeout_ms``, 30 s par défaut). À expiration, le
script reçoit ``{"event":"timeout","id":…}`` et une réponse arrivée ensuite
pour cet ``id`` est **ignorée** (tracée ``llm_late_response``) : une réponse
n'est jamais attribuée au mauvais événement.

**Protocole v1** (gAgent 1.x : une action par événement, sans ``id``) :
toujours accepté, avec un avertissement (``python_protocol_v1``). Un seul
événement est alors en vol à la fois, et après une expiration la réponse
tardive suivante est écartée. ``gagent_py`` choisit le format tout seul.

Traces JSON : ``python_start``, ``python_exit``, ``llm_request``,
``llm_response``, ``llm_timeout``, ``llm_late_response``,
``llm_spontaneous``, ``llm_bad_json``, ``llm_bad_action``.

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
     - Nom de la queue ACL (``/acl_<my_name>``) — pour recevoir des messages
   * - ``script_path``
     - Chemin vers le script Python à exécuter
   * - ``system_prompt``
     - Prompt système envoyé au LLM — définit le rôle / la personnalité de l'agent
   * - ``model``
     - Modèle LLM (transmis au script Python via l'événement ``start``)
   * - ``max_tokens``
     - Longueur maximale de la réponse LLM
   * - ``max_history``
     - Nombre de tours de conversation conservés en mémoire
   * - ``tick_ms``
     - Intervalle en ms entre deux ticks quand aucun message n'arrive

Configuration complète (gAgent 2.0) — choisir son Python (venv, conda),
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
(``cfg.clear_env = true`` : seulement ``cfg.env`` et ``PATH``).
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
    "response":[{"action":"send","to":"client","msg":{"performative":"inform","content":"…","conversation_id":"conv-rec-0","in_reply_to":"rw-rec-0"}}],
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

Librairie Python — gagent_py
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

Classe ACLMessage
~~~~~~~~~~~~~~~~~

.. list-table::
   :header-rows: 1
   :widths: 30 70

   * - Attribut
     - Description
   * - ``performative``
     - Type du message (``"request"``, ``"inform"``, ``"cfp"``…)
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

Intégration LLM
---------------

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
               model="claude-haiku-4-5-20251001",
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

- **SIGPIPE ignoré** — si Python meurt pendant un ``write()``, ``EPIPE`` est
  détecté et ``done_`` est mis à vrai (pas de crash du processus C++).
- **EOF sur stdout** — si Python ferme son stdout, ``read()`` retourne 0 et
  le behaviour se termine proprement.
- **Sortie inattendue** — ``waitpid(WNOHANG)`` vérifie à chaque tick que le
  processus Python est toujours vivant.
- **Timeout LLM** — les exceptions OpenAI/réseau sont catchées dans le script
  Python et retournent un message d'erreur sans rompre le protocole.
