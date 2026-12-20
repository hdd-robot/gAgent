Événements du journal JSON
==========================

Cette page liste chaque événement que gAgent écrit dans le journal JSON
(:doc:`logging`), avec ses champs. Chaque ligne commence par la même
enveloppe (``schema``, ``ts``, ``vt_us`` ou ``mono_us``, ``seq``, ``agent``,
``pid``, ``level``, ``event``), puis par les champs du contexte (``run`` si
``GAGENT_RUN`` est définie, puis ceux de ``setContext()``) ; les champs
décrits ici suivent, dans l'ordre donné. Sauf mention contraire, une valeur est un texte. Le champ
``agent`` de l'enveloppe est toujours l'agent du processus qui écrit la ligne ;
l'agent dont parle un événement est dans son champ ``subject``. Les deux sont
souvent le même ; ils diffèrent quand un processus écrit au sujet d'un autre
agent (``signal_withheld``), et en simulation, où ``agent`` est absent.

Un test (``test_log_events_doc``) vérifie que chaque événement émis par le
code, et chacun de ses champs, figure sur cette page.

Messages ACL
------------

acl_send
~~~~~~~~

Un message est parti : ``acl_send()`` après un envoi réussi par ZeroMQ, ou ``SimTransport`` au moment de l'envoi simulé.

Niveau : ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``from``
     - expéditeur du message
   * - ``to``
     - destinataire du message
   * - ``perf``
     - acte du message (``request``, ``inform``...)
   * - ``conv``
     - identifiant de conversation (``:conversation-id``), vide s'il n'y en a pas
   * - ``msg``
     - identifiant unique du message (``:X-gagent-msg-id``)
   * - ``reply_with``
     - ``:reply-with`` du message, s'il en a un
   * - ``in_reply_to``
     - ``:in-reply-to`` du message, s'il en a un
   * - ``content``
     - contenu entier du message (voir :ref:`log-blobs`)

acl_recv
~~~~~~~~

Un message est arrivé : lu par le lecteur ZeroMQ du processus (ou ``acl_receive()`` hors agent), ou livré par ``SimTransport`` à l'instant virtuel de livraison. ``msg`` est vide pour un message venu d'une plateforme qui ne pose pas d'identifiant.

Niveau : ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``to``
     - destinataire du message
   * - ``from``
     - expéditeur du message
   * - ``perf``
     - acte du message (``request``, ``inform``...)
   * - ``conv``
     - identifiant de conversation (``:conversation-id``), vide s'il n'y en a pas
   * - ``msg``
     - identifiant unique du message (``:X-gagent-msg-id``)
   * - ``reply_with``
     - ``:reply-with`` du message, s'il en a un
   * - ``in_reply_to``
     - ``:in-reply-to`` du message, s'il en a un
   * - ``content``
     - contenu entier du message (voir :ref:`log-blobs`)

acl_drop
~~~~~~~~

Un message est perdu. ``reason`` dit pourquoi : ``send-queue-full`` (file d'envoi du destinataire pleine), ``not-sent`` (l'envoi a échoué pour une autre raison), ``acl_too_large`` (plus de 16 Mio), ``unclaimed-limit`` (file des messages non réclamés pleine, le plus ancien est jeté), ``sim_loss`` (perte simulée), ``no_such_agent`` (destinataire inconnu en simulation).

Niveau : ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``from``
     - expéditeur du message
   * - ``to``
     - destinataire du message
   * - ``perf``
     - acte du message (``request``, ``inform``...)
   * - ``conv``
     - identifiant de conversation (``:conversation-id``), vide s'il n'y en a pas
   * - ``msg``
     - identifiant unique du message (``:X-gagent-msg-id``)
   * - ``reason``
     - raison
   * - ``size``
     - taille du texte du message, en octets (``acl_too_large``)
   * - ``dropped``
     - nombre de messages perdus vers ce destinataire (``send-queue-full``)
   * - ``limit``
     - taille de la file (``unclaimed-limit``)

acl_not_sent
~~~~~~~~~~~~

Une réponse de protocole n'est pas partie (``protocols::sendTraced()``).

Niveau : ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent qui envoyait
   * - ``to``
     - destinataire du message
   * - ``perf``
     - acte du message (``request``, ``inform``...)
   * - ``conv``
     - identifiant de conversation (``:conversation-id``), vide s'il n'y en a pas
   * - ``in-reply-to``
     - ``:in-reply-to`` du message, vide s'il n'en a pas

acl_unclaimed
~~~~~~~~~~~~~

Un message reçu n'est réclamé par aucun behaviour : il attend dans la file des messages non réclamés.

Niveau : ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``to``
     - boîte aux lettres qui l'a reçu
   * - ``from``
     - expéditeur du message
   * - ``perf``
     - acte du message (``request``, ``inform``...)
   * - ``conv``
     - identifiant de conversation (``:conversation-id``), vide s'il n'y en a pas
   * - ``msg``
     - identifiant unique du message (``:X-gagent-msg-id``)
   * - ``protocol``
     - ``:protocol`` du message

acl_parse_error
~~~~~~~~~~~~~~~

Un texte reçu n'est pas un message ACL lisible : il est perdu.

Niveau : ``error``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``to``
     - file qui l'a reçu
   * - ``size``
     - taille du texte, en octets
   * - ``error``
     - cause du refus

acl_error
~~~~~~~~~

Une opération ZeroMQ a échoué, ou une file est déjà lue par un autre processus.

Niveau : ``error``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``op``
     - opération (``zmq_send``, ``zmq_bind/IPC``...)
   * - ``reason``
     - message d'erreur
   * - ``detail``
     - nom ou adresse concernés

acl_not_understood
~~~~~~~~~~~~~~~~~~

Un participant répond ``NOT_UNDERSTOOD`` : langue de contenu inconnue, ou contenu illisible.

Niveau : ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``from``
     - expéditeur du message
   * - ``conv``
     - identifiant de conversation (``:conversation-id``), vide s'il n'y en a pas
   * - ``reason``
     - raison

expired_on_arrival
~~~~~~~~~~~~~~~~~~

Un ``CFP``, une ``PROPOSE`` ou un ``SUBSCRIBE`` est ignoré parce qu'arrivé après son ``:reply-by``.

Niveau : ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``from``
     - expéditeur du message
   * - ``conv``
     - identifiant de conversation (``:conversation-id``), vide s'il n'y en a pas
   * - ``perf``
     - acte du message (``request``, ``inform``...)
   * - ``reply_by``
     - échéance du message (``:reply-by``)

Protocoles, DF et AMS
---------------------

request_expired
~~~~~~~~~~~~~~~

Une demande acceptée est abandonnée à son échéance (Request, Request-When, Propose, Contract Net).

Niveau : ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``from``
     - expéditeur du message
   * - ``conv``
     - identifiant de conversation (``:conversation-id``), vide s'il n'y en a pas

request_duplicate
~~~~~~~~~~~~~~~~~

Une demande déjà en cours est reçue une seconde fois : elle n'est pas refaite.

Niveau : ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``conv``
     - identifiant de conversation (``:conversation-id``), vide s'il n'y en a pas

cnp_ignored
~~~~~~~~~~~

L'initiateur d'un Contract Net ignore un message inattendu à cette étape.

Niveau : ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``from``
     - expéditeur du message
   * - ``conv``
     - identifiant de conversation (``:conversation-id``), vide s'il n'y en a pas
   * - ``perf``
     - acte du message (``request``, ``inform``...)

proxy_error
~~~~~~~~~~~

Un courtier ou un recruteur refuse ou échoue (Brokering, Recruiting).

Niveau : ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``from``
     - expéditeur du message
   * - ``conv``
     - identifiant de conversation (``:conversation-id``), vide s'il n'y en a pas
   * - ``reason``
     - l'erreur rendue au demandeur

proxy_duplicate
~~~~~~~~~~~~~~~

Un ``PROXY`` déjà en cours est reçu une seconde fois.

Niveau : ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``conv``
     - identifiant de conversation (``:conversation-id``), vide s'il n'y en a pas

fipa_df
~~~~~~~

Le DF par messages a traité une fonction (``register``, ``deregister``, ``modify``), ou retiré les abonnés disparus (``unsubscribe-dead``).

Niveau : ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``function``
     - fonction traitée
   * - ``about``
     - agent décrit par la demande
   * - ``from``
     - expéditeur du message
   * - ``ok``
     - vrai si l'annuaire a accepté l'écriture (booléen)
   * - ``count``
     - nombre d'abonnés retirés (``unsubscribe-dead``)

fipa_ams
~~~~~~~~

L'AMS par messages a traité une fonction (``register``, ``deregister``, ``modify``).

Niveau : ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``function``
     - fonction traitée
   * - ``about``
     - agent décrit par la demande
   * - ``from``
     - expéditeur du message
   * - ``ok``
     - vrai si le registre a accepté l'écriture (booléen)

fipa_error
~~~~~~~~~~

Le DF ou l'AMS par messages répond par une erreur.

Niveau : ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``from``
     - expéditeur du message
   * - ``reason``
     - l'erreur rendue

Agents et exécution
-------------------

agent_start
~~~~~~~~~~~

Un agent démarre dans son processus, après son inscription à l'AMS.

Niveau : ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``status``
     - ``active``, ``degraded_no_ams`` (pas d'AMS) ou ``refused_duplicate_name`` (nom déjà pris : l'agent ne démarre pas)
   * - ``reason``
     - pourquoi le nom est refusé

agent_stop
~~~~~~~~~~

Un agent s'arrête (``doDelete()``), avant de quitter l'AMS et le DF.

Niveau : ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement

agent_lifecycle
~~~~~~~~~~~~~~~

Un agent change d'état.

Niveau : ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``state``
     - ``active``, ``suspended``, ``waiting``, ``waking``, ``transit``, ``stopping`` ou ``killed`` (simulation)
   * - ``signal``
     - numéro du signal d'arrêt reçu (``stopping`` ; nombre)

agent_migrate
~~~~~~~~~~~~~

Un agent part vers une autre machine.

Niveau : ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``to``
     - adresse de la machine d'arrivée
   * - ``type``
     - type de l'agent, connu de la fabrique

agent_arrived
~~~~~~~~~~~~~

Un agent migré est recréé sur la machine d'arrivée.

Niveau : ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``type``
     - type de l'agent

behaviour_exception
~~~~~~~~~~~~~~~~~~~

Un behaviour a levé une exception : l'agent s'arrête et quitte l'AMS et le DF.

Niveau : ``error``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``error``
     - texte de l'exception

signal_withheld
~~~~~~~~~~~~~~~

Un signal d'état ou d'arrêt n'est pas envoyé, parce que ``/proc`` ne confirme pas le processus de l'agent ; l'agent est retiré de l'AMS et du DF.

Niveau : ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent visé
   * - ``target_pid``
     - pid inscrit pour cet agent (nombre) ; ``pid``, dans l'enveloppe, est celui du processus qui écrit
   * - ``state``
     - état demandé : ``deleted``, ``suspended``, ``waiting`` ou ``active``
   * - ``reason``
     - ``pid-reused`` ou ``pid-unverified``

mailbox_limit_invalid
~~~~~~~~~~~~~~~~~~~~~

Une taille nulle est refusée pour la file des messages non réclamés.

Niveau : ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``mailbox``
     - boîte aux lettres concernée
   * - ``value``
     - valeur refusée (nombre)
   * - ``kept``
     - taille gardée (nombre)

config_invalid
~~~~~~~~~~~~~~

Une valeur du fichier de configuration est refusée.

Niveau : ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``file``
     - fichier lu
   * - ``key``
     - clé
   * - ``value``
     - valeur refusée
   * - ``kept``
     - valeur gardée (nombre)

tick_overrun
~~~~~~~~~~~~

Un ``TickerBehaviour`` a manqué des échéances.

Niveau : ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``missed``
     - nombre d'échéances manquées (nombre)

async_start
~~~~~~~~~~~

Un calcul confié à ``runAsync()`` commence.

Niveau : ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``label``
     - étiquette donnée par l'application

async_end
~~~~~~~~~

Le calcul est fini ; son résultat est remis au behaviour.

Niveau : ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``label``
     - étiquette donnée par l'application

sim_livelock
~~~~~~~~~~~~

La simulation s'arrête : trop de pas au même instant virtuel.

Niveau : ``error``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``steps``
     - nombre de pas faits à cet instant (nombre)

log
~~~

Une ligne du journal texte (``LOG_WARNING``, ``LOG_ERROR``, ``LOG_CRITICAL``), recopiée dans le journal JSON.

Niveau : ``warning``, ``error``, ``critical``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``source``
     - fonction qui a écrit la ligne
   * - ``message``
     - texte de la ligne

Plans
-----

plan_start
~~~~~~~~~~

Un behaviour de plan démarre.

Niveau : ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``label``
     - étiquette donnée par l'application
   * - ``mode``
     - ``online`` ou ``offline``

plan_ready
~~~~~~~~~~

Un plan est trouvé et adopté.

Niveau : ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``label``
     - étiquette donnée par l'application
   * - ``steps``
     - nombre d'étapes (nombre)
   * - ``seconds``
     - durée du calcul, en secondes (nombre)

plan_replan
~~~~~~~~~~~

Le plan est recalculé.

Niveau : ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``label``
     - étiquette donnée par l'application
   * - ``replan``
     - numéro du recalcul (nombre)
   * - ``executed``
     - étapes déjà faites (nombre)

plan_deviation
~~~~~~~~~~~~~~

Le monde diffère de l'état attendu après une étape.

Niveau : ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``label``
     - étiquette donnée par l'application
   * - ``executed``
     - étapes déjà faites (nombre)

plan_end
~~~~~~~~

Le plan est fini.

Niveau : ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``label``
     - étiquette donnée par l'application
   * - ``outcome``
     - ``succeeded``, ``failed`` ou ``cancelled``
   * - ``reason``
     - cause d'un échec
   * - ``executed``
     - étapes faites (nombre)
   * - ``replans``
     - nombre de recalculs (nombre)

step_start
~~~~~~~~~~

Une étape du plan commence.

Niveau : ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``label``
     - étiquette donnée par l'application
   * - ``index``
     - rang de l'étape (nombre)
   * - ``action``
     - action de l'étape

step_end
~~~~~~~~

Une étape du plan est finie.

Niveau : ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``label``
     - étiquette donnée par l'application
   * - ``index``
     - rang de l'étape (nombre)
   * - ``ok``
     - vrai si elle a réussi (booléen)

pddl_unpruned_load
~~~~~~~~~~~~~~~~~~

Le validateur de plans PDDL charge la tâche sans élagage des actions statiques.

Niveau : ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``domain``
     - nom du domaine
   * - ``problem``
     - nom du problème

Agents LLM et scripts Python
----------------------------

python_start
~~~~~~~~~~~~

Le script Python d'un ``PythonBehaviour`` est lancé.

Niveau : ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``python``
     - interpréteur
   * - ``script``
     - script lancé

python_exit
~~~~~~~~~~~

Le script Python s'est terminé.

Niveau : ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``status``
     - code de sortie (nombre)
   * - ``expected``
     - vrai si le behaviour avait demandé l'arrêt (booléen)

python_protocol_v1
~~~~~~~~~~~~~~~~~~

Le script parle l'ancien protocole (sans identifiant) : accepté, à migrer.

Niveau : ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``script``
     - script concerné

llm_request
~~~~~~~~~~~

Une question est envoyée au script.

Niveau : ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``id``
     - numéro de la question posée au script (nombre)
   * - ``kind``
     - nature de la question (``message``, ``tick``, ``tool_result``...)

llm_response
~~~~~~~~~~~~

Le script a répondu à une question.

Niveau : ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``id``
     - numéro de la question posée au script (nombre)
   * - ``actions``
     - nombre d'actions demandées (nombre)

llm_spontaneous
~~~~~~~~~~~~~~~

Le script demande des actions sans répondre à une question.

Niveau : ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``actions``
     - nombre d'actions demandées (nombre)

llm_timeout
~~~~~~~~~~~

Une question est restée sans réponse jusqu'à son délai.

Niveau : ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``id``
     - numéro de la question posée au script (nombre)
   * - ``kind``
     - nature de la question

llm_late_response
~~~~~~~~~~~~~~~~~

Une réponse arrive après le délai de sa question : elle est ignorée.

Niveau : ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``id``
     - numéro de la question (nombre), ou le texte ``v1`` pour un script de l'ancien protocole

llm_unknown_re
~~~~~~~~~~~~~~

Une réponse porte le numéro d'une question inconnue.

Niveau : ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``id``
     - numéro de la question posée au script (nombre)

llm_bad_json
~~~~~~~~~~~~

Une ligne du script n'est pas le JSON attendu.

Niveau : ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``line``
     - la ligne entière

llm_bad_action
~~~~~~~~~~~~~~

Une action demandée par le script est mal formée.

Niveau : ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``action``
     - l'action entière, en JSON

llm_replay_open
~~~~~~~~~~~~~~~

Un enregistrement est ouvert pour rejouer les réponses du script.

Niveau : ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``path``
     - fichier de l'enregistrement
   * - ``entries``
     - réponses lues (nombre)
   * - ``ignored``
     - lignes illisibles ignorées (nombre)

llm_replay
~~~~~~~~~~

``TextModel`` rend une réponse enregistrée au lieu d'appeler le LLM.

Niveau : ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``label``
     - étiquette donnée par l'application

llm_replay_miss
~~~~~~~~~~~~~~~

Aucune réponse enregistrée pour cette question.

Niveau : ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``id``
     - numéro de la question posée au script (nombre)
   * - ``kind``
     - nature de la question
   * - ``request``
     - la question entière
   * - ``label``
     - étiquette de l'appel (``TextModel``)

llm_call_timeout
~~~~~~~~~~~~~~~~

Un appel de ``TextModel`` au LLM n'a pas répondu à temps.

Niveau : ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``label``
     - étiquette donnée par l'application
   * - ``provider``
     - fournisseur LLM

tool_call
~~~~~~~~~

Le script demande l'appel d'un outil.

Niveau : ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``tool``
     - nom de l'outil
   * - ``call_id``
     - identifiant de l'appel d'outil

tool_result
~~~~~~~~~~~

Le résultat d'un outil est rendu au script.

Niveau : ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``tool``
     - nom de l'outil
   * - ``call_id``
     - identifiant de l'appel d'outil
   * - ``ok``
     - vrai si l'outil a réussi (booléen)

action_validated
~~~~~~~~~~~~~~~~

Une action demandée par le script a passé tous les validateurs.

Niveau : ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``action``
     - ``send`` ou le nom de l'outil
   * - ``to``
     - destinataire (``send``)
   * - ``call_id``
     - identifiant de l'appel d'outil
   * - ``validators``
     - nombre de validateurs passés (nombre)

action_rejected
~~~~~~~~~~~~~~~

Un validateur a refusé une action demandée par le script : elle n'est pas faite.

Niveau : ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Champ
     - Sens
   * - ``subject``
     - agent dont parle l'événement
   * - ``action``
     - ``send`` ou le nom de l'outil
   * - ``to``
     - destinataire (``send``)
   * - ``call_id``
     - identifiant de l'appel d'outil
   * - ``validator``
     - validateur qui a refusé
   * - ``reason``
     - raison du refus
