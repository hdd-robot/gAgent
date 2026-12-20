Plateforme gAgent
=================

La plateforme gAgent est un **daemon FIPA** composé de trois services
regroupés dans un seul binaire (``gAgentPlatform``) lancé sous trois
noms différents via des symlinks.

.. figure:: /figures/fr/platform-binaries.svg
   :align: center


Démarrage
---------

Lancer la plateforme **avant** les agents :

.. code-block:: bash

   # Terminal dédié (ou en arrière-plan avec &)
   ./agentplatform

   # Résultat :
   # [Platform] AMS + DF démarrés
   # [AMS] socket Unix prêt : /tmp/gagent_ams.sock
   # [DF]  socket Unix prêt : /tmp/gagent_df.sock
   # [Platform] en attente (Ctrl+C pour arrêter)...

Arrêt propre avec ``Ctrl+C`` ou ``kill <pid>``.

``./agentplatform --fipa`` lance en plus les agents d'accueil ``df`` et
``ams`` : le DF et l'AMS répondent alors aussi à des messages ACL, comme le
demande FIPA. Voir :doc:`fipa_management`.

Configuration réseau
~~~~~~~~~~~~~~~~~~~~

Le fichier ``config.cfg`` (dans le répertoire courant) surcharge les
valeurs par défaut :

.. code-block:: text

   plt_address = "127.0.0.1";   # AMS + DF
   plt_port    = "40011";
   mng_address = "127.0.0.1";   # agentmanager (réservé Phase 2)
   mng_port    = "40012";
   mon_address = "127.0.0.1";   # agentmonitor UDP
   mon_port    = "40013";
   unclaimed_limit = 1000;      # file des messages que personne ne réclame

``unclaimed_limit`` est la taille maximale de la file des messages non
réclamés de chaque boîte aux lettres (voir :doc:`messaging`). La plateforme
l'écrit dans le fichier qu'elle génère pour les agents (``/tmp/gagent.cfg``,
ou ``/tmp/gagent_<instance>.cfg``), sous la forme ``unclaimed_limit=1000`` ;
``PlatformConfig::unclaimedLimit()`` la rend, 1000 si la clé est absente. Une
valeur nulle, négative ou illisible laisse 1000, avec la trace
``config_invalid``. ``Agent::setUnclaimedLimit()`` passe avant le fichier.

Cluster : adresse d'écoute
~~~~~~~~~~~~~~~~~~~~~~~~~~

.. code-block:: bash

   ./agentplatform --master --ip 192.168.1.10 --port 40011
   ./agentplatform --slave 192.168.1.10:40011 --ip 192.168.1.20

Avec ``--ip``, les serveurs TCP n'écoutent que sur cette adresse : l'AMS et
le DF du master, et le serveur de contrôle de l'esclave. Les esclaves, et
les agents des autres machines, joignent donc le master par cette adresse
(celle de ``--slave``). Les connexions de l'esclave vers le master partent
de son ``--ip`` : le master le voit sous l'adresse où il écoute. Sans
``--ip``, l'adresse de la machine est détectée et les serveurs écoutent sur
toutes les interfaces, comme avant. Les sockets Unix locaux ne changent pas.

Si l'adresse de ``--ip`` n'est pas une adresse de la machine (adresse
publique derrière un NAT, adresse de l'hôte vue d'un conteneur), les
serveurs écoutent sur toutes les interfaces et un avertissement est écrit
sur la sortie d'erreur ; l'adresse reste celle qui est annoncée aux autres
machines.

Plusieurs plateformes sur une machine
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

``GAGENT_INSTANCE`` sépare deux plateformes (deux expériences, une session
et ses tests) sur une même machine. Le nom s'ajoute aux sockets Unix, au
fichier de configuration, aux files ACL des agents et à l'environnement :

.. code-block:: bash

   export GAGENT_INSTANCE=essai1
   ./agentplatform      # /tmp/gagent_essai1_ams.sock, /tmp/gagent_essai1_df.sock,
                        # /tmp/gagent_essai1.cfg
   ./ma_simulation      # files ipc:///tmp/acl.essai1.<agent>,
                        # environnement /tmp/gagent_essai1_env.sock

Les agents, l'environnement et ``agentview`` lancés avec la même valeur
se retrouvent ; avec une autre valeur, ils ne se voient pas. Sans la
variable, les noms restent ceux par défaut (``/tmp/gagent_ams.sock``...).
Les ports TCP (mode maître/esclave) se règlent par les options de
``agentplatform``. À l'arrêt (Ctrl+C, ``quit``), la plateforme retire ses
sockets.

Commandes interactives
~~~~~~~~~~~~~~~~~~~~~~

Depuis le terminal où ``agentplatform`` tourne, on peut taper :

.. list-table::
   :header-rows: 1
   :widths: 15 85

   * - Commande
     - Effet
   * - ``dump``
     - Affiche le contenu de l'AMS et du DF
   * - ``quit``
     - Arrêt propre de la plateforme


AMS - Agent Management System
------------------------------

L'AMS est le **registre central** de la plateforme. Chaque agent doit
s'y enregistrer avant de pouvoir communiquer. L'enregistrement est
automatique dans ``Agent::_init()``.

Protocole (socket Unix ``/tmp/gagent_ams.sock``)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. code-block:: text

   -> REGISTER <nom> <pid> <adresse_mq>
   <- OK  |  ERROR already_registered

   -> DEREGISTER <nom>
   <- OK  |  ERROR not_found

   -> DEREGISTER <nom> failed <raison...>     (arrêt sur une erreur : événement dead)
   <- OK  |  ERROR not_found

   -> LOOKUP <nom>
   <- OK <nom> <pid> <adresse_mq> <état> <esclave|-> <début>  |  ERROR not_found

   -> SETSTATE <nom> <état>
   <- OK  |  ERROR not_found

   -> LIST
   <- OK <n>
   <- <nom> <pid> <adresse_mq> <état> <esclave|-> <début>
   <- ...

   -> SUBSCRIBE <nom>|*
   <- OK
   <- EVENT <genre> <nom> <pid> <adresse_mq> <état> <ip_esclave>|-
   <- PING            # toutes les 5 s sans événement

Un agent local mort (son processus n'existe plus, ou son pid a été repris
par un autre processus) est retiré par ``LOOKUP`` et ``LIST``, et son nom
peut être repris par ``REGISTER`` : un agent tué puis relancé sous le même
nom est accepté. Un pid inconnu (``-1``) n'est jamais déclaré mort.

``<début>`` est la date de démarrage du processus (champ 22 de
``/proc/<pid>/stat``), notée à l'inscription ; ``0`` si elle est inconnue.
Avec le pid, elle reconnaît le processus inscrit même si son pid est repris
(``AgentInfo::start``, voir :doc:`fipa_management`). Un agent d'un esclave
la donne lui-même, après son adresse IP : ``REGISTER <nom> <pid>
<adresse_mq> <ip_esclave> <début>``.

Compatibilité avec la version 3.7.0 : son AMS ne lit que le nom après
``DEREGISTER``, il traite donc ``DEREGISTER <nom> failed <raison>`` comme
``DEREGISTER <nom>`` (l'agent est retiré, la raison est perdue) ; de même il
ignore ``<début>`` dans ``REGISTER``. Un client 3.7.0 ignore le champ
``<début>`` des réponses. Un mot inconnu après le nom ne change rien non
plus pour l'AMS actuel.

``REGISTER_ENDPOINT`` ne remplace pas l'adresse d'un agent local en vie tenu
par un autre processus (``ERROR name_taken``) ; l'agent lui-même, ou un
remplaçant d'un agent mort, est accepté. Les serveurs AMS et DF attendent la
commande d'un client cinq secondes au plus, et refusent une ligne de plus de
256 Kio.

États valides : ``active`` | ``suspended`` | ``waiting`` | ``deleted``

Exemple Python (test/script)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. code-block:: python

   import socket

   def ams(cmd):
       s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
       s.connect('/tmp/gagent_ams.sock')
       s.sendall((cmd + '\n').encode())
       data = b''
       s.settimeout(0.5)
       try:
           while True:
               chunk = s.recv(256)
               if not chunk: break
               data += chunk
       except: pass
       s.close()
       return data.decode().strip()

   print(ams('LIST'))
   print(ams('LOOKUP alice'))
   print(ams('SETSTATE alice suspended'))


DF - Directory Facilitator
--------------------------

Le DF est l'**annuaire des services**. Un agent y publie les services
qu'il offre ; d'autres agents peuvent les découvrir par type ou
ontologie.

Protocole (socket Unix ``/tmp/gagent_df.sock``)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. code-block:: text

   -> REGISTER <agent> <type> <nom_svc> <langage> <ontologie> <protocole> <ownership>
   <- OK

   -> DEREGISTER <agent>
   <- OK

   -> SEARCH <type>
   <- OK <n>
   <- <agent> <type> <nom_svc> <langage> <ontologie> <protocole> <ownership>
   <- ...

   -> SEARCH_ONT <type> <ontologie>
   <- OK <n>
   <- ...

   -> SEARCH *
   <- OK <n>          # joker : retourne tous les services enregistrés
   <- ...

   -> SEARCH_PROP <type>|* <propriétés>
   <- OK <n>
   <- ...

   -> DEREGISTER_SERVICE <agent> <type> <nom_svc>
   <- OK  |  ERROR not_found

   -> SUBSCRIBE <type>|*
   <- OK
   <- EVENT <genre> <service>
   <- PING            # toutes les 5 s sans événement

Utiliser ``-`` pour les champs optionnels vides (ownership, protocole...).

``REGISTER`` accepte ensuite trois champs facultatifs : ``<ip_esclave>``,
``<propriétés>`` (``clé=valeur&clé=valeur``, octets spéciaux en ``%XX``) et
``<durée_ms>``. Chaque service rendu se termine par ses propriétés.

Intégration C++ (côté agent)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. code-block:: cpp

   #include <gagent/platform/DFClient.hpp>

   // Dans setup() :
   gagent::platform::DFClient df;
   df.registerService(
       agentId.getAgentName(),   // nom de l'agent
       "planning",               // type de service
       "mon-planificateur",      // nom du service
       "fipa-sl",                // langage
       "logistics"               // ontologie
   );

   // Depuis n'importe quel agent, chercher un planificateur :
   auto services = df.search("planning");
   auto services = df.search("planning", "logistics");  // + filtre ontologie

Propriétés et durée de vie
~~~~~~~~~~~~~~~~~~~~~~~~~~

.. code-block:: cpp

   gagent::platform::ServiceInfo s;
   s.agentName = "r2d2"; s.type = "skill"; s.serviceName = "go-near";
   s.properties = {{"effect", "(near ?r ?obj)"}, {"room", "kitchen"}};
   df.registerService(s);            // jusqu'au retrait ou à la mort
   df.registerService(s, 5000);      // expire après 5 s, sauf renouvellement

   auto r = df.searchByProperties("skill", {{"room", "kitchen"}});
   df.deregisterService("r2d2", "skill", "go-near");

Clés et valeurs sont quelconques, espaces compris. Un filtre exige la même
valeur exacte ; ``"*"`` cherche dans tous les types. Réenregistrer le même
service (mêmes champs, propriétés à part) remplace ses propriétés et relance
sa durée de vie.

Pour un critère plus libre, ``searchIf()`` applique votre test à chaque service
(ici ``unifies()`` est à vous) :

.. code-block:: cpp

   auto r = df.searchIf("skill", [&](const gagent::platform::ServiceInfo& s) {
       auto e = s.properties.find("effect");
       return e != s.properties.end() && unifies(e->second, "(near ?r apple-1)");
   });


Être prévenu : AMSWatchBehaviour et DFWatchBehaviour
----------------------------------------------------

Deux behaviours évitent d'interroger la plateforme en boucle. Le rappel
s'exécute sur le thread de l'agent, dans l'ordre des événements.

.. code-block:: cpp

   #include <gagent/platform/PlatformWatch.hpp>
   using namespace gagent::platform;

   class Guard : public AMSWatchBehaviour {
   public:
       using AMSWatchBehaviour::AMSWatchBehaviour;
       void onAgentEvent(const AgentEvent& ev) override {
           if (ev.kind == "dead") std::cout << ev.agent.name << "\n";
       }
   };

   class Skills : public DFWatchBehaviour {
   public:
       explicit Skills(gagent::Agent* a) : DFWatchBehaviour(a, "skill") {}
       void onServiceEvent(const ServiceEvent& ev) override {
           std::cout << ev.kind << " " << ev.service.serviceName << "\n";
       }
   };

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Événement
     - Sens
   * - ``present``
     - Déjà enregistré au moment de l'abonnement
   * - ``born`` / ``added``
     - Agent / service enregistré
   * - ``state`` / ``updated``
     - Agent suspendu, en attente ou réveillé / propriétés changées
   * - ``gone``
     - Agent désenregistré, fin normale
   * - ``dead``
     - Processus mort sans se désenregistrer, machine esclave perdue, ou
       agent arrêté par une exception (``ev.reason`` en donne alors le texte)
   * - ``removed``
     - Service retiré, expiré, ou dont l'agent est mort
   * - ``reset``
     - Connexion perdue : oublier ce qu'on sait, l'état présent suivra

La plateforme vérifie les processus quatre fois par seconde : une mort est
annoncée en moins d'une seconde, et les services de l'agent quittent le DF.
Dans un cluster, la plateforme de chaque machine surveille ses propres agents
(deux fois par seconde) et prévient le master ; une machine entière perdue est
détectée par l'arrêt de ses signes de vie (15 s).

Ces behaviours ont besoin d'une plateforme et d'un thread : ils sont refusés
sous ``SimExecutor`` (``std::logic_error``).


agentmanager - CLI de gestion
------------------------------

``agentmanager`` se connecte à l'AMS et au DF pour lister et contrôler
les agents en temps réel.

Référence des commandes
~~~~~~~~~~~~~~~~~~~~~~~~

.. code-block:: bash

   agentmanager help                          # cette aide

   # Consultation
   agentmanager list                          # liste les agents (AMS)
   agentmanager watch                         # live, rafraîchi toutes les 1 s
   agentmanager watch 500                     # rafraîchi toutes les 500 ms
   agentmanager df search <type>              # cherche un service par type
   agentmanager df search <type> <ontologie>  # + filtre ontologie

   # Contrôle
   agentmanager kill    <nom>                 # supprime l'agent
   agentmanager suspend <nom>                 # suspend (behaviours figés)
   agentmanager wake    <nom>                 # réveille

Sortie de ``agentmanager list``
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. code-block:: text

   [AMS] 3 agent(s)
   NOM                 PID     ADRESSE MQ        ÉTAT
   ----------------------------------------------------------
   alice               4521    /acl_alice        active       <- vert
   bob                 4522    /acl_bob          active       <- vert
   carol               4523    /acl_carol        suspended    <- jaune

Les états sont colorés : vert (active), jaune (suspended), cyan
(waiting), rouge (deleted).

Mode ``watch``
~~~~~~~~~~~~~~

``agentmanager watch`` rafraîchit l'écran en continu, utile dans un
coin de tmux lors d'une simulation :

.. code-block:: text

   gAgent - 14:32:07  (Ctrl+C pour quitter)

   Agents (3)
   NOM                 PID     ADRESSE MQ        ÉTAT
   ----------------------------------------------------------
   alice               4521    /acl_alice        active
   bob                 4522    /acl_bob          suspended
   carol               4523    /acl_carol        waiting

   Services DF (2)
   AGENT               TYPE            SERVICE             LANGAGE     ONTOLOGIE
   ------------------------------------------------------------------------------
   alice               planning        mon-planificateur   fipa-sl     logistics
   bob                 translation     traducteur          fipa-sl     nlp

Contrôle des agents
~~~~~~~~~~~~~~~~~~~~

``kill``, ``suspend`` et ``wake`` récupèrent le PID de l'agent dans
l'AMS, puis envoient le signal POSIX RT correspondant :

.. list-table::
   :header-rows: 1
   :widths: 20 25 55

   * - Commande
     - Signal
     - Effet
   * - ``kill``
     - ``SIG_AGENT_DELETE`` (SIGRTMIN+2)
     - Désenregistrement AMS/DF + ``_exit(0)``
   * - ``suspend``
     - ``SIG_AGENT_SUSPEND`` (SIGRTMIN+4)
     - Tous les behaviours se figent
   * - ``wake``
     - ``SIG_AGENT_WAKE`` (SIGRTMIN+5)
     - Behaviours reprennent

Le signal ne part que si ``/proc`` confirme que le pid est encore celui du
processus inscrit : même date de démarrage qu'à l'inscription
(``fipa::sendAgentSignal()``, la règle de :doc:`fipa_management`). Un pid
seul ne prouve rien : après la mort de l'agent, il peut être repris par un
processus sans rapport, que ``kill`` arrêterait à sa place.

.. list-table::
   :header-rows: 1
   :widths: 34 66

   * - Ce que dit ``/proc``
     - Ce que fait ``agentmanager``
   * - même processus, il attend le signal
     - le signal est envoyé ; code de sortie 0
   * - même processus, il n'attend pas ce signal (ce n'est pas un agent
       gAgent)
     - ``suspend``, ``wake`` : refusé, l'inscription reste. ``kill`` : le
       signal est envoyé, c'est bien le processus inscrit
   * - autre date de démarrage (pid repris)
     - pas de signal ; trace ``signal_withheld``, raison ``pid-reused`` ;
       l'agent est retiré de l'AMS (événement ``dead``) et du DF
   * - ``/proc`` illisible, ou date de démarrage inconnue à l'inscription
     - pas de signal ; trace ``signal_withheld``, raison ``pid-unverified`` ;
       l'agent est retiré de l'AMS et du DF

Quand le signal n'est pas parti, ``agentmanager`` dit pourquoi sur sa sortie
d'erreur et rend un code de sortie non nul :

.. code-block:: text

   $ agentmanager kill alice
   [manager] alice (pid 4521) : ce pid est maintenant celui d'un autre processus ; aucun signal envoyé, agent retiré de l'AMS et du DF

Pour un agent d'un esclave, ``agentmanager`` écrit ``KILL <pid>``,
``SUSPEND <pid>`` ou ``WAKE <pid>`` au serveur de contrôle de cet esclave.
Le serveur applique la même règle : il cherche le pid parmi les agents que
l'AMS du master a inscrits depuis sa machine, compare la date de démarrage,
et répond ``OK`` ou ``ERROR <raison>`` :

.. list-table::
   :header-rows: 1
   :widths: 30 70

   * - Réponse
     - Sens
   * - ``ERROR pid-reused``
     - le pid est tenu par un autre processus ; agent retiré de l'AMS et du
       DF du master
   * - ``ERROR pid-unverified``
     - ``/proc`` illisible ou date de démarrage inconnue ; agent retiré
   * - ``ERROR not-listening``
     - le processus inscrit n'attend pas ce signal (``SUSPEND``, ``WAKE``)
   * - ``ERROR not-registered``
     - aucun agent inscrit depuis cette machine n'a ce pid : le serveur ne
       signale jamais un processus qui n'est pas un agent
   * - ``ERROR ams-unreachable``
     - l'AMS du master ne répond pas : rien ne peut être vérifié
   * - ``ERROR signal-failed``
     - l'envoi du signal a échoué

Dans les cinq premiers cas, aucun signal n'est envoyé.


agentmonitor - logs UDP
------------------------

``agentmonitor`` écoute sur le port UDP 40013 et affiche les messages
envoyés par ``sendMsgMonitor()`` depuis chaque agent.

.. code-block:: bash

   ./agentmonitor [--ip 127.0.0.1] [--port 40013]

.. code-block:: text

   [Monitor] écoute sur 127.0.0.1:40013
   00000001 : alice -> Start agent PID : 4521
   00000002 : bob -> Start agent PID : 4522
   00000003 : alice -> mon message de log
   00000004 : alice -> Stop agent PID : 4521

Depuis le code agent :

.. code-block:: cpp

   sendMsgMonitor("calcul terminé en 42ms");
   // -> "00000005 : alice -> calcul terminé en 42ms"


Socket Environnement
--------------------

En complément de l'AMS et du DF, l'``Environnement`` expose ses agents
visuels via un socket Unix distinct (``/tmp/gagent_env.sock``).

Ce socket est démarré automatiquement par
``AgentCore::initEnvironnementSystem()`` dans le processus enfant.

Protocole (socket Unix ``/tmp/gagent_env.sock``)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. code-block:: text

   -> GET_AGENTS
   <- {"width":600,"height":300,"agents":[{"id":"...","name":"...","x":0.0,...}]}

   -> GET_NSAP
   <- {"count":1,"snaps":[{"seq":0,"timestamp":"2026-03-23T14:00:00.000"}]}

Intégration C++
~~~~~~~~~~~~~~~

.. code-block:: cpp

   #include <gagent/platform/EnvClient.hpp>

   gagent::platform::EnvClient env;
   std::string json_agents = env.getAgents();
   std::string json_nsap   = env.getNsap();

Le chemin suit ``GAGENT_INSTANCE`` (``/tmp/gagent_<instance>_env.sock``).
Écritures, requêtes, abonnements : voir :doc:`../api/env`.

Visualisation web
~~~~~~~~~~~~~~~~~

``agentview`` interroge ce socket pour construire la page SVG.
Voir :doc:`visualization` pour la documentation complète.


Mode dégradé
------------

Si ``agentplatform`` n'est pas lancé, les agents fonctionnent quand même :

- Les behaviours s'exécutent normalement
- ``agentStatus`` reste ``AGENT_INITED`` (pas de passage à ``AGENT_ACTIVE``)
- ``AMSClient`` et ``DFClient`` retournent silencieusement sans erreur fatale
- Un avertissement s'affiche dans ``stderr`` :

.. code-block:: text

   [AMSClient] plateforme non disponible, agent alice non enregistré

Les fonctions de découverte (``lookup``, ``df.search``) retournent des
résultats vides.

De même, si l'Environnement n'est pas lancé, ``EnvClient::getAgents()``
retourne une chaîne vide et ``agentview`` affiche le canvas vide avec le
statut ``env offline``.
