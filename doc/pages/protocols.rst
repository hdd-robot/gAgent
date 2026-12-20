Protocoles d'interaction FIPA
==============================

Les protocoles d'interaction FIPA définissent des séquences standardisées
d'échanges ACL entre agents. Ils sont implémentés dans ``include/gagent/protocols/``
sous forme de ``Behaviour`` réutilisables.

Contract Net (FIPA SC00029H)
-----------------------------

Le **Contract Net Protocol** permet à un agent (initiateur) de déléguer une
tâche à l'agent le plus qualifié parmi plusieurs candidats (participants),
via un mécanisme d'enchère.

.. figure:: /figures/fr/seq-contract-net.svg
   :align: center

Inclusion
~~~~~~~~~

.. code-block:: cpp

   #include <gagent/protocols/ContractNet.hpp>
   using namespace gagent::protocols;

ContractNetInitiator
~~~~~~~~~~~~~~~~~~~~

Crée une sous-classe et surcharge les méthodes virtuelles :

.. code-block:: cpp

   class MonInitiateur : public ContractNetInitiator {
   public:
       MonInitiateur(Agent* ag,
                     const std::string& my_name,
                     const std::vector<AgentIdentifier>& participants)
           : ContractNetInitiator(
               ag,
               my_name,
               [](){
                   ACLMessage cfp(ACLMessage::Performative::CFP);
                   cfp.setContent("ma tâche");
                   cfp.setOntology("mon-ontologie");
                   return cfp;
               }(),
               participants,
               5000,   // délai offres (ms)
               10000)  // délai résultat (ms)
       {}

       // Sélectionne les agents à accepter parmi les propositions reçues
       std::vector<std::string> selectProposals(
               const std::vector<ACLMessage>& proposals) override
       {
           // Exemple : prendre la proposition avec le plus petit coût
           std::string best;
           int best_cost = INT_MAX;
           for (auto& p : proposals) {
               int cost = std::stoi(p.getContent());
               if (cost < best_cost) { best_cost = cost; best = p.getSender().name; }
           }
           return { best };
       }

       void handleInform(const ACLMessage& result) override {
           std::cout << "Résultat : " << result.getContent() << "\n";
           this_agent->doDelete();
       }

       void handleRefuse(const ACLMessage& msg) override {
           std::cout << msg.getSender().name << " a refusé\n";
       }
   };

.. list-table::
   :header-rows: 1
   :widths: 35 65

   * - Méthode à surcharger
     - Description
   * - ``selectProposals(proposals)``
     - **Obligatoire.** Retourne les noms des agents à accepter.
   * - ``handleInform(msg)``
     - Résultat reçu du participant accepté.
   * - ``handleFailure(msg)``
     - Échec signalé par le participant.
   * - ``handleRefuse(msg)``
     - Refus d'un participant.
   * - ``handleCancelConfirmed(msg)``
     - Après ``cancel()`` : ce participant a arrêté.
   * - ``handleCancelRefused(msg)``
     - Après ``cancel()`` : ce participant continue, son résultat viendra.

``cancel()`` (n'importe quel thread) annule la tâche : avant le choix d'une
offre, tous les participants qui n'ont pas refusé reçoivent ``CANCEL`` ;
après, seulement les gagnants dont le résultat manque.

Paramètres du constructeur :

.. list-table::
   :header-rows: 1
   :widths: 30 70

   * - Paramètre
     - Description
   * - ``my_name``
     - Nom de l'initiateur - détermine la queue ``/acl_<my_name>``
   * - ``cfp``
     - Message CFP à envoyer (contenu déjà défini)
   * - ``participants``
     - Liste des ``AgentIdentifier`` destinataires
   * - ``proposal_timeout_ms``
     - Délai pour recevoir toutes les offres (défaut : 5000 ms)
   * - ``result_timeout_ms``
     - Délai pour recevoir le résultat d'exécution (défaut : 10000 ms)

ContractNetParticipant
~~~~~~~~~~~~~~~~~~~~~~

.. code-block:: cpp

   class MonParticipant : public ContractNetParticipant {
   public:
       MonParticipant(Agent* ag, const std::string& my_name)
           : ContractNetParticipant(ag, my_name) {}

       // Évaluer le CFP et répondre PROPOSE ou REFUSE
       ACLMessage prepareProposal(const ACLMessage& cfp) override {
           if (surcharge_) {
               ACLMessage r(ACLMessage::Performative::REFUSE);
               r.setContent("surchargé");
               return r;
           }
           ACLMessage prop(ACLMessage::Performative::PROPOSE);
           prop.setContent(std::to_string(mon_tarif_));
           return prop;
       }

       // Exécuter la tâche acceptée et rapporter INFORM ou FAILURE
       ACLMessage executeTask(const ACLMessage& accept) override {
           // ... exécution ...
           ACLMessage result(ACLMessage::Performative::INFORM);
           result.setContent("terminé");
           this_agent->doDelete();
           return result;
       }
   };

.. list-table::
   :header-rows: 1
   :widths: 35 65

   * - Méthode à surcharger
     - Description
   * - ``prepareProposal(cfp)``
     - **Obligatoire.** Retourne PROPOSE (offre) ou REFUSE (raison).
   * - ``executeTask(accept)``
     - **Obligatoire.** Exécute la tâche. Retourne INFORM ou FAILURE.
       Pas appelée pour une tâche différée.
   * - ``decide(accept)``, ``handleDeferred(accept)``, ``handleCancel(cancel)``
     - Tâche longue : même contrat que ``RequestParticipant``, voir
       `Réponse différée et annulation`_.

Le comportement se termine automatiquement (``done()`` = true) après :

- avoir envoyé un REFUSE
- avoir envoyé INFORM ou FAILURE suite à un ACCEPT
- avoir reçu un REJECT_PROPOSAL

Un nouveau CFP dans la même conversation (Contract Net itéré, voir
ci-dessous) est une nouvelle ronde : ``prepareProposal()`` y répond.

Iterated Contract Net (FIPA SC00030H)
--------------------------------------

Le Contract Net, avec des rondes. Au vu des offres, l'initiateur en accepte,
ou relance un CFP révisé vers une partie de ceux qui ont proposé, ou
s'arrête. Les offres non retenues reçoivent ``REJECT_PROPOSAL``. Toutes les
rondes ont lieu dans la même conversation, avec le protocole
``fipa-iterated-contract-net``.

.. code-block:: text

   Initiateur                          Participants
       |-- CFP ------------------------->|   ronde 1
       |<-- PROPOSE / REFUSE ------------|
       |   decideRound(1, offres)
       |-- REJECT_PROPOSAL ------------->|   offres non retenues
       |-- CFP (révisé) ---------------->|   ronde 2, parmi ceux qui ont proposé
       |<-- PROPOSE / REFUSE ------------|
       |   decideRound(2, offres) ...
       |-- ACCEPT_PROPOSAL ------------->|   puis INFORM ou FAILURE, comme le Contract Net

.. code-block:: cpp

   #include <gagent/protocols/IteratedContractNet.hpp>

   class Acheteur : public gagent::protocols::IteratedContractNetInitiator {
   public:
       using IteratedContractNetInitiator::IteratedContractNetInitiator;

       Round decideRound(int round, const std::vector<gagent::ACLMessage>& offres) override {
           if (offres.empty()) return Round::stop();
           const auto& meilleure = offres.front();      // ici, la première offre
           if (round == 3) return Round::accept({meilleure.getSender().name});
           gagent::ACLMessage cfp(gagent::ACLMessage::Performative::CFP);
           cfp.setContent("budget 100");
           return Round::iterate({meilleure.getSender().name}, cfp);
       }
       void handleNoAgreement(int /*round*/) override { /* fin sans accord */ }
   };

   // Paramètres de ContractNetInitiator, plus le nombre maximal de rondes :
   // new Acheteur(agent, "acheteur", cfp, participants, 5000, 10000, 3);

.. list-table::
   :header-rows: 1
   :widths: 35 65

   * - Décision
     - Effet
   * - ``Round::accept(noms)``
     - Ces offres sont acceptées, les autres rejetées ; la suite est celle du
       Contract Net (résultat, délai, annulation).
   * - ``Round::iterate(noms, cfp)``
     - Nouvelle ronde avec ce CFP, vers ceux de ``noms`` qui ont proposé ;
       les autres offres sont rejetées. Si aucun n'a proposé, la négociation
       s'arrête.
   * - ``Round::stop()``
     - Toutes les offres sont rejetées.

``handleNoAgreement(round)`` est appelée quand la négociation finit sans
offre acceptée : ``stop()``, ``accept({})``, relance vers personne, ou
nombre maximal de rondes atteint (une relance demandée à la dernière ronde
n'a pas lieu). Le délai des offres repart à chaque ronde ; une réponse à une
ronde passée est ignorée. ``cancel()``, ``:reply-to`` et
``setParentConversation()`` sont ceux de ``ContractNetInitiator``.

Côté participant, rien ne change : ``ContractNetParticipant`` sert les deux
protocoles. Il répond à chaque CFP de la conversation par
``prepareProposal()``, qui reçoit le CFP révisé, et finit sur un
``REJECT_PROPOSAL``, un ``REFUSE`` ou le résultat.

Exemples : ``tests/test_iterated_contract_net.cpp``.

Subscribe-Notify (FIPA SC00035H)
---------------------------------

Le **Subscribe-Notify Protocol** permet à un agent (subscriber) de s'abonner
aux notifications d'un agent publisher. Le publisher envoie des ``INFORM`` à
chaque changement d'état à tous ses subscribers actifs.

.. figure:: /figures/fr/seq-subscribe.svg
   :align: center

Inclusion
~~~~~~~~~

.. code-block:: cpp

   #include <gagent/protocols/SubscribeNotify.hpp>
   using namespace gagent::protocols;

SubscribeInitiator
~~~~~~~~~~~~~~~~~~

.. code-block:: cpp

   class MonSubscriber : public SubscribeInitiator {
   public:
       MonSubscriber(Agent* ag, const std::string& my_name,
                    const std::string& publisher)
           : SubscribeInitiator(
               ag,
               my_name,
               publisher,
               "temperature",  // topic / contenu du SUBSCRIBE
               "sensors",      // ontologie (optionnel)
               5000)           // timeout AGREE ms (défaut : 5000)
       {}

       void handleNotify(const ACLMessage& msg) override {
           std::cout << "Notification : " << msg.getContent() << "\n";
       }

       void handleRefuse(const ACLMessage& msg) override {
           std::cout << "Refusé : " << msg.getContent() << "\n";
       }

       // Retourner true pour envoyer CANCEL et se désabonner
       bool shouldCancel() override {
           return notifications_reçues_ >= 10;
       }
   };

.. list-table::
   :header-rows: 1
   :widths: 35 65

   * - Méthode à surcharger
     - Description
   * - ``handleNotify(msg)``
     - Appelé à chaque ``INFORM`` reçu du publisher (y compris le dernier
       après CANCEL).
   * - ``handleRefuse(msg)``
     - Publisher a refusé l'abonnement.
   * - ``shouldCancel()``
     - Appelé à chaque tick. Retourner ``true`` pour envoyer ``CANCEL``
       et terminer.

``done()`` retourne ``true`` après réception de ``REFUSE`` ou après
traitement du ``CANCEL``.

SubscribeParticipant
~~~~~~~~~~~~~~~~~~~~

.. code-block:: cpp

   class MonPublisher : public SubscribeParticipant {
       int tick_ = 0;
   public:
       MonPublisher(Agent* ag, const std::string& my_name)
           : SubscribeParticipant(ag, my_name, 200) {}  // poll_ms

       bool handleSubscribe(const ACLMessage& sub) override {
           // Accepter ou refuser l'abonnement
           return true;
       }

       std::string handleCancel(const std::string& subscriber) override {
           // Retourner le contenu du dernier INFORM (vide = aucun)
           return "fin-abonnement";
       }

       void action() override {
           SubscribeParticipant::action();  // gère SUBSCRIBE / CANCEL entrants

           // Publier périodiquement
           if (++tick_ % 10 == 0) {
               notify(std::to_string(temperature_));
           }
       }
   };

.. list-table::
   :header-rows: 1
   :widths: 35 65

   * - Méthode à surcharger
     - Description
   * - ``handleSubscribe(msg)``
     - Retourner ``true`` pour accepter (``AGREE``), ``false`` pour refuser
       (``REFUSE``). Par défaut accepte tout.
   * - ``handleCancel(subscriber)``
     - Appelé quand un subscriber se désabonne. Retourner le contenu du
       dernier ``INFORM`` à envoyer (vide = aucun).

.. list-table::
   :header-rows: 1
   :widths: 35 65

   * - Méthode publique
     - Description
   * - ``notify(content, ontology="", language="")``
     - Envoie un ``INFORM`` à **tous** les subscribers actifs.
   * - ``notifyOne(subscriber, content, ontology="", language="")``
     - Envoie un ``INFORM`` à **un seul** subscriber (à chacun de ses
       abonnements).
   * - ``subscriberCount()``
     - Retourne le nombre d'abonnements actifs.

Un agent peut tenir plusieurs abonnements à la fois, un par conversation. S'il
est relancé et se réabonne sans avoir annulé, ses anciens abonnements sont
retirés.

``done()`` retourne toujours ``false`` - le publisher tourne indéfiniment.

Exemple complet (Subscribe-Notify)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Voir ``tests/test_subscribe_notify.cpp`` - capteur de température : le
publisher émet toutes les 200 ms, le subscriber annule après 3 notifications.

.. code-block:: bash

   cd build/tests
   ./test_subscribe_notify

Request (FIPA SC00026H)
-----------------------

Le **Request Protocol** est le protocole FIPA le plus simple : un initiateur
envoie une demande à un participant qui l'exécute et retourne le résultat.

.. figure:: /figures/fr/seq-request.svg
   :align: center

Inclusion
~~~~~~~~~

.. code-block:: cpp

   #include <gagent/protocols/Request.hpp>
   using namespace gagent::protocols;

RequestInitiator
~~~~~~~~~~~~~~~~

.. code-block:: cpp

   class MonRequester : public RequestInitiator {
   public:
       MonRequester(Agent* ag, const std::string& my_name,
                   const std::string& target)
           : RequestInitiator(
               ag,
               my_name,
               target,
               "add(3,4)",   // contenu de la requête
               "math",       // ontologie (optionnel)
               10000)        // timeout ms (défaut : 10000) ; un argument de
                             // plus donne le délai du résultat après AGREE
       {}

       void handleInform(const ACLMessage& msg) override {
           std::cout << "Résultat : " << msg.getContent() << "\n";
       }

       void handleRefuse(const ACLMessage& msg) override {
           std::cout << "Refusé : " << msg.getContent() << "\n";
       }

       void handleTimeout() override {
           std::cerr << "Pas de réponse !\n";
       }
   };

.. list-table::
   :header-rows: 1
   :widths: 35 65

   * - Méthode à surcharger
     - Description
   * - ``handleInform(msg)``
     - Requête traitée avec succès.
   * - ``handleRefuse(msg)``
     - Participant a refusé.
   * - ``handleFailure(msg)``
     - Participant a échoué après avoir accepté.
   * - ``handleAgree(msg)``
     - Participant a accepté (traitement long en cours).
   * - ``handleNotUnderstood(msg)``
     - Requête non comprise.
   * - ``handleTimeout()``
     - Pas de réponse dans le délai imparti (à la REQUEST ou au CANCEL).
   * - ``handleCancelConfirmed(msg)``
     - Après ``cancel()`` : le travail est arrêté, pas de résultat.
   * - ``handleCancelRefused(msg)``
     - Après ``cancel()`` : la demande continue, le résultat viendra.
   * - ``prepareRequest(req)``
     - Juste avant l'envoi : compléter la REQUEST (par exemple
       ``req.setLanguage("scheme")``). Le conversation-id est gardé.

``done()`` retourne ``true`` dès réception d'une réponse ou timeout.

RequestParticipant
~~~~~~~~~~~~~~~~~~

.. code-block:: cpp

   class MonServeur : public RequestParticipant {
   public:
       MonServeur(Agent* ag, const std::string& my_name)
           : RequestParticipant(ag, my_name, 500) {}  // tick_ms

       ACLMessage handleRequest(const ACLMessage& req) override {
           // Traiter la requête et retourner INFORM, REFUSE ou FAILURE
           ACLMessage reply = req.createReply(ACLMessage::Performative::INFORM);
           reply.setSender(AgentIdentifier{my_name_});
           reply.setContent("7");
           return reply;
       }
   };

.. list-table::
   :header-rows: 1
   :widths: 35 65

   * - Méthode à surcharger
     - Description
   * - ``handleRequest(req)``
     - **Obligatoire.** Traite la requête et retourne la réponse (INFORM,
       REFUSE ou FAILURE). Par défaut retourne INFORM vide.

``done()`` retourne toujours ``false`` - le participant tourne indéfiniment
et peut traiter plusieurs requêtes successives.

Réponse différée et annulation
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

``handleRequest()`` s'exécute sur le thread de l'agent : une tâche longue
l'empêcherait de répondre aux autres. ``decide()`` permet de la différer :
``AGREE`` part tout de suite, la réponse viendra par ``respond()``.

.. code-block:: cpp

   class Travailleur : public RequestParticipant {
   public:
       using RequestParticipant::RequestParticipant;

       Decision decide(const ACLMessage& req) override {
           return est_longue(req) ? Decision::Defer : Decision::Reply;
       }
       // AGREE est parti : lancer le travail, sans bloquer
       void handleDeferred(const ACLMessage& req) override { demarrer(req); }

       // Un CANCEL est arrivé avant la réponse
       bool handleCancel(const ACLMessage& cancel) override {
           arreter(cancel.getConversationId());
           return confirmCancel(cancel.getConversationId());
       }
   };

   // À la fin du travail, depuis n'importe quel thread :
   travailleur->respond(conversation_id, resultat);

.. list-table::
   :header-rows: 1
   :widths: 35 65

   * - ``handleCancel()``
     - Effet
   * - retourne ``false`` (défaut)
     - ``FAILURE`` : annulation refusée, le travail continue et sa réponse
       viendra par ``respond()``.
   * - retourne ``true``
     - Le travail va s'arrêter : appeler ``confirmCancel()``, tout de suite ou
       plus tard, ou ``respond()`` s'il a fini entre-temps.

Côté initiateur, ``cancel()`` envoie le ``CANCEL``. Si le résultat le croise
en route, c'est lui qui compte : ``handleInform()`` est appelée, pas
``handleCancelConfirmed()``. Les deux se distinguent par ``:in-reply-to``, qui
reprend le ``:reply-with`` du ``CANCEL`` dans une confirmation.

``respond()``, ``confirmCancel()`` et ``cancel()`` sont thread-safe tant que
le behaviour existe. En simulation, une tâche de ``runAsync()`` s'exécute sur
place : appeler ``respond()`` quand son résultat est prêt, pas depuis la tâche.

Arrêter un travail peut prendre plus longtemps que l'accepter (stopper un
bras, par exemple). ``setCancelTimeout(ms)``, avant ``cancel()``, donne à la
réponse au ``CANCEL`` son propre délai, compté depuis son envoi. Sans lui,
c'est ``timeout_ms`` : un délai court repère vite un agent muet, sans prendre
pour muet un agent qui s'arrête proprement.

Une demande qui porte ``:reply-by`` en date FIPA a une fin de vie : si elle
est encore différée à cette date, le participant l'abandonne
(``handleExpired()``, trace ``request_expired``) et répond ``FAILURE``,
contenu ``(expired)`` : l'initiateur sait tout de suite que rien ne viendra.
L'initiateur tire aussi de ``:reply-by`` son délai de première réponse.

Exemples : ``tests/test_deferred_reply.cpp``.

Sous-traiter : conversations filles
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Pour tenir sa promesse, un agent en sollicite souvent d'autres. Reliées à la
demande d'origine, ces conversations sont annulées avec elle : leur identifiant
commence par celui de leur mère (``cnp-client-1/req-a-4``).

.. code-block:: cpp

   class Contractant : public ContractNetParticipant {
       // prepareProposal(), executeTask()...
       Decision decide(const ACLMessage&) override { return Decision::Defer; }

       void handleDeferred(const ACLMessage& accept) override {
           auto* sub = new MaDemande(this_agent, "a", "b", "ouvre la porte");
           sub->setParentConversation(accept.getConversationId());
           this_agent->addBehaviour(sub);          // son résultat appellera respond()
       }
       bool handleCancel(const ACLMessage& c) override { return cascadeCancel(c); }
   };

``setParentConversation()`` existe sur les quatre initiateurs (Request, Contract
Net, Propose, Subscribe) ; l'appeler une fois, avant ``addBehaviour()``.
``cascadeCancel()``, sur ``RequestParticipant`` et ``ContractNetParticipant``,
annule les conversations filles et confirme quand elles sont toutes finies. Si
``b`` sous-traite aussi, l'annulation continue de descendre.

- Un sous-traitant qui refuse l'annulation finit son travail : si son résultat
  est passé à ``respond()``, c'est lui qui part, pas la confirmation.
- Un sous-traitant muet ne bloque pas : la confirmation part à l'échéance de la
  sous-demande. Le délai de l'initiateur doit donc être plus long que celui de
  ses sous-demandes.

Pour un but que l'agent se donne lui-même, créer la racine :

.. code-block:: cpp

   const std::string goal = makeConversationId(this, "goal", "a");
   request->setParentConversation(goal);
   subscription->setParentConversation(goal);
   // tout arrêter
   subConversations()->cancel(goal, [this] { /* toutes finies */ });

``MessageTemplate::conversationTree(but)`` réclame tous les messages d'un but,
sauf ceux d'une conversation déjà réclamée ou d'un participant.

Exemples : ``tests/test_sub_conversations.cpp``.

Exemple complet
~~~~~~~~~~~~~~~

Voir ``tests/test_request.cpp`` - un agent calcule 3+4 à distance.

.. code-block:: bash

   cd build/tests
   ./test_request

Query (FIPA SC00027H)
---------------------

Pour **poser une question** plutôt que demander une action : ``QUERY_IF`` (cette
proposition est-elle vraie ?) ou ``QUERY_REF`` (quelle est cette valeur ?).

.. code-block:: cpp

   #include <gagent/protocols/Query.hpp>

   class Question : public QueryInitiator {
   public:
       Question(Agent* ag)
           : QueryInitiator(ag, "alice", "bob",
                            ACLMessage::Performative::QUERY_IF, "(door-open)") {}
       void handleInform(const ACLMessage& m) override {
           std::cout << m.getContent() << "\n";
       }
   };

   class Reponse : public QueryParticipant {
   public:
       Reponse(Agent* ag) : QueryParticipant(ag, "bob") {}
       ACLMessage handleQuery(const ACLMessage& q) override {
           return answer(q, q.getContent() == "(door-open)" ? "true" : "false");
       }
   };

Tout le reste est comme dans Request : mêmes méthodes à surcharger, annulation,
réponse différée et conversations filles. La forme de la réponse est libre ;
pour des questions et des réponses en FIPA-SL, voir :doc:`fipa_sl`.

Cas irréguliers
---------------

Ce que font les protocoles quand l'échange ne suit pas le schéma :

- **Sans identifiant de conversation** : la norme rend ``:conversation-id``
  facultatif, et un agent d'une autre plateforme peut ne pas le mettre. Un
  ``CFP`` ou un ``SUBSCRIBE`` sans lui est accepté. La suite se reconnaît à
  l'expéditeur et aux étiquettes : chaque réponse reprend en
  ``:in-reply-to`` le ``:reply-with`` du message auquel elle répond, et
  l'offre porte un ``:reply-with`` que l'``ACCEPT_PROPOSAL`` doit reprendre
  (ou ne rien mettre). Les notifications d'un abonnement reprennent le
  ``:reply-with`` du ``SUBSCRIBE``. Limites : un seul abonnement sans
  identifiant par agent, et la ronde suivante d'un Contract Net itéré n'est
  pas suivie sans identifiant. Les initiateurs de gAgent mettent toujours
  un identifiant. ``MessageTemplate::conversation("")`` ne réclame rien.
- **Envoi refusé** : quand le message qui ouvre une conversation ne part pas
  (file du destinataire pleine, message trop long), l'initiateur finit tout
  de suite : ``handleNotSent()`` reçoit un ``FAILURE`` fabriqué sur place,
  contenu ``(not-sent <destinataire>)``, et appelle par défaut
  ``handleFailure()`` (``handleProxyFailure()`` pour Brokering et
  Recruiting, ``handleTimeout()`` pour Propose, dont ``outcome()`` vaut
  ``NotSent`` ; ``handleRefuse()`` pour l'invité d'un Contract Net, qui
  n'est alors pas attendu). Une réponse d'un participant qui ne part pas
  laisse la trace ``acl_not_sent``, avec la conversation.
- **Abandon** : un initiateur n'envoie qu'un ``CANCEL`` d'abandon par
  conversation. Si le participant le refuse, le résultat est attendu encore
  un délai, puis la conversation finit. Si le participant répond
  ``FAILURE``, ``(unknown-conversation)`` (il a pu être relancé), la
  conversation finit tout de suite (``handleCancelUnknown()``, qui appelle
  par défaut ``handleCancelRefused()``).
- **Contract Net** : une seule offre et un seul résultat comptent par agent ;
  l'offre d'un agent qui n'a pas reçu le ``CFP``, ou le résultat d'un agent
  qui n'a pas été retenu, est ignoré (trace ``cnp_ignored``). Quand un
  gagnant ne rend pas son résultat dans le délai, ``handleResultTimeout()``
  est appelé pour lui et il reçoit ``CANCEL``. Le délai des offres suit
  ``:reply-by`` du ``CFP`` quand c'est une date FIPA.
- **Iterated Contract Net** : un ``CFP`` révisé reprend langue, ontologie,
  ``:reply-by``, ``:reply-to`` et paramètres ``X-`` du précédent, sauf un
  ``:reply-by`` absolu déjà passé (la ronde a alors le délai des offres) ; un
  participant gardé qui ne répond pas à une ronde reçoit
  ``REJECT_PROPOSAL`` à la fin.
- **Subscribe** : ``SUBSCRIBE`` et ``CANCEL`` portent ``:receiver`` ; une
  notification arrivée avant l'``AGREE`` est gardée ; ``FAILURE`` finit
  l'abonnement (``handleFailure()``) ; sans ``AGREE`` dans le délai,
  l'abonné envoie ``CANCEL`` avant d'abandonner ; le publisher confirme un
  ``CANCEL`` par un ``INFORM`` dont ``:in-reply-to`` reprend le
  ``:reply-with`` du ``CANCEL``, ce qui le distingue d'une notification. Un
  ``CANCEL`` sans ``:reply-with`` (abonné d'une version 3.7 ou antérieure)
  ne reçoit, comme avant, que le dernier message de ``handleCancel()`` s'il
  y en a un.
- **Propose** : le ``CANCEL`` d'une offre revient au répondant même sans
  champ ``:protocol`` ; l'état des offres répondues est gardé pour les
  ``ProposeResponder::MAX_ANSWERED`` (1024) dernières.
- **Annulation et ``:reply-to``** : la confirmation ou le refus d'un
  ``CANCEL`` va à celui qui a envoyé le ``CANCEL`` (ou à son ``:reply-to``),
  pas aux destinataires désignés par la demande d'origine.
- **CANCEL sans demande en cours** (Request, Request-When) : pour une
  conversation que le participant n'a jamais vue, il répond ``FAILURE``,
  ``(unknown-conversation)``, et celui qui annule n'attend pas son délai ;
  pour une conversation déjà finie, il ne répond pas, la réponse déjà
  envoyée suffit. Le participant retient pour cela ses 256 dernières
  conversations.
- **Message arrivé après son ``:reply-by``** : un ``CFP``, une ``PROPOSE``
  ou un ``SUBSCRIBE`` en retard est ignoré, sans réponse, avec la trace
  ``expired_on_arrival`` (champs ``agent``, ``from``, ``conv``, ``perf`` et
  ``reply_by``) : celui qui l'a envoyé a déjà cessé d'attendre, une
  réponse arriverait dans une conversation close. Une demande déjà
  acceptée, elle, n'est pas abandonnée en silence : à l'échéance, le
  participant de Request, de Request-When et du Contract Net répond
  ``FAILURE``, ``(expired)`` (``handleExpired()``). Une offre différée de
  Propose est abandonnée sans réponse, ce protocole n'ayant pas de
  ``FAILURE``. Une date relative se compte depuis la réception du message.
- **S'adresser à soi-même** : un initiateur ne réclame que les réponses de sa
  conversation, pas l'acte qui l'ouvre ; un agent peut donc être à la fois
  initiateur et participant de la même conversation.

Langues de contenu
------------------

Un agent peut déclarer les langues (``:language``) qu'il comprend, avec au besoin
une vérification du contenu :

.. code-block:: cpp

   void setup() override {
       languages().add("scheme");
       languages().add("pddl", [](const std::string& text, const std::string& ontology) {
           return std::string(text.empty() ? "contenu vide" : "");   // vide : valide
       });
   }

Les participants de tous les protocoles répondent alors d'eux-mêmes
``NOT_UNDERSTOOD`` à une demande dans une autre langue
(``(unsupported-language x)``) ou au contenu invalide
(``(invalid-content raison)``), sans appeler votre code. Une demande sans
``:language`` est transmise ; sans langue déclarée, rien n'est vérifié.

Les langues ajoutées dans ``setup()`` sont annoncées au DF. Pour choisir une
langue que l'autre agent comprend, par ordre de préférence :

.. code-block:: cpp

   gagent::platform::DFClient df;
   auto lang = df.commonLanguage("bob", {"pddl", "scheme"});   // std::optional

La langue ``fipa-sl`` est fournie, avec son lecteur et sa vérification :
``languages().add(sl::language())``, voir :doc:`fipa_sl`.

Exemples : ``tests/test_query_language.cpp``.

Messagerie ACL - AclMQ
-----------------------

Les fonctions bas niveau sont disponibles séparément pour un usage direct :

.. note::

   Ces fonctions bas niveau attendent de façon bloquante (``acl_receive``
   avec délai). Elles servent hors d'un agent (outils, tests) ou dans un
   ``ThreadedBehaviour``. Dans un behaviour ordinaire, on utilise
   ``listen()``, ``receive()`` et ``block()``, qui ne bloquent pas le thread
   de l'agent : voir l'exemple de :doc:`messaging` et :doc:`migration`.

.. code-block:: cpp

   #include <gagent/messaging/AclMQ.hpp>
   using namespace gagent::messaging;

   // Envoyer
   acl_send("bob", msg);

   // Recevoir avec timeout
   auto opt = acl_receive("alice", 5000);  // ms
   if (opt) { /* traiter *opt */ }

   // Libérer la queue en fin d'agent (dans takeDown())
   acl_unlink("alice");

Exemple complet (Contract Net)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Voir ``tests/test_contract_net.cpp`` - enchère de livraison avec 3
transporteurs et sélection du moins cher.

.. code-block:: bash

   cd build/tests
   ./test_contract_net
