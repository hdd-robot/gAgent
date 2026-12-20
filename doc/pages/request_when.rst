Request-When et Request-Whenever
================================

« Fais cette action **quand** cette condition devient vraie. » Le protocole
FIPA Request-When (SC00028H, ``fipa-request-when``) confie à un agent une
action à faire plus tard : il garde la demande, surveille la condition, fait
l'action le moment venu, et en donne le résultat.

- ``REQUEST_WHEN`` : l'action est faite **une fois**, puis la demande est finie ;
- ``REQUEST_WHENEVER`` : l'action est refaite **chaque fois** que la condition
  redevient vraie, jusqu'à l'annulation.

.. code-block:: cpp

   #include <gagent/protocols/RequestWhen.hpp>

   using namespace gagent;
   using namespace gagent::protocols;

.. code-block:: text

   Initiateur            Participant
       |-- REQUEST_WHEN ---->|   (action, condition), en FIPA-SL
       |<-- REFUSE ----------|   (ou NOT_UNDERSTOOD)
       |<-- AGREE -----------|   la demande est gardée
       |                [la condition devient vraie]
       |<-- INFORM ----------|   l'action est faite
       |   (ou FAILURE)      |   elle a échoué

En bref
-------

Le participant dit comment savoir si une condition est vraie, et comment
faire l'action :

.. code-block:: cpp

   class Portier : public RequestWhenParticipant {
   public:
       explicit Portier(Agent* ag) : RequestWhenParticipant(ag, "bob") {}

       // La condition de cette demande est-elle vraie maintenant ?
       bool conditionHolds(const ACLMessage&, const sl::Node& condition) override {
           return faits_.count(sl::print(condition)) != 0;
       }

       // Elle l'est : faire l'action, et donner le résultat.
       void performAction(const ACLMessage& demande, const sl::Node& action) override {
           std::cout << "j'ouvre\n";
           respond(demande.getConversationId(), informDone(action));
       }

       // L'application prévient quand son état change.
       void apprend(const std::string& fait) {
           faits_.insert(fait);
           conditionChanged();
       }

   private:
       std::set<std::string> faits_;
   };

L'initiateur donne l'action et la condition, en FIPA-SL (:doc:`fipa_sl`) :

.. code-block:: cpp

   class Ouvrir : public RequestWhenInitiator {
   public:
       explicit Ouvrir(Agent* ag)
           : RequestWhenInitiator(ag, "alice", "bob",
                 sl::action(sl::agent(AgentIdentifier{"bob"}),
                            sl::function("ouvrir", {sl::symbol("porte")})),
                 sl::atom("present", {sl::symbol("alice")})) {}

       void handleAgree(const ACLMessage&) override    { std::cout << "demande gardée\n"; }
       void handleInform(const ACLMessage& m) override { std::cout << "fait : " << m.getContent() << "\n"; }
       void handleRefuse(const ACLMessage& m) override { std::cout << "refusé : " << m.getContent() << "\n"; }
   };

   // Dans setup()
   //   chez bob   : languages().add(sl::language());
   //                addBehaviour(new Portier(this));
   //   chez alice : addBehaviour(new Ouvrir(this));

Le contenu
----------

Deux expressions FIPA-SL : l'action, puis la condition.

.. code-block:: text

   (request-when
    :sender (agent-identifier :name alice)
    :receiver (agent-identifier :name bob)
    :content "((action (agent-identifier :name bob) (ouvrir porte)) (present alice))"
    :language fipa-sl
    :protocol fipa-request-when
    :conversation-id rqw-alice-1)

L'action est un ``(action agent terme)``, une suite ``(; a b)`` ou un choix
``(| a b)`` ; la condition est une formule quelconque. ``requestWhenContent()``
écrit ce contenu et ``readRequestWhenContent()`` le lit, avec ``sl::parse`` :

.. code-block:: cpp

   void lire(const ACLMessage& demande) {
       std::string raison;
       auto contenu = readRequestWhenContent(demande.getContent(), &raison);
       if (!contenu) { std::cerr << raison << "\n"; return; }
       std::cout << sl::print(contenu->action) << " quand "
                 << sl::print(contenu->condition) << "\n";
   }

Un contenu mal formé, ou qui n'a pas cette forme, reçoit ``NOT_UNDERSTOOD``
avec ``(invalid-content ...)`` ; une autre langue que ``fipa-sl``,
``(unsupported-language ...)``, comme pour les autres protocoles (voir
« Langues de contenu » dans :doc:`protocols`). Une demande sans ``:language``
est lue comme du FIPA-SL.

gAgent ne raisonne pas sur les formules : c'est l'application qui dit si une
condition est vraie.

Côté participant
----------------

.. list-table::
   :widths: 38 62
   :header-rows: 1

   * - Fonction à surcharger
     - Rôle
   * - ``acceptRequest(demande, contenu, raison)``
     - garder cette demande ? Faux : ``REFUSE``, avec ``raison`` pour contenu.
       Par défaut : oui
   * - ``conditionHolds(demande, condition)``
     - la condition est-elle vraie maintenant ? Par défaut : seulement si
       elle est ``true``
   * - ``performAction(demande, action)``
     - faire l'action, sans bloquer ; le résultat part par ``respond()``
   * - ``handleCancel(cancel)``
     - ``CANCEL`` reçu pendant l'action : vrai si elle va s'arrêter
   * - ``handleWithdrawn(demande)``
     - ``CANCEL`` reçu hors d'une action : la demande n'est plus gardée

Le participant garde autant de demandes qu'il en accepte, chacune dans sa
conversation ; ``pendingCount()`` les compte.

**Quand la condition est évaluée.** ``conditionHolds()`` est appelée sur le
thread de l'agent :

- à l'acceptation de la demande : si la condition est déjà vraie, l'action
  part tout de suite, après l'``AGREE`` ;
- toutes les ``poll_ms`` (troisième paramètre du constructeur, 500 ms par
  défaut), comptées depuis l'acceptation ;
- au tour suivant un appel à ``conditionChanged()``, pour toutes les demandes
  gardées.

Une application qui sait quand son état change appelle ``conditionChanged()``
et met ``poll_ms`` à 0 : rien n'est alors évalué pour rien, et l'action part à
l'instant du changement. ``conditionChanged()`` s'appelle depuis n'importe
quel thread.

**Le résultat de l'action.** ``performAction()`` ne doit pas bloquer. Le
résultat part par ``respond(conversation, message)``, appelé dans
``performAction()`` ou plus tard, depuis n'importe quel thread ; entre-temps
l'agent sert ses autres demandes. Trois fonctions écrivent le message :

.. list-table::
   :widths: 40 60
   :header-rows: 1

   * - Appel
     - Message
   * - ``informDone(action)``
     - ``INFORM`` ``((done action))``
   * - ``informResult(action, valeur)``
     - ``INFORM`` ``((result action valeur))``
   * - ``failure(action, raison)``
     - ``FAILURE`` ``(action raison)`` ; ``raison`` est une formule

Une action longue, faite par un autre thread :

.. code-block:: cpp

   class Mesureur : public RequestWhenParticipant {
   public:
       explicit Mesureur(Agent* ag) : RequestWhenParticipant(ag, "bob", 0) {}
       ~Mesureur() override { for (auto& t : threads_) t.join(); }

       bool conditionHolds(const ACLMessage&, const sl::Node&) override { return pret_; }

       void performAction(const ACLMessage& demande, const sl::Node& action) override {
           threads_.emplace_back([this, conv = demande.getConversationId(), action] {
               const long long valeur = 42;   // le travail, sur ce thread
               respond(conv, informResult(action, sl::integer(valeur)));
           });
       }

       // Depuis le thread du capteur.
       void capteurPret() { pret_ = true; conditionChanged(); }

   private:
       std::atomic<bool>        pret_{false};
       std::vector<std::thread> threads_;
   };

Côté initiateur
---------------

.. list-table::
   :widths: 38 62
   :header-rows: 1

   * - Fonction appelée
     - Quand
   * - ``handleAgree()``
     - la demande est gardée
   * - ``handleInform()``
     - l'action est faite (``REQUEST_WHENEVER`` : à chaque fois)
   * - ``handleFailure()``
     - l'action a échoué : la demande est finie
   * - ``handleRefuse()``, ``handleNotUnderstood()``
     - la demande est refusée, ou n'est pas comprise
   * - ``handleTimeout()``
     - pas de réponse dans le délai
   * - ``handleCancelConfirmed()``, ``handleCancelRefused()``
     - issue de ``cancel()``

Deux délais, donnés au constructeur : ``timeout_ms`` (10 s par défaut) pour la
première réponse, ``AGREE`` compris ; ``result_timeout_ms`` pour le résultat,
compté depuis l'``AGREE``. Ce second délai vaut 0 par défaut : **pas de
limite**, puisque la condition peut rester fausse longtemps.

``prepareRequest()`` complète la demande avant l'envoi (un ``:reply-to``, par
exemple : l'``AGREE`` et le résultat vont alors aux agents désignés) ;
``setParentConversation()`` en fait une conversation fille, annulée avec sa
mère (voir « Sous-traiter : conversations filles » dans :doc:`protocols`).

Request-Whenever
----------------

``RequestWheneverInitiator`` s'emploie comme ``RequestWhenInitiator`` ; le
participant est le même.

.. code-block:: cpp

   class Eclairer : public RequestWheneverInitiator {
   public:
       explicit Eclairer(Agent* ag)
           : RequestWheneverInitiator(ag, "alice", "bob",
                 sl::action(sl::agent(AgentIdentifier{"bob"}),
                            sl::function("allumer", {sl::symbol("lampe")})),
                 sl::atom("nuit")) {}

       // Appelée à chaque exécution.
       void handleInform(const ACLMessage&) override {
           if (++fois_ == 3) cancel();   // trois fois suffisent
       }

   private:
       int fois_ = 0;
   };

L'action est faite quand la condition **devient** vraie : après une
exécution, elle n'est refaite que si la condition a été vue fausse, puis vraie
de nouveau. Une condition déjà vraie à l'acceptation compte pour une première
fois. Pendant une exécution, la condition de cette demande n'est pas évaluée :
deux exécutions d'une même demande ne se chevauchent pas.

La demande finit par une annulation, ou par un ``FAILURE`` : un échec de
l'action met fin à la demande. Si ``result_timeout_ms`` est donné, il repart à
chaque ``INFORM``.

Annulation
----------

``cancel()`` envoie ``CANCEL``, comme pour Request (voir « Réponse différée et
annulation » dans :doc:`protocols`) ; ``setCancelTimeout()`` règle le délai de
la réponse.

.. list-table::
   :widths: 34 66
   :header-rows: 1

   * - Moment du ``CANCEL``
     - Ce que fait le participant
   * - avant la condition, ou entre deux exécutions
     - retire la demande, appelle ``handleWithdrawn()``, confirme (``INFORM``)
   * - pendant l'action, ``handleCancel()`` rend vrai
     - l'application arrête l'action et appelle ``confirmCancel()`` : ``INFORM``
   * - pendant l'action, ``handleCancel()`` rend faux (défaut)
     - ``REQUEST_WHEN`` : refuse (``FAILURE``), le résultat viendra.
       ``REQUEST_WHENEVER`` : l'exécution en cours va à son terme, son
       résultat part, puis l'annulation est confirmée
   * - après le résultat
     - rien : le résultat a croisé le ``CANCEL``, c'est lui qui compte

Par un courtier
---------------

Un courtier ou un recruteur (:doc:`brokering`) transmet un ``REQUEST_WHEN``
comme un autre acte :

.. code-block:: cpp

   ACLMessage acteOuvrir() {
       ACLMessage acte(ACLMessage::Performative::REQUEST_WHEN);
       acte.setContent(requestWhenContent(
           sl::action(sl::agent(AgentIdentifier{"bob"}), sl::function("ouvrir", {sl::symbol("porte")})),
           sl::atom("present", {sl::symbol("alice")})));
       acte.setLanguage(sl::FIPA_SL);
       acte.setProtocol(FIPA_REQUEST_WHEN);
       return acte;
   }
   // new BrokeringInitiator(this, "alice", "courtier", namedAgents({"bob"}), acteOuvrir())

Le courtier mène alors avec chaque agent une vraie conversation
``fipa-request-when`` : il attend la condition sans limite de temps
(``Options::sub_condition_timeout_ms``, 0 par défaut ; une valeur positive
borne l'attente), et relaie chaque résultat. D'un ``REQUEST_WHENEVER``, toutes
les exécutions sont relayées, jusqu'à l'annulation. Un ``CANCEL`` de
l'initiateur est transmis aux agents ; quand le courtier abandonne (délai),
il envoie lui-même ``CANCEL`` à l'agent, qui ne garde donc pas la demande.

Durée de vie, acteur, abandon
-----------------------------

- ``:reply-by`` (date FIPA, voir :doc:`fipa_acl`) est appliqué des deux
  côtés. L'initiateur en tire son délai de première réponse. Le participant
  cesse de garder la demande à cette date : ``handleExpired()`` est appelé,
  la trace ``request_expired`` est écrite, et l'initiateur reçoit
  ``FAILURE``, ``(expired)``. Une date relative se compte depuis la
  réception.
- L'acteur de l'action doit être le participant : une demande dont l'action
  nomme un autre agent reçoit ``REFUSE``, ``(unexpected-actor <nom>)``. Le
  nom court et ``nom@plateforme`` sont acceptés, pour le nom de l'agent
  comme pour celui de la file que le participant écoute.
- ``setCancelOnTimeout(true)`` chez l'initiateur : au délai, il envoie
  ``CANCEL`` avant d'abandonner, pour que le participant ne garde pas une
  demande que plus personne n'attend. Faux par défaut. Un seul ``CANCEL``
  d'abandon part par conversation : s'il est refusé, le résultat est
  attendu encore un délai, puis ``handleTimeout()`` ; si le participant ne
  connaît pas la conversation (``FAILURE``, ``(unknown-conversation)``),
  c'est ``handleTimeout()`` tout de suite.
- Demande pas partie (envoi refusé) : ``handleNotSent()``, qui appelle par
  défaut ``handleFailure()`` avec le contenu ``(not-sent <destinataire>)``.
- Un ``INFORM`` de ``REQUEST_WHENEVER`` reçu sans ``AGREE`` vaut accord : le
  délai de première réponse ne court plus.

Par rapport à la norme
----------------------

- La norme SC00028H décrit ``REQUEST_WHEN``. ``REQUEST_WHENEVER`` est un acte
  de SC00037 sans protocole propre : gAgent le sert dans le même protocole,
  sous le même nom ``fipa-request-when``.
- L'``AGREE`` est toujours envoyé, même si la condition est déjà vraie.
- La sémantique de FIPA-SL n'est pas suivie : « la condition devient vraie »
  est ce que répond ``conditionHolds()``.
- Une demande gardée sans ``:reply-by`` le reste tant que personne ne
  l'annule : le participant ne sait pas si l'initiateur existe encore.

Tests
-----

``tests/test_request_when.cpp`` joue le protocole en simulation, aux instants
virtuels exacts : condition déjà vraie, vraie plus tard, jamais vraie, refus,
échec, annulations, plusieurs demandes à la fois, répétitions de
``REQUEST_WHENEVER``, ``:reply-to``, courtier ; puis en temps réel, avec des
appels depuis d'autres threads.
