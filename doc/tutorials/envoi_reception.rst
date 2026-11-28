5 - Envoyer et recevoir un message
====================================

Ce tutoriel présente les briques fondamentales de la communication entre
agents : comment créer un message, l'envoyer à un autre agent, et le
recevoir. Tout le reste - les protocoles, la négociation, les abonnements
- repose sur ces trois opérations.

Les includes nécessaires
-------------------------

.. code-block:: cpp

   #include <gagent/messaging/ACLMessage.hpp>
   #include <gagent/messaging/AgentIdentifier.hpp>
   #include <gagent/messaging/AclMQ.hpp>

   using namespace gagent;
   using namespace gagent::messaging;

Créer un message
-----------------

Un message FIPA ACL se construit en précisant sa **performative** puis
en renseignant ses champs un par un.

.. code-block:: cpp

   // 1. Créer le message avec sa performative
   ACLMessage msg(ACLMessage::Performative::INFORM);

   // 2. Préciser qui envoie et qui reçoit
   msg.setSender  (AgentIdentifier{"alice"});
   msg.addReceiver(AgentIdentifier{"bob"});

   // 3. Définir le contenu
   msg.setContent("la température est de 23°C");

   // Champs optionnels - utiles pour organiser les échanges
   msg.setConversationId("conv-001");   // relie les messages d'un même échange
   msg.setOntology("meteo");            // vocabulaire partagé
   msg.setLanguage("fipa-sl");          // langage du contenu

Seuls la performative et le contenu sont vraiment indispensables pour
un échange simple. Les autres champs deviennent utiles dès que plusieurs
conversations se déroulent en parallèle.

Préparer la réception avant d'envoyer
---------------------------------------

Avant de pouvoir recevoir des messages, l'agent doit **ouvrir sa boîte
de réception**. Cela se fait avec ``acl_bind()`` dans ``onStart()``.

.. code-block:: cpp

   void onStart() override {
       acl_bind("alice");   // ouvre la boîte de réception de l'agent "alice"
   }

.. warning::

   Appelez toujours ``acl_bind()`` dans ``onStart()``, **avant** le
   premier ``acl_receive()``. Si l'autre agent envoie un message avant
   que la boîte soit ouverte, le message est perdu.

Envoyer un message
-------------------

``acl_send()`` envoie un message à un agent identifié par son nom.

.. code-block:: cpp

   acl_send("bob", msg);

C'est tout. Que bob soit sur la même machine ou sur une machine distante,
la syntaxe est identique. Le framework se charge du transport.

``acl_send()`` retourne ``true`` si l'envoi a réussi, ``false`` sinon
(agent inexistant, réseau indisponible...).

.. code-block:: cpp

   if (!acl_send("bob", msg)) {
       std::cout << "Envoi échoué." << std::endl;
   }

Recevoir un message
--------------------

``acl_receive()`` attend qu'un message arrive dans la boîte de l'agent.
Elle prend deux paramètres : le nom de l'agent et un **timeout** en
millisecondes.

.. code-block:: cpp

   auto opt = acl_receive("alice", 5000);   // attend jusqu'à 5 secondes

   if (!opt) {
       // Aucun message reçu dans le délai imparti
       std::cout << "Timeout - aucun message." << std::endl;
       return;
   }

   // Un message est arrivé
   const ACLMessage& msg = *opt;
   std::cout << "Reçu de " << msg.getSender().name << std::endl;
   std::cout << "Contenu : " << msg.getContent() << std::endl;

``acl_receive()`` retourne un ``std::optional<ACLMessage>`` :

- **Un message** si quelque chose est arrivé avant le timeout
- **Vide** (``nullopt``) si le délai est écoulé sans message

Plusieurs behaviours sur une même file
---------------------------------------

Un agent peut héberger plusieurs protocoles sous le **même nom** (par
exemple ``RequestParticipant`` + ``ContractNetParticipant`` +
``SubscribeParticipant`` sur ``bob``) sans perdre de message.

La file ``bob`` a une **boîte aux lettres** (``Agent::mailbox("bob")``), lue
par un seul thread : le lecteur ZeroMQ du processus de l'agent. Chaque
message est aiguillé vers le behaviour qui le réclame :

1. par **conversation-id** (l'initiateur d'un protocole réclame sa
   conversation avant d'envoyer sa première requête) ;
2. sinon par **protocole** (``fipa-request``, ``fipa-contract-net``,
   ``fipa-subscribe``) ;
3. sinon par un autre critère (performative, expéditeur) ;
4. sinon il attend dans la **file par défaut**.

Rien n'est jeté : un message arrivé avant qu'un behaviour ne le réclame lui
revient dès qu'il pose sa règle, et les messages restants d'un behaviour
terminé sont réaiguillés. Les messages qui restent en file par défaut sont
tracés (``acl_unclaimed`` dans le log JSON).

Dans un behaviour, on réclame puis on lit sans attendre :

.. code-block:: cpp

   class MonServeur : public Behaviour {
   public:
       explicit MonServeur(Agent* ag) : Behaviour(ag) { listen("bob"); }

       void onStart() override {
           claim(MessageTemplate::forProtocol("mon-protocole"));
       }
       void action() override {
           if (auto m = receive()) { traiter(*m); return; }
           block();   // rien pour moi : attendre le prochain message
       }
       bool done() override { return false; }
   };

.. note::

   ``acl_receive("bob", ...)`` reste utilisable dans un agent : il lit la file
   par défaut de la boîte (messages réclamés par aucun behaviour), en
   attente bloquante. Un tel behaviour bloque le thread de l'agent pendant
   son attente ; s'il cohabite avec d'autres behaviours, l'envelopper dans un
   ``ThreadedBehaviour`` (voir :doc:`behaviours`).

Lire le contenu d'un message reçu
-----------------------------------

.. code-block:: cpp

   const ACLMessage& msg = *opt;

   // Qui a envoyé ce message ?
   std::string expediteur = msg.getSender().name;

   // Quelle est la performative ?
   auto perf = msg.getPerformative();
   if (perf == ACLMessage::Performative::INFORM) { /* ... */ }
   if (perf == ACLMessage::Performative::REQUEST) { /* ... */ }

   // Quel est le contenu ?
   std::string contenu = msg.getContent();

   // À quelle conversation appartient ce message ?
   std::string conv = msg.getConversationId();

Répondre à un message
----------------------

La méthode ``createReply()`` crée automatiquement une réponse en
reprenant les champs de la conversation (``conversation-id``,
``in-reply-to``, destinataire inversé). C'est le moyen recommandé de
répondre plutôt que de construire un nouveau message à la main.

.. code-block:: cpp

   auto opt = acl_receive("bob", 5000);
   if (!opt) return;

   const ACLMessage& demande = *opt;

   // Créer une réponse INFORM
   ACLMessage reponse = demande.createReply(ACLMessage::Performative::INFORM);
   reponse.setSender (AgentIdentifier{"bob"});
   reponse.setContent("voici ma réponse");

   // Envoyer la réponse à l'expéditeur original
   acl_send(demande.getSender().name, reponse);

Exemple complet - deux agents qui se parlent
---------------------------------------------

Voici un exemple minimal : Alice envoie un message à Bob, Bob lui
répond, Alice affiche la réponse. Dans un behaviour, on ne bloque pas sur
``acl_receive()`` : on lit avec ``receive()``, et s'il n'y a rien, on
rend la main avec ``block()`` (réveil à l'arrivée d'un message).

.. code-block:: cpp

   #include <gagent/core/Agent.hpp>
   #include <gagent/core/Behaviour.hpp>
   #include <gagent/core/AgentCore.hpp>
   #include <gagent/messaging/ACLMessage.hpp>
   #include <gagent/messaging/AgentIdentifier.hpp>
   #include <iostream>

   using namespace gagent;
   using namespace gagent::messaging;

   // -- Bob : reçoit une question et répond ----------------------------------

   class BobBehaviour : public Behaviour {
   public:
       explicit BobBehaviour(Agent* ag) : Behaviour(ag) { listen("bob"); }

       void onStart() override {
           claim(MessageTemplate::any());   // ouvre la boîte de réception "bob"
       }

       void action() override {
           auto question = receive();        // ne bloque jamais
           if (!question) { block(); return; }   // rien : attendre le prochain message

           std::cout << "[Bob] Reçu de " << question->getSender().name
                     << " : " << question->getContent() << std::endl;

           ACLMessage reponse = question->createReply(ACLMessage::Performative::INFORM);
           reponse.setSender (AgentIdentifier{"bob"});
           reponse.setContent("42");
           send(reponse);
       }

       bool done() override { return false; }   // tourne en continu
   };

   class BobAgent : public Agent {
   public:
       void setup() override {
           addBehaviour(new BobBehaviour(this));
       }
   };

   // -- Alice : envoie une question et attend la réponse ---------------------

   class AliceBehaviour : public Behaviour {
       bool fini_ = false;
       time::TimePoint limite_;
   public:
       explicit AliceBehaviour(Agent* ag) : Behaviour(ag) { listen("alice"); }

       void onStart() override {
           claim(MessageTemplate::any());

           // Envoyer la question
           ACLMessage question(ACLMessage::Performative::REQUEST);
           question.setSender  (AgentIdentifier{"alice"});
           question.addReceiver(AgentIdentifier{"bob"});
           question.setContent ("quelle est la réponse à tout ?");
           question.setConversationId("conv-001");
           send(question);

           limite_ = now() + std::chrono::seconds(5);   // 5 secondes au plus
       }

       void action() override {
           if (auto rep = receive()) {
               std::cout << "[Alice] Réponse de " << rep->getSender().name
                         << " : " << rep->getContent() << std::endl;
               fini_ = true;
           } else if (now() >= limite_) {
               std::cout << "[Alice] Pas de réponse." << std::endl;
               fini_ = true;
           } else {
               blockUntil(limite_);          // réveil sur message ou à l'échéance
           }
       }

       bool done() override { return fini_; }
   };

   class AliceAgent : public Agent {
   public:
       void setup() override {
           addBehaviour(new AliceBehaviour(this));
       }
   };

   // -- main -----------------------------------------------------------------

   int main() {
       AgentCore::initAgentSystem();

       BobAgent   bob;
       AliceAgent alice;

       bob.init();
       alice.init();

       AgentCore::syncAgentSystem();  // attend que tous les agents terminent
       return 0;
   }

Résultat :

.. code-block:: text

   [Bob] Reçu de alice : quelle est la réponse à tout ?
   [Alice] Réponse de bob : 42

Résumé des fonctions
---------------------

.. list-table::
   :widths: 35 65
   :header-rows: 1

   * - Fonction
     - Rôle
   * - ``acl_bind("nom")``
     - Ouvre la boîte de réception - à appeler dans ``onStart()``
   * - ``acl_send("destinataire", msg)``
     - Envoie un message à un agent
   * - ``acl_receive("nom", timeout_ms)``
     - Attend un message, retourne vide si timeout
   * - ``msg.createReply(performative)``
     - Crée une réponse en reprenant les champs de conversation
   * - ``listen()``, ``claim()``, ``receive()``, ``block()``
     - Dans un behaviour : recevoir sans bloquer le thread de l'agent
       (exemple complet ci-dessus)
