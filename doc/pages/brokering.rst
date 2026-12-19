Brokering et Recruiting
=======================

Deux protocoles FIPA pour faire faire quelque chose à des agents qu'on ne
connaît pas : l'initiateur décrit les agents qu'il cherche et l'acte à leur
transmettre, et un **intermédiaire** se charge de les trouver au DF
(:doc:`fipa_management`) et de leur transmettre l'acte.

- **Brokering** (FIPA SC00033H, ``fipa-brokering``) : les réponses des agents
  reviennent au courtier, qui les relaie à l'initiateur ;
- **Recruiting** (FIPA SC00034H, ``fipa-recruiting``) : les agents répondent
  directement à l'initiateur, ou aux agents qu'il a désignés.

.. code-block:: cpp

   #include <gagent/protocols/Brokering.hpp>
   #include <gagent/protocols/Recruiting.hpp>

   using namespace gagent;
   using namespace gagent::protocols;

En bref
-------

L'intermédiaire est un agent ordinaire, qui porte le behaviour du protocole.
Il lui faut un DF qui parle FIPA : ``agentplatform --fipa`` sur une
plateforme, ``fipa::DfAgent`` en simulation.

.. code-block:: cpp

   class Courtier : public Agent {
       void setup() override {
           languages().add(sl::language());
           addBehaviour(new BrokeringParticipant(this, "courtier"));
           addBehaviour(new RecruitingParticipant(this, "courtier"));
       }
   };

L'initiateur dit **à qui** (une désignation) et **quoi** (un message ACL) :

.. code-block:: cpp

   class Ouvrir : public BrokeringInitiator {
   public:
       Ouvrir(Agent* ag, ACLMessage acte)
           : BrokeringInitiator(ag, "alice", "courtier",
                 registeredAgents(fipa::DfAgentDescription().skill("porte")),
                 std::move(acte)) {}

       void handleReply(const std::string& agent, const ACLMessage& r) override {
           std::cout << agent << " : " << r.getContent() << "\n";
       }
       void handleNoMatch(const ACLMessage&) override { std::cout << "personne\n"; }
       void handleAllReplies() override               { std::cout << "fini\n"; }
   };

   class Alice : public Agent {
       void setup() override {
           ACLMessage acte(ACLMessage::Performative::REQUEST);
           acte.setContent("ouvre");
           acte.setProtocol("fipa-request");
           addBehaviour(new Ouvrir(this, acte));
       }
   };

Les agents visés n'ont rien de particulier : ils reçoivent un ``REQUEST``
ordinaire, envoyé par le courtier, et y répondent avec un
``RequestParticipant`` (:doc:`protocols`).

Désigner les agents
-------------------

.. list-table::
   :widths: 45 55
   :header-rows: 1

   * - Appel
     - Agents visés
   * - ``registeredAgents(modele)``
     - tous les agents inscrits au DF qui correspondent au modèle
   * - ``registeredAgents(modele, Which::Any)``
     - un seul d'entre eux, le premier
   * - ``registeredAgents(modele, Which::The)``
     - le seul qui correspond ; s'il y en a plusieurs, aucun
   * - ``namedAgents({"bob", "carol"})``
     - ces agents, sans passer par le DF

Le modèle est une ``fipa::DfAgentDescription`` : la comparaison est celle du
DF (:doc:`fipa_management`). Ces fonctions rendent une expression
référentielle de FIPA-SL, qu'on peut aussi écrire soi-même :

.. code-block:: text

   (all ?x (registered (df-agent-description :name ?x
                          :services (set (service-description :name porte)))))
   (any ?x (or (registered (df-agent-description :name ?x :languages (set fipa-sl)))
               (= ?x (agent-identifier :name bob))))

``all``, ``any`` ou ``iota`` ; puis une formule faite de ``registered``, de
``=`` avec un ``agent-identifier``, et de ``or``. Toute autre formule est
refusée (``NOT_UNDERSTOOD``).

Le contenu d'un PROXY
---------------------

L'initiateur envoie l'acte ``proxy`` (FIPA SC00037). Son contenu, en FIPA-SL,
tient en trois expressions : les agents visés, l'acte à leur transmettre, et
une condition (``true`` par défaut) :

.. code-block:: text

   (proxy
    :sender (agent-identifier :name alice)
    :receiver (agent-identifier :name courtier)
    :content "((all ?x (registered (df-agent-description :name ?x :services (set (service-description :name porte :type skill)))))
               (action (agent-identifier :name courtier)
                       (request :sender (agent-identifier :name courtier) :content \"ouvre\" :protocol fipa-request))
               true)"
    :language fipa-sl
    :protocol fipa-brokering
    :conversation-id brk-alice-1)

``proxyContent()`` et ``readProxyContent()`` écrivent et lisent ce contenu ;
``messageToSl()`` et ``messageFromSl()`` passent d'un message ACL au terme SL
qui le décrit. L'acte part au nom de l'intermédiaire : son ``:sender`` est le
courtier.

La condition se donne par ``setCondition()``. gAgent ne raisonne pas sur les
formules : par défaut, l'intermédiaire refuse toute condition autre que
``true`` ; pour en accepter d'autres, surcharger ``acceptProxy()`` et en tenir
compte dans ``selectTargets()``.

Déroulement
-----------

.. list-table::
   :widths: 30 70
   :header-rows: 1

   * - Réponse de l'intermédiaire
     - Sens, et fonction appelée chez l'initiateur
   * - ``NOT_UNDERSTOOD``
     - contenu illisible : ``handleNotUnderstood()``, fin
   * - ``REFUSE``
     - ``(unsupported-act cfp)``, ``unsupported-condition``, ou la raison
       donnée par ``acceptProxy()`` : ``handleRefuse()``, fin
   * - ``AGREE``
     - la recherche commence : ``handleAgree()``
   * - ``FAILURE`` ``failure-no-match``
     - aucun agent ne convient : ``handleNoMatch()``, fin
   * - ``FAILURE`` ``(failure-proxy "raison")``
     - la recherche au DF a échoué : ``handleProxyFailure()``, fin
   * - ``INFORM`` ``((done (action courtier (proxy (set ...)))))``
     - l'acte est transmis à ces agents : ``handleTargets()``

Puis, pour chaque agent :

.. list-table::
   :widths: 30 70
   :header-rows: 1

   * - Message
     - Sens, et fonction appelée
   * - sa réponse
     - Brokering : relayée par le courtier, avec le paramètre ``:X-origin``
       qui nomme l'agent. Recruiting : envoyée par l'agent lui-même.
       ``handleReply(agent, reponse)``
   * - ``FAILURE`` ``(failure-brokering agent timeout)``
     - Brokering seulement : l'agent n'a pas répondu au courtier dans le
       délai. ``handleBrokeringFailure(agent, message)``

Quand chaque agent a sa réponse (ou son ``failure-brokering``),
``handleAllReplies()`` est appelée et la conversation est finie. Sans réponse
dans le délai, c'est ``handleTimeout()``. Les raisons se lisent avec
``fipa::readReply(message).error``.

Un acte qui n'appelle pas de réponse (``INFORM``, ``CONFIRM``...) est
transmis, et la conversation finit à l'``INFORM`` de l'intermédiaire.

Brokering : ce que fait le courtier
-----------------------------------

Avec chaque agent, le courtier ouvre une conversation fille de celle du
``PROXY`` (voir « Sous-traiter : conversations filles » dans
:doc:`protocols`), sur le déroulement de ``fipa-request``. Il sait donc
transmettre ``REQUEST``, ``REQUEST_WHEN``, ``REQUEST_WHENEVER``, ``QUERY_IF``,
``QUERY_REF`` et les actes sans réponse ; il refuse les autres
(``unsupported-act``). Il relaie la réponse finale de chaque agent, pas ses
``AGREE``.

``cancel()`` chez l'initiateur envoie ``CANCEL`` au courtier : il annule ses
conversations filles et attend qu'elles soient finies. Si tous les agents ont
confirmé, il confirme (``handleCancelConfirmed()``). Si l'un d'eux a refusé
d'annuler, ou n'a pas répondu, le courtier répond ``FAILURE`` au ``CANCEL``
(``handleCancelRefused()``) : le résultat de cet agent est alors relayé quand
il arrive, et les agents qui avaient bien annulé sont signalés par
``(failure-brokering <agent> cancelled)``. Un résultat arrivé après le
``CANCEL`` n'est jamais perdu.

Un agent peut être désigné par sa propre demande : l'initiateur d'un
``PROXY`` peut faire partie des agents choisis, il reçoit alors l'acte comme
les autres.

Les conversations filles du courtier, et ses recherches au DF, sont libérées
dès qu'elles sont finies : un courtier qui tourne longtemps ne grossit pas
avec le nombre de demandes servies.

Recruiting : réponses directes et destinataires désignés
--------------------------------------------------------

Le recruteur transmet l'acte avec un ``:reply-to`` (:doc:`fipa_acl`) et le
``conversation-id`` du ``PROXY`` : les réponses des agents arrivent
directement au behaviour de l'initiateur. Comme le courtier, il transmet
``REQUEST``, ``REQUEST_WHEN``, ``REQUEST_WHENEVER``, ``QUERY_IF``,
``QUERY_REF`` et les actes sans réponse, et refuse les autres
(``unsupported-act``) : la conversation avec le recruteur finit à la première
réponse, ce qui ne convient ni à un ``CFP`` ni à un ``SUBSCRIBE``.
``canForward()`` se surcharge pour en décider autrement. Un ``PROXY`` sans
champ ``:protocol`` est accepté.

Pour que les réponses aillent ailleurs, donner un ``:reply-to`` à l'acte :

.. code-block:: cpp

   class Peindre : public RecruitingInitiator {
   public:
       Peindre(Agent* ag, ACLMessage acte)
           : RecruitingInitiator(ag, "alice", "courtier",
                 registeredAgents(fipa::DfAgentDescription().skill("porte"), Which::Any),
                 std::move(acte)) {}
       void handleTargets(const std::vector<AgentIdentifier>& agents) override {
           std::cout << agents.size() << " agent(s) prévenu(s)\n";
       }
   };

   ACLMessage peindre() {
       ACLMessage acte(ACLMessage::Performative::REQUEST);
       acte.setContent("peins");
       acte.setProtocol("fipa-request");
       acte.addReplyTo(AgentIdentifier{"dave"});   // les réponses vont à dave
       return acte;
   }

La conversation de l'initiateur finit alors à l'``INFORM`` du recruteur, sauf
s'il figure lui-même parmi les agents désignés.

``cancel()`` envoie ``CANCEL`` au recruteur tant que l'acte n'est pas
transmis ; ensuite, à chaque agent qui n'a pas encore répondu, et c'est
l'agent qui confirme.

Régler l'intermédiaire
----------------------

``BrokeringParticipant`` et ``RecruitingParticipant`` partagent leurs options
et leurs fonctions à surcharger (``ProxyParticipant``, dans ``Proxy.hpp``) :

.. code-block:: cpp

   class MonCourtier : public BrokeringParticipant {
   public:
       static Options reglages() {
           Options o;
           o.df = "df";                 // l'agent d'accueil du DF
           o.df_timeout_ms = 2000;      // délai d'une recherche
           o.sub_timeout_ms = 5000;     // délai de la réponse d'un agent (courtier)
           return o;
       }
       explicit MonCourtier(Agent* ag) : BrokeringParticipant(ag, "courtier", reglages()) {}

       // Refuser certains demandeurs.
       bool acceptProxy(const ACLMessage& proxy, const Proxy& contenu, fipa::Error& raison) override {
           if (proxy.getSender().name == "mallory") {
               raison = fipa::Error::refuse("unauthorised");
               return false;
           }
           return BrokeringParticipant::acceptProxy(proxy, contenu, raison);
       }

       // Choisir parmi les agents qui conviennent : ici, deux au plus.
       std::vector<AgentIdentifier> selectTargets(
           const ACLMessage&, const Proxy&, Which,
           const std::vector<fipa::DfAgentDescription>& candidats) override
       {
           std::vector<AgentIdentifier> choisis;
           for (const auto& c : candidats)
               if (choisis.size() < 2) choisis.push_back(c.name);
           return choisis;
       }
   };

``findAgents()`` se surcharge aussi, pour chercher ailleurs qu'au DF.

Par rapport à la norme
----------------------

- Le texte des normes SC00033H et SC00034H ne fixe pas la forme de tous les
  contenus. Ceux de gAgent sont donnés plus haut : ``failure-no-match``,
  ``failure-proxy`` et ``failure-brokering`` sont des propositions FIPA-SL dans
  un ``FAILURE``.
- L'``INFORM`` de transmission porte la liste des agents, pour que
  l'initiateur sache quand toutes les réponses sont arrivées. Il est envoyé
  dans les deux protocoles.
- ``:X-origin``, sur une réponse relayée, est propre à gAgent.
- L'acte ``propagate`` n'est pas mis en œuvre : ces deux protocoles ne s'en
  servent pas.

Tests
-----

``tests/test_brokering.cpp`` joue les deux protocoles en simulation : un
agent, plusieurs, aucun, refus, échec d'un agent, délais, annulation,
destinataire désigné, conversations simultanées.
``tests/test_brokering_platform.cpp`` les joue sur une vraie plateforme.
