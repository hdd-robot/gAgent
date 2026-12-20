DF et AMS par messages FIPA
===========================

Le DF (annuaire des services) et l'AMS (registre des agents) se consultent de
deux façons :

- par le **protocole texte** de la plateforme (``DFClient``, ``AMSClient``,
  voir :doc:`platform`) : rapide, propre à gAgent ;
- par des **messages ACL**, comme le demande FIPA (SC00023K) : deux agents
  d'accueil, ``df`` et ``ams``, reçoivent des demandes en protocole
  ``fipa-request``, langue ``fipa-sl``, ontologie ``fipa-agent-management``.

Les deux portes donnent sur le même annuaire : ce qui est inscrit par l'une se
trouve par l'autre. Rien ne change pour le code existant.

.. code-block:: cpp

   #include <gagent/fipa/Client.hpp>

   using namespace gagent;

Tout est dans l'espace de noms ``gagent::fipa``.

En bref
-------

Un agent déclare ses compétences, puis un autre trouve en **une seule
recherche** les agents qui savent faire quelque chose, avec toutes leurs
compétences et leurs propriétés :

.. code-block:: cpp

   class Alice : public Agent {
       void setup() override {
           fipa::FipaDF df(this, "alice");
           df.registerAgent(fipa::DfAgentDescription::of("alice")
                                .skill("aller-vers", {{"effet", "(pres ?x)"}, {"vitesse", "3"}})
                                .skill("saisir")
                                .language("fipa-sl").language("kif")
                                .ontology("logistique"),
                            [](const fipa::DfResult& r) {
                                if (!r.ok()) std::cerr << r.error.toString() << "\n";
                            });
       }
   };

   class Bob : public Agent {
       void setup() override {
           fipa::DfAgentDescription modele;
           modele.skill("aller-vers");
           fipa::FipaDF(this, "bob").search(modele, [](const fipa::DfResult& r) {
               for (const auto& a : r.agents) {
                   std::cout << fipa::localName(a.name.name) << " :";
                   for (const auto& s : a.services) std::cout << " " << s.name;
                   std::cout << "\n";
               }
           });
       }
   };

Chaque appel ajoute à l'agent un behaviour du protocole Request et rend la
main. La fonction donnée est appelée sur le thread de l'agent quand la réponse
arrive, ou au bout du délai (``Error::Kind::Timeout``, dix secondes par
défaut).

Lancer les agents d'accueil
---------------------------

.. code-block:: bash

   agentplatform --fipa

Sans ``--fipa``, la plateforme se comporte comme avant : ni agent ``df`` ni
agent ``ams``, et seul le protocole texte répond. Avec ``--fipa``, la
plateforme se relance elle-même dans un second processus (``agentfipa``) qui
lance les deux agents comme n'importe quel lanceur : un processus par agent,
inscrit à l'AMS sous son nom. Les messages adressés à ``df`` et à ``ams`` leur
arrivent donc par le routage ordinaire, et ``agentmanager list`` les montre.
Ils s'arrêtent avec la plateforme.

Dans un cluster, seul le master les lance ; ils servent tous les esclaves.

En simulation, ce sont deux agents comme les autres, avec un annuaire en
mémoire :

.. code-block:: cpp

   auto annuaire = std::make_shared<fipa::MemoryDfDirectory>();
   auto registre = std::make_shared<fipa::MemoryAmsDirectory>();
   fipa::DfAgent  df(annuaire);
   fipa::AmsAgent ams(registre);
   Alice alice;
   alice.setAgentName("alice");
   registre->add(alice);          // l'AMS connaît alice, et peut la suspendre

   SimExecutor sim{SimExecutor::Options()};
   sim.add(df);
   sim.add(ams);
   sim.add(alice);
   sim.run();

Nom de la plateforme et noms d'agents
-------------------------------------

La plateforme porte le nom de son instance, ``GAGENT_INSTANCE``. Sans
instance, elle porte le nom de la machine (``gethostname``), et à défaut
``localhost``. ``fipa::platformName()`` le rend ; ``get-description`` de l'AMS
aussi.

Dans les contenus qu'ils écrivent, ``df`` et ``ams`` nomment les agents sous
leur **nom global** FIPA, ``nom@plateforme`` : ``bras1@essai1``. En entrée,
ils acceptent le nom court (``bras1``) et le nom global de leur plateforme. Un
nom d'une autre plateforme est refusé : ``REFUSE``,
``(unrecognised-parameter-value df-agent-description name)``.

Partout ailleurs, rien ne change : les champs ``:sender`` et ``:receiver`` des
messages, ``DFClient``, ``AMSClient`` et les files de messages gardent le nom
court. Pour envoyer un message à un agent trouvé par une recherche, reprenez
son nom court :

.. code-block:: cpp

   std::string global = fipa::globalName("bras1");            // "bras1@essai1"
   std::string court  = fipa::localName("bras1@essai1");      // "bras1"
   std::string ou     = fipa::platformOf("bras1@essai1");     // "essai1"

L'ontologie
-----------

``gagent/fipa/AgentManagement.hpp`` définit les objets de la norme. Chacun
s'écrit en SL par ``fipa::toSl()`` et se lit par ``fipa::read()``.

.. list-table::
   :header-rows: 1
   :widths: 30 70

   * - Objet
     - Champs
   * - ``DfAgentDescription``
     - ``name``, ``services``, ``protocols``, ``ontologies``, ``languages``,
       ``lease_time``, ``scope``
   * - ``ServiceDescription``
     - ``name``, ``type``, ``protocols``, ``ontologies``, ``languages``,
       ``ownership``, ``properties``
   * - ``Property``
     - ``name``, ``value`` (un terme SL)
   * - ``AmsAgentDescription``
     - ``name``, ``ownership``, ``state``
   * - ``SearchConstraints``
     - ``max_depth``, ``max_results``, ``search_id``
   * - ``ApDescription``, ``ApService``
     - ``name``, ``services`` ; ``name``, ``type``, ``addresses``

Une description d'agent porte des **listes** de langues, d'ontologies et de
protocoles, pour l'agent entier et pour chacun de ses services. Les
compétences d'un agent sont ses services ; ``skill()`` en ajoute un de type
``skill``.

Chercher : le modèle
~~~~~~~~~~~~~~~~~~~~

Une recherche donne un modèle. Un agent correspond quand chaque champ
renseigné du modèle se retrouve chez lui :

- le nom est le même ;
- chaque langue, ontologie et protocole du modèle est dans sa liste ;
- chaque service du modèle est couvert par un de ses services (même nom, même
  type, même propriétaire, listes contenues, chaque propriété présente avec la
  même valeur).

Un modèle vide rend tout le monde. Deux valeurs de propriété sont égales quand
leurs textes le sont : ``3`` et ``"3"`` sont la même valeur.

``max-results`` absent vaut **un seul** résultat, comme le veut la norme ;
négatif, tous. ``FipaDF::search`` et ``FipaAMS::search`` demandent tous les
résultats, sauf contrainte donnée.

Chaque appel de ``FipaDF`` ou de ``FipaAMS`` rend son behaviour, qui reste à
l'appelant. Quand on ne le garde pas, ``releaseWhenDone()`` le confie à
l'agent, qui le libère dès la réponse reçue :
``fipa::FipaAMS(this, "alice").releaseWhenDone().search(modele, suite)``.

Durée de vie
~~~~~~~~~~~~

``lease(d)`` donne à une inscription une durée de vie : passé ce délai, le DF
l'oublie. La date s'écrit en SL sous forme relative
(``+00000000T000010000``, dix secondes) ou absolue
(``20261219T101500000Z``). Refaire ``modify`` avant la fin la prolonge.

Le DF
-----

.. list-table::
   :header-rows: 1
   :widths: 25 75

   * - ``FipaDF``
     - Demande
   * - ``registerAgent(d)``
     - ``register`` ; ``already-registered`` si l'agent l'est déjà
   * - ``modify(d)``
     - ``modify`` : remplace toute l'inscription ; ``not-registered`` sinon
   * - ``deregisterAgent()``
     - ``deregister`` ; ``not-registered`` sinon
   * - ``search(modele, fn)``
     - ``search`` : les agents qui correspondent, par ordre de nom
   * - ``subscribe(modele, fn)``
     - abonnement par ``fipa-subscribe``

Une inscription faite par un message part avec le processus de l'agent : si
l'agent meurt, le DF la retire, comme pour une inscription par ``DFClient``.
De même, l'abonnement d'un agent mort est retiré : le DF ne continue pas à
lui écrire. Un abonné connu par son nom global (``bob@plateforme``) est
cherché au registre sous son nom court ; celui d'une autre plateforme, que
le registre ne connaît pas, est gardé.

S'abonner
~~~~~~~~~

.. code-block:: cpp

   class Carol : public Agent {
       void setup() override {
           fipa::DfAgentDescription modele;
           modele.skill("aller-vers");
           abonnement_ = fipa::FipaDF(this, "carol").subscribe(modele,
               [](const std::vector<fipa::DfAgentDescription>& agents) {
                   for (const auto& a : agents)
                       std::cout << a.name.name
                                 << (a.services.empty() ? " est parti\n" : " est là\n");
               });
       }
       protocols::SubscribeInitiator* abonnement_ = nullptr;   // abonnement_->cancel()
   };

L'abonné reçoit d'abord les agents qui correspondent déjà, puis un message à
chaque changement : un agent qui arrive ou qui change vient avec sa
description entière ; un agent parti, ou qui ne correspond plus, n'a que son
nom.

Le contenu du ``SUBSCRIBE`` est
``((iota ?x (result (action df (search modèle contraintes)) ?x)))``, et chaque
notification ``((= (iota ...) (sequence ...)))``.

Le DF relit l'annuaire pour ses abonnés toutes les 250 ms
(``DfAgent::Options::poll_ms``) : c'est le délai le plus long avant
d'apprendre un changement fait par le protocole texte, une durée de vie
écoulée ou un agent mort. Un changement fait par un message FIPA est annoncé
aussitôt.

L'AMS
-----

.. list-table::
   :header-rows: 1
   :widths: 30 70

   * - ``FipaAMS``
     - Demande
   * - ``search(modele, fn)``
     - ``search`` : par nom, état ou propriétaire
   * - ``getDescription(fn)``
     - ``get-description`` : le nom de la plateforme et ses adresses
   * - ``setState(nom, etat)``, ``modify(d)``
     - ``modify`` : change l'état ou le propriétaire
   * - ``registerAgent(d)``
     - ``register`` : l'identifiant doit porter une adresse
   * - ``deregisterAgent()``
     - ``deregister``

Un agent de gAgent s'inscrit à l'AMS tout seul à son démarrage : ``register``
ne sert qu'à un agent venu d'ailleurs, et rend ``already-registered`` pour les
autres.

Changer l'état d'un agent
~~~~~~~~~~~~~~~~~~~~~~~~~

``modify`` avec un état **agit sur l'agent** : il est réellement suspendu, mis
en attente ou réveillé. L'agent ``ams`` passe par le chemin de
``agentmanager suspend`` et ``agentmanager wake`` : il envoie à l'agent son
signal (au serveur de contrôle de sa machine s'il est sur un esclave), puis
note l'état au registre. En simulation, ``MemoryAmsDirectory`` appelle
``Agent::doSuspend()``, ``doWait()`` et ``doWake()``, comme
``SimExecutor::suspend`` et ``resume``.

.. list-table::
   :header-rows: 1
   :widths: 40 60

   * - Changement
     - Effet
   * - ``active`` vers ``suspended``
     - l'agent est suspendu
   * - ``active`` vers ``waiting``
     - l'agent est mis en attente (pas pour un agent d'une autre machine)
   * - ``suspended`` ou ``waiting`` vers ``active``
     - l'agent est réveillé
   * - l'état déjà en cours
     - rien, la demande aboutit
   * - tout autre changement
     - ``REFUSE``, ``(unrecognised-parameter-value ams-agent-description state)``

``initiated`` et ``transit`` ne se demandent pas : le premier est un état de
naissance, le second demande une destination (``Agent::doMove``). L'état d'un
agent dont le processus n'est pas connu (inscrit par ``register``) ne peut pas
changer.

Qui a le droit
~~~~~~~~~~~~~~

Seuls l'agent lui-même et la plateforme (``ams`` et ``df``, ou les noms de
``AmsAgent::Options::privileged``) peuvent inscrire, modifier ou retirer une
entrée : le nom de l'expéditeur est comparé au nom de la description. Un autre
agent reçoit ``REFUSE``, ``unauthorised``. Chercher et lire la description de
la plateforme sont ouverts à tous. Un nom d'une autre plateforme
(``bob@autre``) n'est pas pris pour l'agent local ``bob``.

Le DF applique la même règle à ``deregister`` et ``modify`` : seuls l'agent
inscrit et la plateforme (``DfAgent::Options::privileged``) retirent ou
changent une inscription ; un autre agent reçoit ``REFUSE``,
``unauthorised``. ``register`` et ``search`` restent ouverts.

Le changement d'état par l'AMS n'envoie un signal que si ``/proc`` confirme
deux choses (``fipa::checkSignalTarget()``) :

- le pid est encore celui du processus inscrit : sa date de démarrage
  (``/proc/<pid>/stat``) est celle notée à l'inscription
  (``AgentInfo::start``). Un pid seul ne prouve rien : après la mort de
  l'agent, il peut être repris par un processus sans rapport ;
- ce processus attend le signal (``/proc/<pid>/status``) : un programme qui
  n'est pas un agent gAgent serait tué par un signal temps réel.

Sans cette confirmation, aucun signal ne part :

.. list-table::
   :header-rows: 1
   :widths: 34 66

   * - Ce que dit ``/proc``
     - Ce que fait l'AMS
   * - même processus, il attend le signal
     - le signal est envoyé, l'état est noté
   * - même processus, il n'attend pas ce signal
     - ``REFUSE`` ; l'inscription reste
   * - autre date de démarrage (pid repris)
     - pas de signal ; trace ``signal_withheld``, raison ``pid-reused`` ;
       l'agent est retiré de l'AMS (événement ``dead``) et du DF ;
       réponse ``FAILURE``
   * - ``/proc`` illisible, ou date de démarrage inconnue à l'inscription
     - pas de signal ; trace ``signal_withheld``, raison ``pid-unverified`` ;
       l'agent est retiré de l'AMS et du DF ; réponse ``FAILURE``

Sur un système sans ``/proc`` lisible, un agent ne peut donc pas être
suspendu ni réveillé par l'AMS : la demande le retire des annuaires, son
processus n'est pas touché, et il peut se réinscrire. Mieux vaut cela qu'un
signal envoyé à un processus inconnu.

Le processus est d'abord tenu par un descripteur (``pidfd_open``, Linux
5.3), puis vérifié dans ``/proc``, et le signal part par ce descripteur
(``pidfd_send_signal``) : si le pid est repris entre la vérification et
l'envoi, le nouveau processus ne reçoit rien. Sur un noyau sans pidfd, le
signal part par le numéro du processus.

``agentmanager suspend``, ``wake`` et ``kill``, et le serveur de contrôle
d'un esclave, appliquent la même règle par la même fonction
(``fipa::sendAgentSignal()``) : voir :doc:`platform`.

Réponses et erreurs
-------------------

.. list-table::
   :header-rows: 1
   :widths: 22 78

   * - Réponse
     - Contenu
   * - ``AGREE``
     - ``((action ...) true)``
   * - ``INFORM``
     - ``((done (action ...)))``, ou
       ``((result (action ...) (sequence ...)))`` pour ``search`` et
       ``get-description``
   * - ``FAILURE``
     - ``((action ...) raison)`` : ``already-registered``, ``not-registered``,
       ``(internal-error "...")``
   * - ``REFUSE``
     - ``((action ...) raison)`` : ``unauthorised``,
       ``(unsupported-function f)``, ``(missing-argument a)``,
       ``(unexpected-argument a)``, ``unexpected-argument-count``,
       ``(missing-parameter objet p)``, ``(unexpected-parameter objet p)``,
       ``(unrecognised-parameter-value objet p)``
   * - ``NOT_UNDERSTOOD``
     - ``((unsupported-act a))``, ``((unexpected-act a))``,
       ``((unsupported-value p))``, ``((unrecognised-value p))``

``AGREE`` précède ``INFORM`` et ``FAILURE``. SC00026H le rend facultatif
quand la réponse suit aussitôt, ce qui est toujours le cas ici : il est envoyé
par défaut, et ``Options::agree`` à faux le supprime. ``REFUSE`` et
``NOT_UNDERSTOOD`` viennent seuls.

Une raison sans argument s'écrit sans parenthèses, comme toute proposition de
FIPA-SL : ``already-registered``, et non ``(already-registered)``.

Côté agent, ``DfResult::error`` et ``AmsResult::error`` portent la sorte de
réponse (``kind``), le nom de l'erreur (``name``) et ses arguments.

Un contenu qui n'est pas du FIPA-SL, ou une autre langue, reçoit la réponse
commune à tous les participants de gAgent (voir :doc:`fipa_sl`).

Les deux portes : correspondance avec le protocole texte
--------------------------------------------------------

L'annuaire du DF reste celui du protocole texte : des lignes de service.
L'agent ``df`` n'a pas de mémoire à lui ; il lit et écrit ces lignes.

.. list-table::
   :header-rows: 1
   :widths: 40 60

   * - Côté FIPA
     - Lignes de l'annuaire
   * - un ``service-description``
     - une ligne : type, nom, propriétaire et propriétés. La langue,
       l'ontologie et le protocole de la ligne sont les premiers de chaque
       liste ; les listes entières sont dans les propriétés
       ``fipa:languages``, ``fipa:ontologies`` et ``fipa:protocols``
   * - les listes de l'agent, ``scope``, ``lease-time``
     - une ligne de type ``fipa-agent-description``, dont ce sont les
       propriétés. Sa présence dit que l'agent est inscrit par FIPA
   * - une langue de l'agent
     - aussi : une ligne ``content-language`` du protocole texte (celles de
       ``Agent::languages()``)
   * - un service à une langue, une ontologie et un protocole au plus
     - toute autre ligne du protocole texte

Ce qu'il faut savoir :

- ``deregister`` et ``modify`` ne touchent qu'aux lignes inscrites par FIPA.
  Un agent qui a aussi des lignes du protocole texte reste donc visible par
  elles ; ``already-registered`` et ``not-registered`` ne regardent que
  l'inscription FIPA.
- Les propriétés ``fipa:...`` sont visibles par ``DFClient`` : ne les changez
  pas. Un nom de propriété ne commence pas par ``fipa:``.
- Une valeur de propriété est gardée en texte. Elle revient en chaîne, ou en
  nombre si elle en a la forme.
- Un nom de service ou un type qui contient une espace est écrit sur la ligne
  avec ``%20`` ; le vrai nom est dans la propriété ``fipa:name`` ou
  ``fipa:type``.

Le registre de l'AMS est celui du protocole texte, sans changement. Le
propriétaire (``ownership``) n'y a pas de champ : l'agent ``ams`` le garde en
mémoire, et l'oublie s'il est relancé.

Ce qui est couvert, et ce qui ne l'est pas
------------------------------------------

Couvert, de SC00023K :

- l'ontologie ``fipa-agent-management`` : tous les objets ci-dessus ;
- DF : ``register``, ``deregister``, ``modify``, ``search``, ``lease-time``,
  ``max-results``, la comparaison à un modèle ;
- AMS : ``register``, ``deregister``, ``modify``, ``search``,
  ``get-description`` ;
- toutes les erreurs de la norme, avec leur nom et leurs arguments ;
- l'abonnement au DF par ``fipa-subscribe``.

Pas couvert :

- la fédération de DF : ``max-depth`` et ``search-id`` sont lus et ignorés,
  ``scope`` est gardé sans effet ;
- le transport de messages entre plateformes (HTTP, IIOP) : un agent d'une
  autre plateforme est refusé ;
- les résolveurs d'un identifiant (``:resolvers``) ; les adresses ne sont pas
  comparées dans un modèle ;
- la date de fin accordée par le DF n'est pas rendue dans la réponse à
  ``register`` : elle se lit par ``search`` ;
- ``transit`` et ``initiated`` par ``modify`` ; l'AMS ne crée pas et ne
  détruit pas d'agent ;
- le contrôle d'accès du DF.

Fichier d'exemples
------------------

``tests/data/fipa-agent-management/examples.txt`` est un scénario de plus de
cinquante demandes au DF et à l'AMS, chacune avec les réponses attendues,
octet pour octet : inscriptions, recherches, erreurs, abonnement, états.
``tests/test_fipa_management.cpp`` le joue en entier, en simulation. Le
fichier se lit ligne par ligne et son format est décrit en tête : un autre
programme peut le reprendre pour vérifier qu'il parle la même langue.

.. code-block:: text

   case df-register-twice
   | ((action (agent-identifier :name df) (register (df-agent-description :name (agent-identifier :name alice)))))
   reply agree
   > ((action (agent-identifier :name df) (register (df-agent-description :name (agent-identifier :name alice)))) true)
   reply failure
   > ((action (agent-identifier :name df) (register (df-agent-description :name (agent-identifier :name alice)))) already-registered)
