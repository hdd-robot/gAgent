Messagerie entre agents
=======================

Architecture de communication
------------------------------

Chaque agent expose un **socket ZeroMQ PULL** lié à un endpoint IPC :

.. list-table::
   :widths: 30 70
   :header-rows: 1

   * - Endpoint
     - Usage
   * - ``ipc:///tmp/acl_<nom>``
     - Messages FIPA ACL applicatifs (transport local par défaut)
   * - ``GAGENT_ENDPOINT_<NOM>=tcp://host:port``
     - Override pour déploiement multi-machine

Les messages sont envoyés via des sockets PUSH persistants (``PushCache``),
un par destination, réutilisés entre les appels pour éviter le coût
de reconnexion.

.. note::

   Le canal de contrôle interne de chaque agent (signaux de lifecycle)
   utilise toujours une **queue POSIX MQ** ``/{8-char-id}``. Seule la
   messagerie FIPA ACL applicative passe par ZeroMQ.

Helpers de messagerie
---------------------

Fonctions bas niveau de messagerie :

.. note::

   Ces fonctions bas niveau attendent de façon bloquante (``acl_receive``
   avec délai). Elles servent hors d'un agent (outils, tests) ou dans un
   ``ThreadedBehaviour``. Dans un behaviour ordinaire, on utilise
   ``listen()``, ``receive()`` et ``block()``, qui ne bloquent pas le thread
   de l'agent : voir l'exemple plus bas et :doc:`migration`.

.. code-block:: cpp

   #include <gagent/messaging/AclMQ.hpp>
   using namespace gagent::messaging;

   // Pré-bind le socket PULL dans onStart() avant d'envoyer
   void onStart() override {
       acl_bind("monagent");
   }

   // Envoie un ACLMessage à l'agent "bob"
   acl_send("bob", msg);

   // Attend un message sur sa propre queue (timeout 5s)
   auto opt = acl_receive("monagent", 5000);
   if (opt) {
       const ACLMessage& m = *opt;
       // traitement...
   }

.. warning::

   Toujours appeler ``acl_bind(nom)`` dans ``onStart()`` **avant** tout
   ``acl_receive()``. Cela garantit que le socket PULL est lié avant que
   l'autre agent n'essaie de s'y connecter.

Exemple complet : REQUEST <-> INFORM
------------------------------------

Voir ``tests/two_agents_acl.cpp`` pour un exemple fonctionnel.

Alice envoie 3 requêtes à Bob qui répond à chaque fois :

.. code-block:: text

   [Alice -> Bob] REQUEST : "cycle 1"
   [Bob -> Alice] INFORM  : "ok:1"
   [Alice -> Bob] REQUEST : "cycle 2"
   [Bob -> Alice] INFORM  : "ok:2"
   [Alice -> Bob] REQUEST : "cycle 3"
   [Bob -> Alice] INFORM  : "ok:3"

Pattern général d'un agent communicant
---------------------------------------

.. code-block:: cpp

   class ReceiverBehaviour : public Behaviour {
       int count_ = 0;
   public:
       explicit ReceiverBehaviour(Agent* ag) : Behaviour(ag) {
           listen("receiver");                    // file de réception
       }

       void onStart() override {
           claim(MessageTemplate::any());         // tous les messages de la file
       }

       void action() override {
           auto msg = receive();                  // ne bloque jamais
           if (!msg) { block(); return; }         // rien : attendre le prochain message

           ACLMessage reply = msg->createReply(ACLMessage::Performative::INFORM);
           reply.setSender (AgentIdentifier{"receiver"});
           reply.setContent("ma réponse");
           send(reply);                           // vers l'expéditeur
           ++count_;
       }

       bool done() override { return count_ >= 5; }
   };

   class SenderBehaviour : public Behaviour {
       int  count_   = 0;
       bool waiting_ = false;
       time::TimePoint deadline_;
   public:
       explicit SenderBehaviour(Agent* ag) : Behaviour(ag) { listen("sender"); }

       void onStart() override { claim(MessageTemplate::any()); }

       void action() override {
           if (waiting_) {
               auto rep = receive();
               if (!rep && now() < deadline_) {   // pas encore de réponse
                   blockUntil(deadline_);
                   return;
               }
               waiting_ = false;                  // réponse reçue, ou délai dépassé
               ++count_;
           }
           if (count_ >= 5) return;

           ACLMessage req(ACLMessage::Performative::REQUEST);
           req.setSender  (AgentIdentifier{"sender"});
           req.addReceiver(AgentIdentifier{"receiver"});
           req.setContent ("ma requête");
           req.setConversationId("conv-" + std::to_string(count_));
           send(req);
           waiting_  = true;
           deadline_ = now() + std::chrono::seconds(5);   // 5 s au plus
           blockUntil(deadline_);
       }

       bool done() override { return count_ >= 5; }
   };

Déploiement multi-machine
--------------------------

Par défaut le transport est IPC (local). Pour connecter des agents sur
des machines distinctes, définir la variable d'environnement avant de
lancer l'agent destinataire :

.. code-block:: bash

   # Machine B - agent "bob" écoute sur TCP
   GAGENT_ENDPOINT_BOB=tcp://0.0.0.0:5555 ./mon_app

   # Machine A - alice envoie à bob sur la machine B
   GAGENT_ENDPOINT_BOB=tcp://192.168.1.42:5555 ./mon_app_alice

.. note::

   Le nom dans la variable d'environnement est en **majuscules** :
   ``GAGENT_ENDPOINT_<NOM_EN_MAJUSCULES>``.

Thread-safety
-------------

``PushCache`` est thread-safe : plusieurs behaviours d'un même agent
peuvent appeler ``acl_send()`` vers la même destination simultanément
sans risque de corruption. Chaque destinataire a son verrou : un envoi vers
un agent ne retient pas les envois vers les autres.

Destinataire absent ou trop lent
--------------------------------

Quand la file d'envoi d'un destinataire est pleine (agent mort, ou qui ne lit
plus), ``acl_send()`` attend une fois, deux secondes au plus. Ensuite, tant que la
file ne se vide pas, chaque message vers ce destinataire est perdu sans
attendre : ``acl_send()`` rend faux et écrit la trace ``acl_drop``, raison
``send-queue-full``. Un message de plus de 16 Mio ne part pas non plus
(raison ``acl_too_large``). Un envoi qui échoue pour une autre raison laisse
la trace ``acl_drop``, raison ``not-sent``. Chaque envoi refusé écrit une
seule ligne, qui nomme le message (champ ``msg``). En cluster, si l'AMS donne une nouvelle adresse
pour ce nom, le socket est refait ; si l'AMS ne répond pas, le socket et les
messages qu'il a en file sont gardés. Les protocoles ne laissent pas un
envoi refusé sans suite : voir « Envoi refusé » dans :doc:`protocols`. Un message envoyé à un agent pas encore démarré
est toujours gardé et remis à son arrivée, dans la limite de la file.

Messages que personne ne réclame
--------------------------------

Un message qu'aucun behaviour ne réclame attend dans la file par défaut de la
boîte aux lettres. Cette file est bornée : **1000 messages** par défaut ;
au-delà, le plus ancien est jeté, avec la trace ``acl_drop``, raison
``unclaimed-limit``. Les messages réclamés par un behaviour ne sont jamais
jetés. Il n'y a pas de limite d'âge.

Un message jeté n'est pas perdu en silence. ``Agent::droppedMessages()`` rend
le nombre de messages jetés depuis le début, toutes boîtes de l'agent
confondues. ``Agent::setDroppedHandler(f)`` installe une fonction appelée
pour chaque message jeté, avec le nom de la boîte et le message :

.. code-block:: cpp

   setDroppedHandler([](const std::string& boite, const ACLMessage& m) {
       std::cerr << boite << " : message jeté, de " << m.getSender().name << "\n";
   });

Cette fonction s'exécute sur le fil des behaviours de l'agent, entre deux
``action()``, comme les autres rappels : elle peut lire et modifier l'état de
l'agent sans verrou. Le fil qui livre les messages ne fait que noter le
message jeté ; le rappel suit au prochain pas de l'agent, dans l'ordre des
rejets. ``droppedMessages()``, lui, se lit à tout moment, depuis n'importe
quel fil. Après l'arrêt de l'agent, un message jeté n'est plus signalé, mais
il est toujours compté.

``Mailbox::setDropHandler()``, pour une boîte utilisée sans agent, reste
appelée par le fil qui livre : sa fonction doit être courte et sûre entre
fils.

La limite se règle, par ordre de priorité :

1. ``Agent::setUnclaimedLimit(n)`` dans le code de l'agent ;
2. la clé ``unclaimed_limit`` du fichier de configuration de la plateforme
   (voir :doc:`platform`) ;
3. sinon 1000.

Une valeur nulle, négative ou illisible est ignorée, avec une trace ; il n'y
a pas de valeur « sans limite ».

``MessageTemplate::conversation("")`` ne réclame rien (une conversation sans
identifiant ne se réclame pas). ``MessageTemplate::conversationReplies(id,
ouvertures)`` réclame les réponses d'une conversation, sans les actes qui
l'ouvrent ni ``CANCEL`` : c'est ce qu'emploient les initiateurs, pour qu'un
agent puisse s'adresser à lui-même.
