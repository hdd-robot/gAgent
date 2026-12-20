Logging structuré (JSON Lines)
===============================

gAgent dispose de deux systèmes de logs indépendants et complémentaires :

.. list-table::
   :header-rows: 1
   :widths: 18 32 50

   * - Mode
     - Activation
     - Format
   * - **Texte**
     - toujours actif (stdout)
     - ``YYYY-MM-DD HH:MM:SS [LVL] msg``
   * - **JSON Lines**
     - variable ``GAGENT_LOG_DIR`` ou ``GAGENT_LOG``
     - un objet JSON par ligne

Le journal JSON sert à suivre une erreur d'un agent à l'autre : chaque
ligne dit quel processus l'a écrite et quand, chaque message ACL porte un
identifiant qu'on retrouve à l'envoi et à la réception, et l'outil
``gagent-trace`` fusionne les journaux et cherche ce qui s'est mal passé.
Le format convient aussi à **ELK** (Elasticsearch/Kibana) ou à
**Grafana/Loki**. La liste des événements et de leurs champs est sur la
page :doc:`log_events`.

Activation
----------

.. code-block:: bash

   # Un fichier par processus : logs/<agent>-<pid>.jsonl
   GAGENT_LOG_DIR=logs ./mon_application

   # Un seul fichier pour tous les processus
   GAGENT_LOG=gagent.jsonl ./mon_application

.. list-table::
   :header-rows: 1
   :widths: 25 75

   * - Variable
     - Effet
   * - ``GAGENT_LOG_DIR``
     - Dossier (créé au besoin) où chaque processus écrit son fichier :
       ``<agent>-<pid>.jsonl``, ou ``<programme>-<pid>.jsonl`` tant que le
       processus n'a pas d'agent (le programme qui lance les agents, une
       simulation). C'est le mode conseillé.
   * - ``GAGENT_LOG``
     - Un fichier, partagé par tous les processus. Avec plusieurs
       processus, une ligne très longue peut y être écrite en plusieurs
       morceaux et se mélanger avec celle d'un autre processus : préférez
       ``GAGENT_LOG_DIR``.
   * - ``GAGENT_RUN``
     - Nom de l'exécution : il devient le champ ``run`` de toutes les lignes
       (voir « Contexte »). Sans effet si le JSON n'est pas actif.

Si les deux sont définies, ``GAGENT_LOG_DIR`` l'emporte. Dans le code,
``Logger::setJsonDir(dossier)`` et ``Logger::setJsonFile(fichier)`` font la
même chose, et ``setJsonSink(&flux)`` envoie les lignes vers un flux (tests,
trace d'une simulation).

Chaque ligne est écrite d'un seul appel, sans tampon : si un processus
s'arrête brutalement, tout ce qu'il a écrit jusque-là est dans son fichier.

Sans aucune de ces variables, ``LOG_JSON`` ne fait rien et ne calcule
même pas ses champs. Elles sont lues au premier ``LOG_JSON`` du processus :
un ``setenv()`` au début de ``main()`` est pris en compte.

Format d'une ligne
------------------

Chaque ligne est un objet JSON autonome (JSON Lines / NDJSON). Elle commence
toujours par la même enveloppe, dans le même ordre :

.. code-block:: json

   {"schema":1,"ts":"2026-03-24T10:00:00.123Z","mono_us":81234567,"seq":12,"agent":"alice","pid":4242,"level":"info","event":"acl_send","from":"alice","to":"bob","perf":"request","conv":"cnp-alice-75727","msg":"m39u-186jwkq-7","content":"compute-plan"}

.. list-table::
   :header-rows: 1
   :widths: 15 85

   * - Champ
     - Description
   * - ``schema``
     - Numéro du format de la ligne : ``1``. Il changera si un champ de
       l'enveloppe change de sens.
   * - ``ts``
     - Horodatage UTC ISO 8601 à la milliseconde
       (``YYYY-MM-DDTHH:MM:SS.mmmZ``) ; en simulation, le temps virtuel
       compté depuis 1970.
   * - ``vt_us``
     - Temps virtuel en microsecondes (nombre). Seulement en simulation.
   * - ``mono_us``
     - Horloge monotone de la machine, en microsecondes (nombre) : elle
       ne recule jamais, même si l'heure de la machine est corrigée. Elle
       sert à mesurer une durée entre deux lignes d'un même processus.
       Absent en simulation.
   * - ``seq``
     - Numéro de la ligne dans son processus (nombre), à partir de 0 : un
       trou veut dire qu'il manque des lignes.
   * - ``agent``
     - Agent qui écrit la ligne : celui du processus. Absent quand le
       processus n'a pas d'agent (le programme qui lance les agents, une
       simulation). L'agent dont parle un événement est dans son champ
       ``subject``.
   * - ``pid``
     - Processus qui a écrit la ligne (nombre). Absent en simulation.
   * - ``level``
     - ``debug``, ``info``, ``warning``, ``error`` ou ``critical``.
   * - ``event``
     - Nom de l'événement (voir :doc:`log_events`).

Viennent ensuite les champs du contexte (voir plus bas), puis ceux de
l'événement. Les nombres et les booléens sont écrits tels quels
(``"size":1024``, ``"ok":true``), le reste en texte. Les nombres ont
toujours un point décimal, quelle que soit la locale du programme.

Une ligne est toujours du JSON valide, en UTF-8 : un octet qui n'est pas de
l'UTF-8 (un contenu binaire, un texte dans un autre codage) est remplacé
par le caractère U+FFFD, et aucun nom de champ n'apparaît deux fois.

En simulation (``SimExecutor``), la ligne ne contient rien qui dépende de la
machine ou de l'exécution : ni ``pid``, ni ``mono_us``, et ``seq`` repart de
0 à chaque ``setJsonSink()``. Une même graine donne donc la même trace,
octet pour octet.

Suivre un message : le champ ``msg``
------------------------------------

À l'envoi, chaque message ACL reçoit un identifiant unique, porté par le
paramètre ``:X-gagent-msg-id`` (voir :ref:`acl-user-parameters`) : il
voyage avec le message, par ZeroMQ comme en simulation. Il est court :
``m<pid>-<aléa>-<numéro>``, en base 36. Les lignes
``acl_send``, ``acl_recv`` et ``acl_drop`` le donnent dans le champ ``msg``,
avec ``conv`` (la conversation) et, quand ils existent, ``reply_with`` et
``in_reply_to``.

.. code-block:: json

   {"schema":1,"ts":"...","mono_us":81234567,"seq":12,"agent":"alice","pid":4242,"level":"info","event":"acl_send","from":"alice","to":"bob","perf":"request","conv":"req-alice-1","msg":"m39u-186jwkq-7","content":"add(3,4)"}
   {"schema":1,"ts":"...","mono_us":81236011,"seq":5,"agent":"bob","pid":4250,"level":"info","event":"acl_recv","to":"bob","from":"alice","perf":"request","conv":"req-alice-1","msg":"m39u-186jwkq-7","content":"add(3,4)"}

Un envoi dont le ``msg`` n'apparaît dans aucun ``acl_recv`` n'est jamais
arrivé. Un message qui porte déjà un identifiant le garde ; un message reçu
sans identifiant (une autre plateforme FIPA) est accepté, avec ``msg`` vide.
``ACLMessage::getMessageId()`` rend l'identifiant d'un message reçu ; une
réponse créée par ``createReply()`` reçoit le sien à son envoi.

.. _log-blobs:

Contenus entiers
----------------

Le contenu d'un message est écrit en entier. Avec ``GAGENT_LOG_DIR``, une
valeur de plus de 64 Kio est écrite à part, une seule fois, dans
``<dossier>/blobs/<hash>``, et la ligne garde à sa place deux champs :

.. code-block:: json

   {"...":"...","event":"acl_send","msg":"m39u-186jwkq-8","content_blob":"a871e3d728329333","content_size":70000}

``content_blob`` est le nom du fichier, ``content_size`` la taille en
octets. Le fichier est écrit sous un nom provisoire puis renommé : un
fichier de ``blobs/`` est toujours entier. Avec ``GAGENT_LOG`` ou un flux,
tout reste dans la ligne.

.. warning::

   Avec ``GAGENT_LOG`` (un seul fichier) et plusieurs processus, une ligne
   très longue, comme un contenu de plusieurs dizaines de kilo-octets, peut
   être écrite en plusieurs morceaux et se mélanger avec la ligne d'un
   autre processus. Ces lignes sont alors illisibles (``gagent-trace`` les
   compte). Avec ``GAGENT_LOG_DIR``, chaque processus a son fichier : cela
   n'arrive pas. C'est le mode conseillé.

Journal texte dans le journal JSON
----------------------------------

Quand le JSON est actif, ``LOG_WARNING``, ``LOG_ERROR`` et ``LOG_CRITICAL``
écrivent aussi une ligne JSON, événement ``log`` :

.. code-block:: json

   {"schema":1,"ts":"...","mono_us":81300000,"seq":13,"agent":"alice","pid":4242,"level":"error","event":"log","source":"setup","message":"fichier de configuration illisible"}

Utilisation depuis le code C++
-------------------------------

La macro ``LOG_JSON`` est disponible en incluant ``Logger.hpp`` :

.. code-block:: cpp

   #include <gagent/utils/Logger.hpp>

   // Dans un Behaviour ou un Agent
   LOG_JSON("mon_event",
       {"subject", "bob"},                // l'agent dont parle l'événement
       {"detail", some_string},           // texte
       {"count",  n},                     // nombre
       {"ok",     true},                  // booléen
       gagent::LogField::raw("args", json_text),        // JSON déjà formé
       gagent::LogField::ifSet("note", maybe_empty));   // omis si vide

``LOG_JSON_WARNING`` et ``LOG_JSON_ERROR`` écrivent la même ligne au niveau
``warning`` ou ``error``. Les champs ne sont calculés que si le JSON est
actif. Le champ ``agent`` de l'enveloppe est toujours l'agent du processus :
pour nommer un autre agent, employez ``subject``. Un champ qui porte le nom
d'un champ de l'enveloppe ou du contexte est écrit avec un tiret bas devant
(``_pid``, ``_agent``) ; un nom déjà dans la ligne reçoit un numéro
(``k_2``). ``LogField::raw()`` attend du JSON : un texte qui n'en est pas
est écrit comme un texte.

Le code existant se compile sans changement : ``{"count", std::to_string(n)}``
écrit toujours un texte. Appel direct sur le singleton :

.. code-block:: cpp

   gagent::Logger::getInstance().logJson("mon_event", {
       {"key", "value"},
   });
   gagent::Logger::getInstance().logJson(gagent::LogLevel::WARNING, "mon_event", {
       {"key", "value"},
   });

Contexte
~~~~~~~~

``Logger::setContext()`` ajoute des champs à toutes les lignes du
processus, juste après l'enveloppe : le nom de l'expérience, le numéro de
l'essai...

.. code-block:: cpp

   gagent::Logger::setContext({{"run", "2026-12-20-a"}, {"trial", 3}});

Les agents lancés ensuite (``init()``) héritent du contexte. Un nouvel appel
le remplace ; une liste vide le retire.

Pour relier les journaux de programmes lancés séparément (la plateforme,
l'application, un outil), définissez la variable ``GAGENT_RUN`` dans leur
environnement : sa valeur devient le champ ``run`` de toutes leurs lignes,
juste après l'enveloppe, sans rien changer au code.

.. code-block:: bash

   export GAGENT_RUN=essai-2026-12-20-a GAGENT_LOG_DIR=logs
   ./agentplatform &
   ./mon_application
   jq 'select(.run=="essai-2026-12-20-a")' logs/*.jsonl

Un ``run`` posé par ``setContext()`` remplace celui de ``GAGENT_RUN`` : ce
que le programme dit lui-même l'emporte sur son environnement.

Secrets
~~~~~~~

Une valeur qui ne doit jamais être écrite (clé d'API, jeton, mot de passe)
se déclare :

.. code-block:: cpp

   gagent::Logger::hideSecret(api_key);

À partir de là, partout où elle apparaît dans un texte du journal JSON
(une valeur, ou un texte à l'intérieur d'un ``LogField::raw()``) ou dans
une ligne du journal texte, elle est remplacée par ``***``. Les nombres et
les booléens ne sont jamais changés : déclarer ``8080`` ne touche pas
``"port":8080``. Déclarez-la avant de lancer les agents, qui héritent de la
liste. Seules les valeurs déclarées sont cachées : une clé écrite sous une
autre forme (encodée, coupée) ne l'est pas.

Un seul cas est automatique, celui des variables données à un script
Python : ``PythonBehaviour`` (à son démarrage) et ``llm::PythonModel`` (à sa
construction) déclarent la valeur de chaque variable de leur configuration
(``PythonConfig::env``, ``PythonModelConfig::env``) dont le nom contient
``KEY``, ``TOKEN``, ``SECRET`` ou ``PASSWORD`` (majuscules ou minuscules),
par exemple ``OPENAI_API_KEY``. Les variables du reste de l'environnement
ne sont pas regardées. Pour faire de même avec vos propres variables :

.. code-block:: cpp

   gagent::Logger::hideSecretVariables(mes_variables);   // std::map<std::string, std::string>
   bool secret = gagent::Logger::isSecretName("DB_PASSWORD");   // vrai

Lire les journaux : ``gagent-trace``
------------------------------------

``gagent-trace`` (Python, bibliothèque standard seulement) est installé
dans ``bin/`` ; depuis les sources, ``python/gagent-trace`` ou
``python3 -m gagent_py.trace``. Chaque commande prend un ou plusieurs
dossiers ou fichiers ``.jsonl``.

.. list-table::
   :header-rows: 1
   :widths: 38 62

   * - Commande
     - Effet
   * - ``gagent-trace merge logs/``
     - Toutes les lignes, de tous les processus, dans l'ordre du temps
       (``-o fichier`` pour les écrire dans un fichier). L'ordre de chaque
       processus est gardé, et une réception ne passe jamais avant l'envoi
       du même message, même si deux machines ne sont pas à la même heure.
       À la même milliseconde, ``mono_us`` départage deux processus d'une
       même machine.
   * - ``gagent-trace conv <id> logs/``
     - Une conversation de bout en bout : ses envois, réceptions et
       pertes, une ligne lisible chacune (``--json`` : les lignes telles
       quelles ; ``--full`` : contenus entiers).
   * - ``gagent-trace check logs/``
     - Ce qui s'est mal passé (voir ci-dessous). Code de sortie 0 si rien
       n'est signalé, 1 sinon ; ``--json`` pour un résultat à relire par
       un programme.
   * - ``gagent-trace seq logs/``
     - Diagramme de séquence des messages, en texte ; ``--format mermaid``
       pour Mermaid ; ``--conv <id>`` pour une seule conversation.

``check`` signale :

- les messages envoyés et jamais reçus (un ``acl_send`` dont le ``msg``
  n'est dans aucun ``acl_recv`` ni ``acl_drop``) ;
- les demandes restées sans réponse (``request``, ``query-if``,
  ``query-ref``, ``cfp``, ``propose``, ``subscribe``, ``request-when``,
  ``request-whenever`` : aucun message du destinataire de la demande dans
  la même conversation, ni en réponse à son ``reply_with`` ; la réponse
  d'un autre participant ne compte pas) ;
- les messages jetés (``acl_drop``) ;
- les exceptions dans un behaviour (``behaviour_exception``) ;
- les signaux non envoyés (``signal_withheld``) ;
- les autres lignes de niveau ``error`` ou ``critical``.

Un message envoyé à un processus dont le journal n'est pas dans le dossier
(un agent d'une autre machine, par exemple) est signalé comme jamais reçu :
rassemblez les journaux de toutes les machines avant de lancer ``check``.

.. code-block:: text

   $ gagent-trace seq logs/ --conv req-alice-1
        alice           bob
          |-- request -->|
          |<-- inform ---|
          |              |

Dans un diagramme, ``x`` marque un message jeté et ``?`` un message jamais
reçu.

Exploitation avec jq
--------------------

.. code-block:: bash

   # Suivre les messages en temps réel
   tail -f gagent.jsonl | jq .

   # Filtrer les envois d'une conversation
   jq 'select(.event=="acl_send" and .conv=="cnp-alice-75727")' gagent.jsonl

   # Compter les messages par performative
   jq -r '.perf' gagent.jsonl | sort | uniq -c | sort -rn

   # Ce qu'un agent a écrit, et ce qui parle de lui
   jq 'select(.agent=="alice" or .subject=="alice")' gagent.jsonl

   # Avertissements et erreurs, tous processus confondus
   cat logs/*.jsonl | jq 'select(.level!="info")'

Intégration ELK / Grafana Loki
--------------------------------

Le format JSON Lines est nativement reconnu par **Filebeat** :

.. code-block:: yaml

   # filebeat.yml (extrait)
   filebeat.inputs:
     - type: log
       paths: ["/var/log/gagent/*.jsonl"]
       json.keys_under_root: true
       json.add_error_key: true

   output.elasticsearch:
     hosts: ["localhost:9200"]

Pour **Grafana Loki** avec Promtail :

.. code-block:: yaml

   # promtail-config.yml (extrait)
   scrape_configs:
     - job_name: gagent
       static_configs:
         - targets: [localhost]
           labels:
             job: gagent
             __path__: /var/log/gagent/*.jsonl
       pipeline_stages:
         - json:
             expressions:
               event: event
               agent: agent
               perf: perf
