API - Environnement
===================

Module ``gagent/env`` : environnement partagé (le tableau blanc des agents)
et pile de snapshots NSAP. Clients : ``gagent/platform/EnvClient.hpp``.

Entrées
-------

L'environnement tient des **entrées**. Une entrée n'est pas forcément un
agent : un agent peut y écrire des objets (``cube-1``, ``table``...).

.. list-table::
   :widths: 25 75
   :header-rows: 1

   * - Champ
     - Rôle
   * - ``id``
     - Identifiant de l'entrée (texte libre, 1024 octets au plus)
   * - ``type``
     - ``agent``, ``object`` ou un nom libre (lettres, chiffres, ``_ - .``)
   * - ``author`` / ``created_by``
     - Auteur de la dernière écriture et de la création : le nom de l'agent
       qui a écrit, noté par l'environnement (voir « Auteur »)
   * - ``created_ms`` / ``modified_ms``
     - Dates de création et de dernière écriture (ms depuis 1970)
   * - ``version``
     - Numéro de la dernière écriture. Le compteur est **global** : il
       augmente de 1 à chaque écriture dans tout l'environnement
   * - ``expires_ms``
     - Échéance, si l'entrée a une durée de vie (``ttl_ms``) : elle est
       alors effacée seule, avec un événement ``expired``
   * - ``attrs``
     - Attributs : un objet JSON, toutes clés et valeurs gardées (UTF-8,
       nombres, listes...)

Environnement
-------------

.. doxygenclass:: gagent::Environnement
   :members:

``start()`` (appelé par ``AgentCore::initEnvironnementSystem()``) ouvre les
trois voies de l'environnement, puis exécute ``event_loop()``. Pour un
environnement sans boucle (un test, un outil), ``open()`` et ``close()``
suffisent. ``open()`` refuse un espace déjà servi par un environnement
vivant.

Méthodes NSAP
~~~~~~~~~~~~~

.. list-table::
   :widths: 30 15 55
   :header-rows: 1

   * - Méthode
     - Retour
     - Description
   * - ``push_nsap()``
     - ``int``
     - Empile l'état courant. Retourne la taille de la pile.
   * - ``pull_nsap()``
     - ``int``
     - Restaure le snapshot le plus récent (LIFO). Retourne la taille
       restante, ``-1`` si vide. Les abonnés reçoivent un événement
       ``reset``.
   * - ``clear_nsap()``
     - ``void``
     - Vide toute la pile sans modifier l'état courant.
   * - ``get_nsaps()``
     - ``map<int,string>*``
     - Retourne l'index ``{ séquence -> timestamp ISO }``.
   * - ``peek_nsap(seq)``
     - ``string``
     - Un snapshot en JSON, avec sa date, sans le restaurer ni le
       retirer (``""`` s'il n'existe pas).

Voir :doc:`../pages/nsap` pour des exemples complets.

Les trois voies
---------------

.. list-table::
   :widths: 18 32 50
   :header-rows: 1

   * - Voie
     - Point d'accès (local)
     - Rôle
   * - Écritures
     - ``ipc:///tmp/gagent_env.in`` (ZeroMQ PUSH -> PULL)
     - Une ligne JSON par écriture, 64 Ko au plus. L'envoi ne bloque
       jamais : si l'environnement est absent ou débordé, l'écriture est
       perdue et comptée (``EnvClient::droppedWrites()``).
   * - Lectures
     - ``/tmp/gagent_env.sock`` (socket Unix)
     - Une commande par connexion, une réponse JSON sur une ligne. Un
       thread par client, délai de 5 s, ligne bornée.
   * - Événements
     - ``ipc:///tmp/gagent_env.pub`` (ZeroMQ PUB -> SUB)
     - Un événement JSON par changement (voir ``EnvSubscription``).

Avec ``GAGENT_INSTANCE=x``, les chemins deviennent
``/tmp/gagent_x_env.sock``, ``ipc:///tmp/gagent_x_env.in`` et ``.pub`` :
deux plateformes sur une même machine ont chacune leur tableau blanc.

Accès distant : un environnement lancé avec ``GAGENT_ENV_PORT=N`` écoute
aussi en TCP sur ``GAGENT_ENV_BIND`` (défaut ``127.0.0.1``) : écritures
sur ``N``, événements sur ``N+1``, lectures sur ``N+2``. Un client avec
``GAGENT_ENV_HOST=ip`` et ``GAGENT_ENV_PORT=N`` passe par TCP.

Auteur
~~~~~~

L'auteur d'une écriture est le nom de l'agent qui l'envoie. La plateforme
le remplit elle-même, comme l'expéditeur d'un message ACL : l'agent n'a
rien à fournir. L'environnement reconnaît le processus qui écrit par son
pid, donné par le noyau (socket local). Ce processus porte le nom de son
agent : ``Agent`` le pose au démarrage (``EnvClient::setDefaultAuthor``).
Le nom est retenu à la première écriture du processus et lui reste ; un
autre processus vivant ne peut pas le prendre. Un programme sans nom écrit
comme ``pid:<pid>``. En TCP, le noyau ne donne pas le pid : l'auteur est
``<nom>@<ip>``.

Un agent peut écrire une entrée qui n'est pas lui : l'agent ``camera``
écrit l'objet ``cube-1``. L'auteur est alors ``camera``, l'id reste
``cube-1``. Chaque événement porte l'auteur de l'écriture qui l'a causé
(``env`` pour une expiration), et chaque lecture l'auteur de la création
et de la dernière écriture de chaque entrée.

Commandes de lecture
~~~~~~~~~~~~~~~~~~~~

.. list-table::
   :widths: 30 70
   :header-rows: 1

   * - Commande
     - Réponse
   * - ``GET_AGENTS``
     - ``{width, height, agents:[...]}`` : les champs d'affichage
       (``id``, ``name``, ``x``, ``y``, ``shape``...) et, pour chaque
       entrée, ``type`` et ``attrs`` (toutes les clés)
   * - ``GET_NSAP``
     - ``{count, snaps:[{seq, timestamp},...]}``
   * - ``GET <id>``
     - ``{found, version, entry}``
   * - ``QUERY <filtre>``
     - ``{epoch, version, entries:[...]}`` ; filtre JSON :
       ``{"type":"object", "id_prefix":"cube-", "where":{"color":"rouge"}}``
   * - ``SINCE <n>``
     - ``{epoch, version, reset:false, events:[...]}`` : tout ce qui a
       changé après la version ``n``, effacements compris. Si ``n`` est
       trop ancien (journal de 10 000 événements) ou inconnu :
       ``reset:true`` et ``entries`` (toutes les entrées)
   * - ``JOURNAL [n]``
     - ``{epoch, version, size, events:[...]}`` : les ``n`` derniers
       événements gardés (tous sans ``n``), chacun avec sa date
       (``time_ms``), son auteur et sa version. Le journal garde 10 000
       événements par défaut : ``setJournalSize(n)`` ou
       ``GAGENT_ENV_JOURNAL=n``
   * - ``VERSION``
     - ``{epoch, version}``
   * - ``PEEK_NSAP <seq>``
     - ``{seq, timestamp, time_ms, version, entries:[...]}``
   * - ``STATS``
     - Compteurs (entrées, écritures appliquées et refusées...)
   * - ``WRITE <json>``
     - Une écriture avec accusé : ``{ok, version}`` ou ``{ok:false, error}``

Écritures
~~~~~~~~~

.. code-block:: text

   {"op":"put",    "id":"cube-1", "type":"object", "author":"robot",
    "attrs":{"color":"rouge"}, "ttl_ms":5000}
   {"op":"merge",  "id":"cube-1", "attrs":{"color":"bleu", "old":null}}
   {"op":"unset",  "id":"cube-1", "keys":["color"]}
   {"op":"delete", "id":"cube-1"}
   {"op":"broadcast", "content":"bonjour"}

- ``put`` remplace toute l'entrée ; ``merge`` ne remplace que les clés
  données (une valeur ``null`` retire la clé) et crée l'entrée si besoin ;
  ``unset`` retire des clés ; ``delete`` efface l'entrée ; ``broadcast``
  diffuse un message (texte ou JSON) sur le canal de l'espace.
- ``ttl_ms`` : durée de vie depuis l'écriture (``0`` : sans échéance).
  Absent : ``put`` retire l'échéance, ``merge`` et ``unset`` la gardent.
- ``put`` sans ``id`` : l'environnement prend la valeur de la clé ``id``
  (``link_id``) des attributs, sinon l'auteur. C'est ce que fait
  ``Agent::attributUpdated()``.

Événements
~~~~~~~~~~

.. code-block:: text

   {"event":"updated", "epoch":..., "version":42, "time_ms":...,
    "id":"cube-1", "type":"object", "author":"camera",
    "changed":["color"], "old":{"color":"rouge"}, "new":{"color":"bleu"},
    "entry":{...}}

``event`` vaut ``created``, ``updated``, ``deleted``, ``expired``,
``broadcast`` (avec ``content``) ou ``reset`` (snapshot restauré).
``epoch`` change quand l'environnement est relancé. Tous les abonnés
reçoivent les événements dans le même ordre : celui du numéro de version
global.

Diffusion : un canal par espace. Un message diffusé
(``EnvClient::broadcast``) est reçu par tous les abonnés, sans abonnement
particulier ; un abonné s'en retire avec ``EnvFilter::broadcasts = false``
(ou ``EnvWatchBehaviour::setBroadcasts(false)``).

EnvClient
---------

``gagent::platform::EnvClient`` : lectures et écritures.

.. list-table::
   :widths: 40 60
   :header-rows: 1

   * - Méthode
     - Description
   * - ``getAgents()``, ``getNsap()``
     - JSON de ``GET_AGENTS``, ``GET_NSAP`` (``""`` si env absent)
   * - ``get(id)``, ``query(filtre)``, ``since(n)``, ``peekNsap(seq)``, ``stats()``
     - Les commandes de lecture
   * - ``version()``
     - Version courante, ``-1`` si env absent
   * - ``put``, ``merge`` (``map<string,string>``)
     - Écriture d'attributs texte
   * - ``putJson``, ``mergeJson`` (texte JSON)
     - Écriture d'attributs JSON quelconques
   * - ``unset(id, clés)``, ``remove(id)``
     - Retirer des clés, effacer une entrée
   * - ``broadcast(texte)``, ``broadcastJson(json)``
     - Diffuser un message sur le canal de l'espace
   * - ``journal(n)``
     - Les ``n`` derniers événements du journal
   * - ``droppedWrites()``, ``flush()``
     - Écritures perdues ; livrer ce qui attend (avant ``_exit``)

Chaque écriture prend des ``Options`` : ``type``, ``ttl_ms`` et ``sync``
(``true`` : par le socket, attend l'accusé). L'auteur n'en fait pas
partie : l'environnement le note lui-même.

.. code-block:: cpp

   #include <gagent/platform/EnvClient.hpp>
   using gagent::platform::EnvClient;

   EnvClient env;
   EnvClient::Options o;
   o.type   = "object";
   o.ttl_ms = 5000;                       // disparaît dans 5 s sans nouvelle
   env.putJson("cube-1", R"({"color":"rouge","confidence":0.8})", o);
   env.merge("cube-1", {{"color", "bleu"}});

   std::string cubes = env.query(R"({"type":"object","id_prefix":"cube-"})");

EnvSubscription
---------------

``gagent::platform::EnvSubscription`` : être prévenu au lieu de relire.

.. code-block:: cpp

   gagent::platform::EnvSubscription::Filter f;
   f.type      = "object";
   f.id_prefix = "cube-";       // ou f.id = "cube-1"
   f.keys      = {"pos"};       // "updated" seulement si pos a changé
   gagent::platform::EnvSubscription sub(f);

   while (true) {
       std::string ev = sub.next(1000);   // "" si rien en 1 s
       if (!ev.empty()) traiter(ev);
   }

L'abonné ne perd rien en silence : si un numéro de version saute, si
l'environnement est relancé ou si un snapshot est restauré, il se
rattrape seul par ``SINCE``. Il reçoit alors les événements manqués, ou un
événement ``reset`` qui porte toutes les entrées (``entries``). Un abonné
peut aussi partir d'une version passée (``from_version``).

EnvWatchBehaviour
-----------------

``gagent::EnvWatchBehaviour`` (``gagent/env/EnvWatchBehaviour.hpp``) : un
behaviour qui dort tant que rien n'arrive, et dont ``onEvent()`` reçoit,
dans la boucle de l'agent, chaque événement qui passe son filtre. En mode
``Once``, il s'arrête après le premier ; en mode ``Always``, il dure autant
que l'agent. Il reçoit aussi les diffusions (sauf ``setBroadcasts(false)``).

.. code-block:: cpp

   class Vigie : public gagent::EnvWatchBehaviour {
   public:
       explicit Vigie(gagent::Agent* ag) : EnvWatchBehaviour(ag, filtre()) {}

       static gagent::platform::EnvFilter filtre() {
           gagent::platform::EnvFilter f;
           f.type = "object";
           f.keys = {"pos"};
           return f;
       }

       void onEvent(const gagent::EnvEvent& ev) override {
           if (ev.kind == "updated")
               std::cout << ev.id << " : " << ev.old_values.at("pos") << " -> "
                         << ev.new_values.at("pos") << " (" << ev.author
                         << ", version " << ev.version << ")\n";
           else if (ev.kind == "broadcast")
               std::cout << ev.author << " diffuse : " << ev.content << "\n";
       }
   };

   // dans setup() :
   addBehaviour(new Vigie(this));

``EnvEvent`` : ``kind`` (created, updated, deleted, expired, broadcast,
reset), ``id``, ``type``, ``author``, ``version``, ``time_ms``,
``changed``, ``old_values``, ``new_values``, ``content`` et ``json``
(l'événement complet). En local, le délai entre une écriture et l'appel de
``onEvent()`` est de l'ordre de la milliseconde (``test_environment`` le
mesure : cible 10 ms).

Agents
------

``Agent::attributUpdated()`` publie les attributs de l'agent : une entrée
de type ``agent``, remplacée en entier, dont l'auteur est l'agent. L'envoi
ne bloque pas. À l'arrêt de l'agent (fin normale, ``doDelete()``,
``SIGTERM``, Ctrl+C), l'entrée est effacée si l'agent en est encore
l'auteur. Après un crash, une durée de vie (``ttl_ms``) permet de ne pas
garder l'entrée pour toujours.

VisualAgent
-----------

Vue d'affichage d'une entrée, construite par ``make_agent()`` dans
``list_visual_agents`` (``id``, ``name``, position, forme...).

.. doxygenclass:: gagent::VisualAgent
   :members:
