Brokering and Recruiting
========================

Two FIPA protocols to get something done by agents you do not know: the
initiator describes the agents it is looking for and the act to pass on to
them, and an **intermediary** finds them in the DF (:doc:`fipa_management`)
and forwards the act.

- **Brokering** (FIPA SC00033H, ``fipa-brokering``): the agents' replies come
  back to the broker, which relays them to the initiator;
- **Recruiting** (FIPA SC00034H, ``fipa-recruiting``): the agents reply
  directly to the initiator, or to the agents it designated.

.. code-block:: cpp

   #include <gagent/protocols/Brokering.hpp>
   #include <gagent/protocols/Recruiting.hpp>

   using namespace gagent;
   using namespace gagent::protocols;

In short
--------

The intermediary is an ordinary agent that hosts the behaviour of the
protocol. It needs a DF that speaks FIPA: ``agentplatform --fipa`` on a
platform, ``fipa::DfAgent`` in a simulation.

.. code-block:: cpp

   class Broker : public Agent {
       void setup() override {
           languages().add(sl::language());
           addBehaviour(new BrokeringParticipant(this, "broker"));
           addBehaviour(new RecruitingParticipant(this, "broker"));
       }
   };

The initiator says **to whom** (a designation) and **what** (an ACL message):

.. code-block:: cpp

   class Open : public BrokeringInitiator {
   public:
       Open(Agent* ag, ACLMessage act)
           : BrokeringInitiator(ag, "alice", "broker",
                 registeredAgents(fipa::DfAgentDescription().skill("door")),
                 std::move(act)) {}

       void handleReply(const std::string& agent, const ACLMessage& r) override {
           std::cout << agent << ": " << r.getContent() << "\n";
       }
       void handleNoMatch(const ACLMessage&) override { std::cout << "nobody\n"; }
       void handleAllReplies() override               { std::cout << "done\n"; }
   };

   class Alice : public Agent {
       void setup() override {
           ACLMessage act(ACLMessage::Performative::REQUEST);
           act.setContent("open");
           act.setProtocol("fipa-request");
           addBehaviour(new Open(this, act));
       }
   };

The target agents need nothing special: they receive an ordinary ``REQUEST``,
sent by the broker, and answer it with a ``RequestParticipant``
(:doc:`protocols`).

Designating the agents
----------------------

.. list-table::
   :widths: 45 55
   :header-rows: 1

   * - Call
     - Target agents
   * - ``registeredAgents(model)``
     - every agent registered with the DF that matches the model
   * - ``registeredAgents(model, Which::Any)``
     - only one of them, the first
   * - ``registeredAgents(model, Which::The)``
     - the only one that matches; if there are several, none
   * - ``namedAgents({"bob", "carol"})``
     - these agents, without asking the DF

The model is a ``fipa::DfAgentDescription``: matching is that of the DF
(:doc:`fipa_management`). These functions return a FIPA-SL referential
expression, which you may also write yourself:

.. code-block:: text

   (all ?x (registered (df-agent-description :name ?x
                          :services (set (service-description :name door)))))
   (any ?x (or (registered (df-agent-description :name ?x :languages (set fipa-sl)))
               (= ?x (agent-identifier :name bob))))

``all``, ``any`` or ``iota``; then a formula made of ``registered``, of ``=``
with an ``agent-identifier``, and of ``or``. Any other formula is rejected
(``NOT_UNDERSTOOD``).

The content of a PROXY
----------------------

The initiator sends the ``proxy`` act (FIPA SC00037). Its content, in FIPA-SL,
is three expressions: the target agents, the act to pass on to them, and a
condition (``true`` by default):

.. code-block:: text

   (proxy
    :sender (agent-identifier :name alice)
    :receiver (agent-identifier :name broker)
    :content "((all ?x (registered (df-agent-description :name ?x :services (set (service-description :name door :type skill)))))
               (action (agent-identifier :name broker)
                       (request :sender (agent-identifier :name broker) :content \"open\" :protocol fipa-request))
               true)"
    :language fipa-sl
    :protocol fipa-brokering
    :conversation-id brk-alice-1)

``proxyContent()`` and ``readProxyContent()`` write and read this content;
``messageToSl()`` and ``messageFromSl()`` convert between an ACL message and
the SL term that describes it. The act is sent in the name of the
intermediary: its ``:sender`` is the broker.

The condition is set with ``setCondition()``. gAgent does not reason about
formulas: by default the intermediary refuses any condition other than
``true``; to accept others, override ``acceptProxy()`` and take them into
account in ``selectTargets()``.

Flow
----

.. list-table::
   :widths: 30 70
   :header-rows: 1

   * - Reply from the intermediary
     - Meaning, and function called on the initiator
   * - ``NOT_UNDERSTOOD``
     - unreadable content: ``handleNotUnderstood()``, end
   * - ``REFUSE``
     - ``(unsupported-act cfp)``, ``unsupported-condition``, or the reason
       given by ``acceptProxy()``: ``handleRefuse()``, end
   * - ``AGREE``
     - the search starts: ``handleAgree()``
   * - ``FAILURE`` ``failure-no-match``
     - no agent matches: ``handleNoMatch()``, end
   * - ``FAILURE`` ``(failure-proxy "reason")``
     - the DF search failed: ``handleProxyFailure()``, end
   * - ``INFORM`` ``((done (action broker (proxy (set ...)))))``
     - the act has been passed on to these agents: ``handleTargets()``

Then, for each agent:

.. list-table::
   :widths: 30 70
   :header-rows: 1

   * - Message
     - Meaning, and function called
   * - its reply
     - Brokering: relayed by the broker, with the ``:X-origin`` parameter
       naming the agent. Recruiting: sent by the agent itself.
       ``handleReply(agent, reply)``
   * - ``FAILURE`` ``(failure-brokering agent timeout)``
     - Brokering only: the agent did not answer the broker in time.
       ``handleBrokeringFailure(agent, message)``

When every agent has its reply (or its ``failure-brokering``),
``handleAllReplies()`` is called and the conversation is over. Without a reply
in time, ``handleTimeout()`` is called. Reasons are read with
``fipa::readReply(message).error``.

An act that calls for no reply (``INFORM``, ``CONFIRM``...) is passed on, and
the conversation ends at the intermediary's ``INFORM``.

Brokering: what the broker does
-------------------------------

With each agent, the broker opens a child conversation of the ``PROXY`` one
(see "Subcontracting: child conversations" in :doc:`protocols`), following the
``fipa-request`` flow. It can therefore pass on ``REQUEST``, ``REQUEST_WHEN``,
``REQUEST_WHENEVER``, ``QUERY_IF``, ``QUERY_REF`` and the acts without a
reply; it refuses the others (``unsupported-act``). It relays the final reply
of each agent, not its ``AGREE``.

``cancel()`` on the initiator sends ``CANCEL`` to the broker: it cancels its
child conversations and waits for them to end. If every agent confirmed, it
confirms (``handleCancelConfirmed()``). If one of them refused to cancel, or
did not answer, the broker answers ``FAILURE`` to the ``CANCEL``
(``handleCancelRefused()``): the result of that agent is then relayed when it
arrives, and the agents that did cancel are reported with
``(failure-brokering <agent> cancelled)``. A result that arrives after the
``CANCEL`` is never lost.

An agent may be designated by its own request: the initiator of a ``PROXY``
may be among the chosen agents, and then receives the act like the others.

The broker's child conversations, and its DF searches, are freed as soon as
they end: a long-running broker does not grow with the number of requests
served.

Recruiting: direct replies and designated receivers
---------------------------------------------------

The recruiter passes the act on with a ``:reply-to`` (:doc:`fipa_acl`) and the
``conversation-id`` of the ``PROXY``: the agents' replies reach the
initiator's behaviour directly. Like the broker, it passes on ``REQUEST``,
``REQUEST_WHEN``, ``REQUEST_WHENEVER``, ``QUERY_IF``, ``QUERY_REF`` and the
acts without a reply, and refuses the others (``unsupported-act``): the
conversation with the recruiter ends at the first reply, which suits neither
a ``CFP`` nor a ``SUBSCRIBE``. Override ``canForward()`` to decide otherwise.
A ``PROXY`` without a ``:protocol`` field is accepted.

To send the replies elsewhere, give the act a ``:reply-to``:

.. code-block:: cpp

   class Paint : public RecruitingInitiator {
   public:
       Paint(Agent* ag, ACLMessage act)
           : RecruitingInitiator(ag, "alice", "broker",
                 registeredAgents(fipa::DfAgentDescription().skill("door"), Which::Any),
                 std::move(act)) {}
       void handleTargets(const std::vector<AgentIdentifier>& agents) override {
           std::cout << agents.size() << " agent(s) told\n";
       }
   };

   ACLMessage paint() {
       ACLMessage act(ACLMessage::Performative::REQUEST);
       act.setContent("paint");
       act.setProtocol("fipa-request");
       act.addReplyTo(AgentIdentifier{"dave"});   // replies go to dave
       return act;
   }

The initiator's conversation then ends at the recruiter's ``INFORM``, unless
the initiator is itself among the designated agents.

``cancel()`` sends ``CANCEL`` to the recruiter as long as the act has not been
passed on; afterwards, to each agent that has not replied yet, and the agent
is the one that confirms.

Tuning the intermediary
-----------------------

``BrokeringParticipant`` and ``RecruitingParticipant`` share their options and
their functions to override (``ProxyParticipant``, in ``Proxy.hpp``):

.. code-block:: cpp

   class MyBroker : public BrokeringParticipant {
   public:
       static Options settings() {
           Options o;
           o.df = "df";                 // the DF reception agent
           o.df_timeout_ms = 2000;      // time allowed for a search
           o.sub_timeout_ms = 5000;     // time allowed for an agent's reply (broker)
           return o;
       }
       explicit MyBroker(Agent* ag) : BrokeringParticipant(ag, "broker", settings()) {}

       // Refuse some requesters.
       bool acceptProxy(const ACLMessage& proxy, const Proxy& content, fipa::Error& reason) override {
           if (proxy.getSender().name == "mallory") {
               reason = fipa::Error::refuse("unauthorised");
               return false;
           }
           return BrokeringParticipant::acceptProxy(proxy, content, reason);
       }

       // Choose among the matching agents: here, two at most.
       std::vector<AgentIdentifier> selectTargets(
           const ACLMessage&, const Proxy&, Which,
           const std::vector<fipa::DfAgentDescription>& candidates) override
       {
           std::vector<AgentIdentifier> chosen;
           for (const auto& c : candidates)
               if (chosen.size() < 2) chosen.push_back(c.name);
           return chosen;
       }
   };

``findAgents()`` can be overridden too, to search somewhere other than the DF.

Compared with the standard
--------------------------

- The text of SC00033H and SC00034H does not fix the form of every content.
  gAgent's are given above: ``failure-no-match``, ``failure-proxy`` and
  ``failure-brokering`` are FIPA-SL propositions in a ``FAILURE``.
- The ``INFORM`` sent after forwarding carries the list of agents, so that
  the initiator knows when every reply has arrived. It is sent in both
  protocols.
- ``:X-origin``, on a relayed reply, is specific to gAgent.
- The ``propagate`` act is not implemented: these two protocols do not use it.

Tests
-----

``tests/test_brokering.cpp`` runs both protocols in a simulation: one agent,
several, none, refusal, failure of an agent, timeouts, cancellation,
designated receiver, concurrent conversations.
``tests/test_brokering_platform.cpp`` runs them on a real platform.
