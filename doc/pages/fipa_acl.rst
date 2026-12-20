FIPA ACL
========

Le standard **FIPA ACL** (Agent Communication Language) définit un protocole
de communication entre agents basé sur des **performatives** et des
**s-expressions**.

Performatives
-------------

.. list-table::
   :widths: 25 75
   :header-rows: 1

   * - Performative
     - Signification
   * - ``request``
     - Demande à l'agent récepteur d'effectuer une action
   * - ``inform``
     - Informe que la proposition est vraie
   * - ``query-ref``
     - Demande la valeur d'une expression
   * - ``query-if``
     - Demande si une proposition est vraie
   * - ``cfp``
     - Call for Proposal (protocole de négociation)
   * - ``propose``
     - Répond à un CFP avec une proposition
   * - ``accept-proposal``
     - Accepte une proposition
   * - ``reject-proposal``
     - Rejette une proposition
   * - ``agree``
     - Accepte de réaliser une action
   * - ``refuse``
     - Refuse de réaliser une action
   * - ``failure``
     - Signale l'échec d'une action
   * - ``not-understood``
     - Signale que le message n'a pas été compris
   * - ``subscribe``
     - S'abonne à des notifications
   * - ``cancel``
     - Annule une demande précédente

Champs d'un message
-------------------

.. list-table::
   :widths: 25 75
   :header-rows: 1

   * - Champ
     - Description
   * - ``:sender``
     - Identifiant de l'agent émetteur
   * - ``:receiver``
     - Identifiant(s) du ou des agents destinataires
   * - ``:content``
     - Contenu du message (expression dans le langage déclaré)
   * - ``:language``
     - Langage du contenu (``fipa-sl``, ``prolog``, etc.)
   * - ``:ontology``
     - Ontologie partagée entre émetteur et récepteur
   * - ``:protocol``
     - Protocole d'interaction utilisé
   * - ``:conversation-id``
     - Identifiant de conversation
   * - ``:reply-with``
     - Référence pour la réponse attendue
   * - ``:in-reply-to``
     - Référence du message auquel on répond
   * - ``:reply-by``
     - Date limite de la réponse (``setReplyBy()``, ``setReplyByTime()``) ;
       appliquée par plusieurs protocoles quand c'est une date FIPA. Voir
       :ref:`plus bas <acl-reply-by>`
   * - ``:reply-to``
     - Agents à qui répondre, à la place de l'émetteur (``addReplyTo()``).
       Voir :ref:`plus bas <acl-reply-to>`
   * - ``:encoding``
     - Encodage du contenu
   * - ``:X-...``
     - Paramètres définis par l'utilisateur (``setUserParameter()``). Voir
       :ref:`plus bas <acl-user-parameters>`

Usage en C++
------------

Créer un message
~~~~~~~~~~~~~~~~

.. code-block:: cpp

   #include <gagent/messaging/ACLMessage.hpp>
   using namespace gagent;

   ACLMessage msg(ACLMessage::Performative::REQUEST);
   msg.setSender    (AgentIdentifier{"alice"});
   msg.addReceiver  (AgentIdentifier{"bob"});
   msg.setContent   ("(action bob (query-time))");
   msg.setLanguage  ("fipa-sl");
   msg.setOntology  ("time-ontology");
   msg.setConversationId("conv-42");

Sérialiser
~~~~~~~~~~

.. code-block:: cpp

   std::string raw = msg.toString();
   // -> (request
   //    :sender (agent-identifier :name alice)
   //    :receiver (set (agent-identifier :name bob))
   //    :content "(action bob (query-time))"
   //    :language fipa-sl
   //    :ontology time-ontology
   //    :conversation-id conv-42)

Parser
~~~~~~

.. code-block:: cpp

   auto opt = ACLMessage::parse(raw);
   if (opt) {
       ACLMessage& m = *opt;
       std::cout << m.getContent() << "\n";
   }

Créer une réponse
~~~~~~~~~~~~~~~~~

.. code-block:: cpp

   // Crée automatiquement un message avec :in-reply-to rempli
   ACLMessage reply = msg.createReply(ACLMessage::Performative::INFORM);
   reply.setSender (AgentIdentifier{"bob"});
   reply.setContent("Il est 21:00:00");

.. _acl-reply-to:

Répondre à d'autres agents : ``:reply-to``
------------------------------------------

Un message peut désigner les agents à qui la réponse doit aller, à la place de
son émetteur (FIPA SC00061) :

.. code-block:: cpp

   ACLMessage req(ACLMessage::Performative::REQUEST);
   req.setSender  (AgentIdentifier{"alice"});
   req.addReceiver(AgentIdentifier{"bob"});
   req.addReplyTo (AgentIdentifier{"carol"});
   req.addReplyTo (AgentIdentifier{"dave"});
   // -> :reply-to (set (agent-identifier :name carol) (agent-identifier :name dave))

   ACLMessage reply = req.createReply(ACLMessage::Performative::INFORM);
   // reply est adressée à carol et à dave, pas à alice

``createReply()`` adresse la réponse aux agents de ``:reply-to`` quand il y en
a, sinon à l'émetteur, comme avant. ``replyDestinations()`` rend ces agents.
La réponse elle-même ne reprend ni ``:reply-to``, ni ``:reply-by``, ni les
paramètres ``X-``.

Les participants de tous les protocoles (Request, Query, Contract Net,
Propose, Subscribe, les agents ``df`` et ``ams``) envoient leurs réponses à ces
agents. La conversation se poursuit donc avec eux : ``AGREE``, le résultat et
les notifications d'un abonnement leur arrivent, et l'émetteur ne reçoit
rien. Dans un behaviour, ``protocols::sendReply()`` fait cet envoi :

.. code-block:: cpp

   #include <gagent/protocols/Reply.hpp>

   ACLMessage r = msg.createReply(ACLMessage::Performative::INFORM);
   r.setSender(AgentIdentifier{"bob"});
   protocols::sendReply(this_agent, msg, r);   // à :reply-to, sinon à l'émetteur

C'est ce champ qu'emploie le protocole Recruiting (:doc:`brokering`).

.. _acl-user-parameters:

Paramètres définis par l'utilisateur : ``:X-...``
-------------------------------------------------

La norme réserve aux applications les paramètres dont le nom commence par
``X-``. Ils sont lus, gardés, et réécrits dans l'ordre de leurs noms :

.. code-block:: cpp

   msg.setUserParameter("X-priorite", "5");
   msg.setUserParameter("X-note", "à traiter \"vite\"");
   // -> :X-note "à traiter \"vite\""
   //    :X-priorite 5

   if (auto p = msg.getUserParameter("X-priorite")) std::cout << *p << "\n";
   for (const auto& [nom, valeur] : msg.getUserParameters()) { /* ... */ }

À la lecture, le préfixe est accepté en minuscules (``:x-priorite``), comme
les autres paramètres ; le nom gardé commence toujours par ``X-``.

Le nom se donne en entier, ``X-`` compris, et s'écrit avec des lettres, des
chiffres, ``_``, ``-`` ou ``.`` ; un autre nom lève ``std::invalid_argument``.
La valeur est un texte : un mot est écrit tel quel, le reste entre guillemets.
Une valeur vide retire le paramètre.

Un paramètre inconnu qui ne commence pas par ``X-`` (``:priorite 5``) reste
une erreur : ``ACLMessage::parse()`` rend ``std::nullopt``.

gAgent en emploie un lui-même : ``:X-gagent-msg-id``, l'identifiant unique
du message, posé à l'envoi s'il est absent et rendu par
``ACLMessage::getMessageId()``. Il relie l'envoi et la réception d'un même
message dans le journal JSON (:doc:`logging`). Un message reçu sans ce
paramètre est accepté.

.. _acl-reply-by:

Échéance : ``:reply-by`` en date FIPA
-------------------------------------

La norme (SC00070) écrit une date ``AAAAMMJJ``, ``T``, ``HHMMSSmmm``, avec une
lettre finale facultative (``Z`` : UTC) : ``20261219T104000000Z``. Précédée
d'un signe, la date est relative : ``+00000000T000010000`` veut dire « dans
dix secondes ».

.. code-block:: cpp

   using namespace std::chrono;

   msg.setReplyByTime(system_clock::now() + seconds(30));
   // -> :reply-by 20261219T104030000Z

   if (auto limite = msg.getReplyByTime()) {
       if (system_clock::now() > *limite) { /* trop tard pour répondre */ }
   }

``setReplyByTime()`` écrit une date absolue, en UTC, à la milliseconde.
``getReplyByTime(now)`` rend l'échéance quand le champ porte une date FIPA :
une date relative est comptée à partir de ``now`` (par défaut l'heure du
système ; en simulation, donner l'heure virtuelle). Une date absolue est lue
en UTC, quelle que soit sa lettre finale. Une date relative compte des années
de 365 jours et des mois de 30 jours.

``setReplyBy(texte)`` accepte toujours n'importe quel texte
(``2026-03-24T10:00:00.000Z``, par exemple) : il est transporté tel quel, et
``getReplyByTime()`` rend alors ``std::nullopt``.

Quand ``:reply-by`` porte une date FIPA, les protocoles l'appliquent là où
c'est sans risque : l'initiateur de Request et de Request-When en tire son
délai de première réponse, le participant de ces deux protocoles abandonne à
cette date une demande différée ou gardée (``handleExpired()``, trace
``request_expired``, réponse ``FAILURE`` de contenu ``(expired)``), et
l'initiateur du Contract Net en tire
le délai des offres, repris dans les CFP révisés. Chez les participants de
Contract Net, Propose et Subscribe, un ``CFP``, une ``PROPOSE`` ou un
``SUBSCRIBE`` arrivé après son ``:reply-by`` est ignoré (sa réponse ne
compterait plus ; trace ``expired_on_arrival``, avec l'expéditeur et la
conversation) ; une offre différée de Propose, ou une tâche différée du
Contract Net, est abandonnée à l'échéance (``handleExpired()``). Un texte
libre n'est pas appliqué.

Trois règles à connaître :

- **Une date relative se compte depuis la réception du message**, chez
  celui qui la lit. Le message ne porte pas son heure d'envoi : c'est la
  seule règle applicable. L'émetteur, lui, la compte depuis l'envoi : les
  deux échéances diffèrent du temps de trajet.
- **Une date absolue suppose des horloges accordées** entre les machines
  (mode cluster) ; une date relative n'en dépend pas, et lui est donc
  préférable entre plusieurs machines.
- **En simulation, l'échéance suit l'horloge virtuelle** : une date relative
  est comptée en temps simulé, et une date absolue est lue depuis l'époque 0
  de la simulation (``19700101T000000500Z`` : 500 ms après le début), comme
  l'horodatage des traces.

Ce qui est écrit, ce qui est lu
-------------------------------

Tout champ simple (nom d'agent, adresses, ``:language``, ``:encoding``,
``:ontology``, ``:protocol``, ``:conversation-id``, ``:reply-with``,
``:in-reply-to``, paramètres ``X-``) est écrit comme un mot s'il se relit
comme tel, sinon entre guillemets : un nom avec une espace, une parenthèse,
un guillemet, ou un mot réservé comme ``inform`` ou ``set``, ne rend plus le
message illisible. Seuls les mots réservés en minuscules exactes sont mis
entre guillemets : ``Proxy`` ou ``Set`` restent des mots, lisibles par une
version plus ancienne. Plusieurs destinataires sont écrits
``:receiver (set ...)`` ; un destinataire sans nom n'est pas écrit, et
``createReply()`` d'un message sans expéditeur n'a aucun destinataire.

À la lecture :

- les mots-clés (performatives, noms de champs, ``agent-identifier``,
  ``set``, ``sequence``) sont reconnus sans tenir compte de la casse ; ``:x-nom``
  est lu comme ``:X-nom``, et le nom gardé commence toujours par ``X-`` ;
- un mot réservé est une valeur comme une autre là où une valeur est
  attendue, y compris dans un contenu écrit sans guillemets ;
- un mot suit la norme : tout caractère sauf blanc, parenthèse et guillemet
  (``-5``, ``a=b``, ``été``, ``?x``) ; il ne commence ni par ``:`` ni par
  ``#`` ;
- une chaîne dans un contenu écrit sans guillemets reste une chaîne :
  ``:content (titre "deux mots")`` rend ``(titre "deux mots")`` ;
- ``:addresses`` et ``:resolvers`` d'un ``agent-identifier`` sont gardés
  (``AgentIdentifier::addresses``, ``resolvers``) et réécrits ;
- un octet nul dans un contenu ne coupe pas le message ;
- un message de plus de ``ACLMessage::MAX_TEXT_SIZE`` (16 Mio), ou de plus de
  512 parenthèses imbriquées, est refusé ; le temps de lecture est
  proportionnel à la taille.

La taille maximale est aussi vérifiée à l'envoi : un message trop long ne
part pas, ``send()`` rend faux, et la trace ``acl_drop`` est écrite avec la
raison ``acl_too_large``.

``ACLMessage::parse(texte, &erreur)`` donne la cause d'un refus. Un message
reçu et illisible laisse la trace ``acl_parse_error`` (destinataire, taille,
cause).
