Migrer de gAgent 1.x à 2.0
==========================

gAgent 2.0 change le **modèle d'exécution** à l'intérieur du processus d'un
agent ; il ne change ni le lancement, ni les protocoles, ni le format des
messages et des logs. La plupart des programmes compilent et tournent
tels quels. Cette page liste ce qui change, et quoi faire.

Ce qui ne change pas
--------------------

- Un processus par agent : ``ag.init()`` fait toujours un ``fork()`` ;
  ``AgentCore::initAgentSystem()`` / ``syncAgentSystem()`` sont inchangés.
- ``agentmanager``, les signaux ``SIG_AGENT_*``, l'AMS, le DF, la migration
  (``doMove``).
- L'API publique des protocoles Request, Contract Net et Subscribe-Notify
  (constructeurs, callbacks ``handleInform``, ``prepareProposal``...).
- Le format FIPA ACL des messages et le format des lignes JSON (de
  nouveaux événements s'ajoutent).

Ce qui change
-------------

Un thread d'agent au lieu d'un thread par behaviour
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

En 1.x, chaque behaviour avait son thread. En 2.0, **un seul thread** exécute
les behaviours de l'agent à tour de rôle : ``action()`` ne doit plus bloquer.

.. list-table::
   :widths: 45 55
   :header-rows: 1

   * - 1.x
     - 2.0
   * - ``auto m = acl_receive("bob", 5000);`` dans ``action()``
     - ``listen("bob");`` + ``claim(...)`` une fois, puis
       ``if (auto m = receive()) {...} else block();``
   * - ``std::this_thread::sleep_for(d);``
     - ``block(d);`` (réveil à l'échéance) ou ``WakerBehaviour``
   * - boucle d'attente active sur une condition
     - ``block();`` puis ``restart()`` depuis le behaviour qui change la
       condition
   * - calcul long dans ``action()``
     - ``runAsync(f)`` puis ``block()`` ; le résultat arrive sur le thread
       de l'agent

**Sans réécrire** : envelopper le behaviour bloquant.

.. code-block:: cpp

   // 1.x
   addBehaviour(new MonAncienBehaviour(this));
   // 2.0 : même comportement qu'avant, dans son propre thread
   addThreadedBehaviour(new MonAncienBehaviour(this));

Un ancien behaviour **non** enveloppé fonctionne encore - ``acl_receive()``
et ``transport().receive()`` lisent la file par défaut de la boîte aux
lettres de l'agent -, mais il bloque les autres behaviours de l'agent
pendant son attente. C'est sans conséquence pour un agent à un seul
behaviour. ``PythonBehaviour`` est enveloppé automatiquement.

Réception : plus de message perdu entre behaviours
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

En 1.x, un agent qui hébergeait plusieurs protocoles sous un même nom
perdait des messages ; le contournement était un nom par protocole
(``bob-req``, ``bob-cnp``). En 2.0, une boîte aux lettres aiguille chaque
message vers le behaviour qui le réclame (conversation-id, puis protocole,
puis performative). Le contournement n'est plus nécessaire ; il reste
valable.

Behaviours fournis
^^^^^^^^^^^^^^^^^^

.. list-table::
   :widths: 30 70
   :header-rows: 1

   * - Classe
     - Changement
   * - ``WakerBehaviour(ag, n)``
     - ``n`` est un délai en millisecondes (en 1.x, ``n`` appels d'environ
       1 ms d'attente active chacun : ordre de grandeur identique, sans
       consommer de CPU).
   * - ``TickerBehaviour(ag, p)``
     - échéancier absolu (début + k x p), sans dérive ; un tick en retard
       d'une période ou plus est sauté et tracé (``tick_overrun``).
   * - ``CyclicBehaviour``
     - inchangé ; s'il n'a rien à faire, appeler ``block()`` pour ne pas
       consommer de CPU.

Protocoles
^^^^^^^^^^

- ``tick_ms`` (``RequestParticipant``) et ``poll_ms``
  (``SubscribeParticipant``) sont désormais l'**attente maximale** entre deux
  appels à ``action()`` sans message (avant : délai de lecture du socket).
  Une sous-classe qui surcharge ``action()`` et compte ses appels continue
  de fonctionner.
- Les conversation-id gagnent un compteur : ``req-<nom>-<pid>-<n>`` (avant :
  ``req-<nom>-<pid>``). Adapter une expression régulière qui figeait
  l'ancienne forme.
- Nouveau : ``SubscribeInitiator::cancel()``, et le protocole FIPA Propose
  (``ProposeInitiator`` / ``ProposeResponder``).

Fin d'un agent
^^^^^^^^^^^^^^

- ``doDelete()`` appelé depuis un behaviour termine l'action en cours, puis
  appelle ``takeDown()`` avant la sortie (en 1.x : sortie immédiate, sans
  ``takeDown()``).
- Les derniers messages envoyés avant la sortie sont livrés (en 1.x, ils
  pouvaient être perdus). Contrepartie : un agent qui se termine avec un
  message adressé à un destinataire absent attend jusqu'à 2 s.

PythonBehaviour
^^^^^^^^^^^^^^^

- Il est coopératif : l'agent n'attend plus le script (en 1.x, ``action()``
  bloquait jusqu'à 5 s, et une réponse plus lente était attribuée à
  l'événement suivant).
- Protocole v2 : identifiant par événement, liste d'actions, actions
  spontanées, délai par requête. ``gagent_py`` le parle tout seul ; un
  script qui écrit lui-même le protocole v1 reste accepté, avec un
  avertissement.
- L'interpréteur par défaut est ``python3`` du ``PATH`` (avant :
  ``/usr/bin/python3``). Pour un venv ou conda : ``PythonConfig::python``.
- Délai par défaut : 30 s par événement (avant : 5 s).

Transports maison
^^^^^^^^^^^^^^^^^

Un transport qui implémente ``ITransport`` fonctionne sans modification :
la boîte aux lettres appelle ``receive()`` depuis un thread qui lui est
propre. Pour supprimer ce thread, implémenter ``bindPush(name, deliver)``
(livraison poussée), comme ``ZmqTransport`` et ``MockTransport``.

Tests unitaires avec ``MockTransport``
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

``MockTransport`` livre désormais les messages **de façon synchrone** dans
la boîte aux lettres du destinataire. Les tests qui pilotent les behaviours
à la main (``onStart()``, ``action()``) fonctionnent comme avant. Pour un
test en temps virtuel, ajouter les agents à un ``SimExecutor`` (voir le
tutoriel :doc:`../tutorials/simulation`).

ABI
^^^

Les classes ``Agent`` et ``Behaviour`` ont changé : recompiler les
programmes liés à ``libgagent.so``.

Nouveautés
----------

- **Simulation reproductible** : ``SimExecutor`` et ``SimTransport`` (temps
  virtuel, délais, pertes, graine ; même graine -> même trace) - tutoriel
  :doc:`../tutorials/simulation`.
- ``runAsync`` pour les calculs longs, ``ThreadedBehaviour`` pour le code
  bloquant.
- Horloges (``gagent::time``), générateur et lois reproductibles
  (``gagent::random``, ``gagent::laws``).
- Événements de log : ``acl_unclaimed``, ``acl_drop``, ``async_start``,
  ``async_end``, ``tick_overrun``, ``sim_livelock``.
- Build : ``-DGAGENT_SANITIZE=thread|address|undefined``.
- **Agents LLM** : ``LlmAgent`` (agent LLM par héritage), outils
  (``tools::ToolRegistry``) et garde-fou (``IActionValidator``), fournisseurs
  ``gagent_py.llm`` (Anthropic, OpenAI, Ollama), enregistrement et rejeu des
  échanges - :doc:`python_agent`, tutoriel :doc:`../tutorials/llm_outils`.
  Événements de log : ``tool_call``, ``tool_result``, ``action_validated``,
  ``action_rejected`` ; dans ``llm_request``, ``llm_timeout`` et
  ``llm_replay_miss``, le type de requête est dans ``kind``.

Liste détaillée : ``CHANGELOG.md``.
