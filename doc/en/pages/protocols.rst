FIPA interaction protocols
==========================

FIPA interaction protocols define standard sequences of ACL exchanges
between agents. They are implemented in ``include/gagent/protocols/`` as
reusable ``Behaviour`` classes.

Contract Net (FIPA SC00029H)
----------------------------

The **Contract Net Protocol** lets an agent (the initiator) delegate a
task to the most suitable agent among several candidates (participants),
through a bidding mechanism.

.. figure:: /figures/seq-contract-net.svg
   :align: center

Include
~~~~~~~

.. code-block:: cpp

   #include <gagent/protocols/ContractNet.hpp>
   using namespace gagent::protocols;

ContractNetInitiator
~~~~~~~~~~~~~~~~~~~~

Create a subclass and override the virtual methods:

.. code-block:: cpp

   class MyInitiator : public ContractNetInitiator {
   public:
       MyInitiator(Agent* ag,
                   const std::string& my_name,
                   const std::vector<AgentIdentifier>& participants)
           : ContractNetInitiator(
               ag,
               my_name,
               [](){
                   ACLMessage cfp(ACLMessage::Performative::CFP);
                   cfp.setContent("my task");
                   cfp.setOntology("my-ontology");
                   return cfp;
               }(),
               participants,
               5000,   // proposal timeout (ms)
               10000)  // result timeout (ms)
       {}

       // Selects the agents to accept among the received proposals
       std::vector<std::string> selectProposals(
               const std::vector<ACLMessage>& proposals) override
       {
           // Example: take the proposal with the lowest cost
           std::string best;
           int best_cost = INT_MAX;
           for (auto& p : proposals) {
               int cost = std::stoi(p.getContent());
               if (cost < best_cost) { best_cost = cost; best = p.getSender().name; }
           }
           return { best };
       }

       void handleInform(const ACLMessage& result) override {
           std::cout << "Result: " << result.getContent() << "\n";
           this_agent->doDelete();
       }

       void handleRefuse(const ACLMessage& msg) override {
           std::cout << msg.getSender().name << " refused\n";
       }
   };

.. list-table::
   :header-rows: 1
   :widths: 35 65

   * - Method to override
     - Description
   * - ``selectProposals(proposals)``
     - **Required.** Returns the names of the agents to accept.
   * - ``handleInform(msg)``
     - Result received from the accepted participant.
   * - ``handleFailure(msg)``
     - Failure reported by the participant.
   * - ``handleRefuse(msg)``
     - Refusal from a participant.
   * - ``handleCancelConfirmed(msg)``
     - After ``cancel()``: this participant has stopped.
   * - ``handleCancelRefused(msg)``
     - After ``cancel()``: this participant goes on, its result will come.

``cancel()`` (any thread) cancels the task: before a proposal is selected,
every participant that has not refused receives ``CANCEL``; afterwards, only
the winners whose result is missing.

Constructor parameters:

.. list-table::
   :header-rows: 1
   :widths: 30 70

   * - Parameter
     - Description
   * - ``my_name``
     - Name of the initiator - determines the ``/acl_<my_name>`` queue
   * - ``cfp``
     - CFP message to send (content already set)
   * - ``participants``
     - List of receiving ``AgentIdentifier``
   * - ``proposal_timeout_ms``
     - Time allowed to receive all proposals (default: 5000 ms)
   * - ``result_timeout_ms``
     - Time allowed to receive the execution result (default: 10000 ms)

ContractNetParticipant
~~~~~~~~~~~~~~~~~~~~~~

.. code-block:: cpp

   class MyParticipant : public ContractNetParticipant {
   public:
       MyParticipant(Agent* ag, const std::string& my_name)
           : ContractNetParticipant(ag, my_name) {}

       // Evaluate the CFP and answer PROPOSE or REFUSE
       ACLMessage prepareProposal(const ACLMessage& cfp) override {
           if (overloaded_) {
               ACLMessage r(ACLMessage::Performative::REFUSE);
               r.setContent("overloaded");
               return r;
           }
           ACLMessage prop(ACLMessage::Performative::PROPOSE);
           prop.setContent(std::to_string(my_price_));
           return prop;
       }

       // Execute the accepted task and report INFORM or FAILURE
       ACLMessage executeTask(const ACLMessage& accept) override {
           // ... execution ...
           ACLMessage result(ACLMessage::Performative::INFORM);
           result.setContent("done");
           this_agent->doDelete();
           return result;
       }
   };

.. list-table::
   :header-rows: 1
   :widths: 35 65

   * - Method to override
     - Description
   * - ``prepareProposal(cfp)``
     - **Required.** Returns PROPOSE (offer) or REFUSE (reason).
   * - ``executeTask(accept)``
     - **Required.** Executes the task. Returns INFORM or FAILURE.
       Not called for a deferred task.
   * - ``decide(accept)``, ``handleDeferred(accept)``, ``handleCancel(cancel)``
     - Long task: same contract as ``RequestParticipant``, see
       `Deferred reply and cancellation`_.

The behaviour ends automatically (``done()`` = true) after:

- sending a REFUSE
- sending INFORM or FAILURE after an ACCEPT
- receiving a REJECT_PROPOSAL

A new CFP in the same conversation (Iterated Contract Net, see below) is a
new round: ``prepareProposal()`` answers it.

Iterated Contract Net (FIPA SC00030H)
-------------------------------------

The Contract Net, with rounds. Given the proposals, the initiator accepts
some, or sends a revised CFP to some of those who proposed, or stops.
Proposals that are not kept receive ``REJECT_PROPOSAL``. All rounds take
place in the same conversation, with the protocol
``fipa-iterated-contract-net``.

.. code-block:: text

   Initiator                           Participants
       |-- CFP ------------------------->|   round 1
       |<-- PROPOSE / REFUSE ------------|
       |   decideRound(1, proposals)
       |-- REJECT_PROPOSAL ------------->|   proposals not kept
       |-- CFP (revised) --------------->|   round 2, among those who proposed
       |<-- PROPOSE / REFUSE ------------|
       |   decideRound(2, proposals) ...
       |-- ACCEPT_PROPOSAL ------------->|   then INFORM or FAILURE, as in the Contract Net

.. code-block:: cpp

   #include <gagent/protocols/IteratedContractNet.hpp>

   class Acheteur : public gagent::protocols::IteratedContractNetInitiator {
   public:
       using IteratedContractNetInitiator::IteratedContractNetInitiator;

       Round decideRound(int round, const std::vector<gagent::ACLMessage>& offres) override {
           if (offres.empty()) return Round::stop();
           const auto& meilleure = offres.front();      // here, the first proposal
           if (round == 3) return Round::accept({meilleure.getSender().name});
           gagent::ACLMessage cfp(gagent::ACLMessage::Performative::CFP);
           cfp.setContent("budget 100");
           return Round::iterate({meilleure.getSender().name}, cfp);
       }
       void handleNoAgreement(int /*round*/) override { /* end without agreement */ }
   };

   // Paramètres de ContractNetInitiator, plus le nombre maximal de rondes :
   // new Acheteur(agent, "acheteur", cfp, participants, 5000, 10000, 3);

.. list-table::
   :header-rows: 1
   :widths: 35 65

   * - Decision
     - Effect
   * - ``Round::accept(names)``
     - These proposals are accepted, the others rejected; the rest is the
       Contract Net (result, timeout, cancellation).
   * - ``Round::iterate(names, cfp)``
     - New round with this CFP, to those in ``names`` who proposed; the
       other proposals are rejected. If none of them proposed, the
       negotiation stops.
   * - ``Round::stop()``
     - All proposals are rejected.

``handleNoAgreement(round)`` is called when the negotiation ends with no
accepted proposal: ``stop()``, ``accept({})``, a new round with nobody, or
the maximum number of rounds reached (a new round requested at the last
round does not take place). The proposal timeout starts again at each round;
a reply to a past round is ignored. ``cancel()``, ``:reply-to`` and
``setParentConversation()`` are those of ``ContractNetInitiator``.

On the participant side nothing changes: ``ContractNetParticipant`` serves
both protocols. It answers each CFP of the conversation with
``prepareProposal()``, which receives the revised CFP, and ends on a
``REJECT_PROPOSAL``, a ``REFUSE`` or the result.

Examples: ``tests/test_iterated_contract_net.cpp``.

Subscribe-Notify (FIPA SC00035H)
--------------------------------

The **Subscribe-Notify Protocol** lets an agent (the subscriber)
subscribe to the notifications of a publisher agent. The publisher sends
an ``INFORM`` to all its active subscribers at each state change.

.. figure:: /figures/seq-subscribe.svg
   :align: center

Include
~~~~~~~

.. code-block:: cpp

   #include <gagent/protocols/SubscribeNotify.hpp>
   using namespace gagent::protocols;

SubscribeInitiator
~~~~~~~~~~~~~~~~~~

.. code-block:: cpp

   class MySubscriber : public SubscribeInitiator {
   public:
       MySubscriber(Agent* ag, const std::string& my_name,
                    const std::string& publisher)
           : SubscribeInitiator(
               ag,
               my_name,
               publisher,
               "temperature",  // topic / content of the SUBSCRIBE
               "sensors",      // ontology (optional)
               5000)           // AGREE timeout in ms (default: 5000)
       {}

       void handleNotify(const ACLMessage& msg) override {
           std::cout << "Notification: " << msg.getContent() << "\n";
       }

       void handleRefuse(const ACLMessage& msg) override {
           std::cout << "Refused: " << msg.getContent() << "\n";
       }

       // Return true to send CANCEL and unsubscribe
       bool shouldCancel() override {
           return notifications_received_ >= 10;
       }
   };

.. list-table::
   :header-rows: 1
   :widths: 35 65

   * - Method to override
     - Description
   * - ``handleNotify(msg)``
     - Called for each ``INFORM`` received from the publisher (including
       the last one after CANCEL).
   * - ``handleRefuse(msg)``
     - The publisher refused the subscription.
   * - ``shouldCancel()``
     - Called at each tick. Return ``true`` to send ``CANCEL`` and
       finish.

``done()`` returns ``true`` after receiving ``REFUSE`` or after the
``CANCEL`` has been processed.

SubscribeParticipant
~~~~~~~~~~~~~~~~~~~~

.. code-block:: cpp

   class MyPublisher : public SubscribeParticipant {
       int tick_ = 0;
   public:
       MyPublisher(Agent* ag, const std::string& my_name)
           : SubscribeParticipant(ag, my_name, 200) {}  // poll_ms

       bool handleSubscribe(const ACLMessage& sub) override {
           // Accept or refuse the subscription
           return true;
       }

       std::string handleCancel(const std::string& subscriber) override {
           // Return the content of the last INFORM (empty = none)
           return "end-of-subscription";
       }

       void action() override {
           SubscribeParticipant::action();  // handles incoming SUBSCRIBE / CANCEL

           // Publish periodically
           if (++tick_ % 10 == 0) {
               notify(std::to_string(temperature_));
           }
       }
   };

.. list-table::
   :header-rows: 1
   :widths: 35 65

   * - Method to override
     - Description
   * - ``handleSubscribe(msg)``
     - Return ``true`` to accept (``AGREE``), ``false`` to refuse
       (``REFUSE``). Accepts everything by default.
   * - ``handleCancel(subscriber)``
     - Called when a subscriber unsubscribes. Return the content of the
       last ``INFORM`` to send (empty = none).

.. list-table::
   :header-rows: 1
   :widths: 35 65

   * - Public method
     - Description
   * - ``notify(content, ontology="", language="")``
     - Sends an ``INFORM`` to **all** active subscribers.
   * - ``notifyOne(subscriber, content, ontology="", language="")``
     - Sends an ``INFORM`` to **a single** subscriber (to each of its
       subscriptions).
   * - ``subscriberCount()``
     - Returns the number of active subscriptions.

An agent can hold several subscriptions at once, one per conversation. If it
is restarted and subscribes again without cancelling, its old subscriptions
are removed.

``done()`` always returns ``false`` - the publisher runs forever.

Complete example (Subscribe-Notify)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

See ``tests/test_subscribe_notify.cpp`` - temperature sensor: the
publisher emits every 200 ms, the subscriber cancels after 3
notifications.

.. code-block:: bash

   cd build/tests
   ./test_subscribe_notify

Request (FIPA SC00026H)
-----------------------

The **Request Protocol** is the simplest FIPA protocol: an initiator
sends a request to a participant, which executes it and returns the
result.

.. figure:: /figures/seq-request.svg
   :align: center

Include
~~~~~~~

.. code-block:: cpp

   #include <gagent/protocols/Request.hpp>
   using namespace gagent::protocols;

RequestInitiator
~~~~~~~~~~~~~~~~

.. code-block:: cpp

   class MyRequester : public RequestInitiator {
   public:
       MyRequester(Agent* ag, const std::string& my_name,
                   const std::string& target)
           : RequestInitiator(
               ag,
               my_name,
               target,
               "add(3,4)",   // request content
               "math",       // ontology (optional)
               10000)        // timeout in ms (default: 10000); one more
                             // argument sets the result timeout after AGREE
       {}

       void handleInform(const ACLMessage& msg) override {
           std::cout << "Result: " << msg.getContent() << "\n";
       }

       void handleRefuse(const ACLMessage& msg) override {
           std::cout << "Refused: " << msg.getContent() << "\n";
       }

       void handleTimeout() override {
           std::cerr << "No answer!\n";
       }
   };

.. list-table::
   :header-rows: 1
   :widths: 35 65

   * - Method to override
     - Description
   * - ``handleInform(msg)``
     - Request processed successfully.
   * - ``handleRefuse(msg)``
     - The participant refused.
   * - ``handleFailure(msg)``
     - The participant failed after accepting.
   * - ``handleAgree(msg)``
     - The participant accepted (long processing under way).
   * - ``handleNotUnderstood(msg)``
     - Request not understood.
   * - ``handleTimeout()``
     - No answer within the allowed time (to the REQUEST or the CANCEL).
   * - ``handleCancelConfirmed(msg)``
     - After ``cancel()``: the work has stopped, there will be no result.
   * - ``handleCancelRefused(msg)``
     - After ``cancel()``: the request goes on, the result will come.
   * - ``prepareRequest(req)``
     - Just before sending: complete the REQUEST (for example
       ``req.setLanguage("scheme")``). The conversation-id is kept.

``done()`` returns ``true`` as soon as an answer is received or on
timeout.

RequestParticipant
~~~~~~~~~~~~~~~~~~

.. code-block:: cpp

   class MyServer : public RequestParticipant {
   public:
       MyServer(Agent* ag, const std::string& my_name)
           : RequestParticipant(ag, my_name, 500) {}  // tick_ms

       ACLMessage handleRequest(const ACLMessage& req) override {
           // Process the request and return INFORM, REFUSE or FAILURE
           ACLMessage reply = req.createReply(ACLMessage::Performative::INFORM);
           reply.setSender(AgentIdentifier{my_name_});
           reply.setContent("7");
           return reply;
       }
   };

.. list-table::
   :header-rows: 1
   :widths: 35 65

   * - Method to override
     - Description
   * - ``handleRequest(req)``
     - **Required.** Processes the request and returns the answer
       (INFORM, REFUSE or FAILURE). Returns an empty INFORM by default.

``done()`` always returns ``false`` - the participant runs forever and
can process several successive requests.

Deferred reply and cancellation
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

``handleRequest()`` runs on the agent thread: a long task would keep the
agent from answering others. ``decide()`` can defer it: ``AGREE`` is sent at
once, and the answer comes later through ``respond()``.

.. code-block:: cpp

   class Worker : public RequestParticipant {
   public:
       using RequestParticipant::RequestParticipant;

       Decision decide(const ACLMessage& req) override {
           return is_long(req) ? Decision::Defer : Decision::Reply;
       }
       // AGREE has been sent: start the work, without blocking
       void handleDeferred(const ACLMessage& req) override { start(req); }

       // A CANCEL arrived before the answer
       bool handleCancel(const ACLMessage& cancel) override {
           stop(cancel.getConversationId());
           return confirmCancel(cancel.getConversationId());
       }
   };

   // When the work ends, from any thread:
   worker->respond(conversation_id, result);

.. list-table::
   :header-rows: 1
   :widths: 35 65

   * - ``handleCancel()``
     - Effect
   * - returns ``false`` (default)
     - ``FAILURE``: cancellation refused, the work goes on and its answer
       will come through ``respond()``.
   * - returns ``true``
     - The work is going to stop: call ``confirmCancel()``, now or later, or
       ``respond()`` if it finished in the meantime.

On the initiator side, ``cancel()`` sends the ``CANCEL``. If the result
crosses it on the way, the result wins: ``handleInform()`` is called, not
``handleCancelConfirmed()``. They are told apart by ``:in-reply-to``, which
repeats the ``:reply-with`` of the ``CANCEL`` in a confirmation.

``respond()``, ``confirmCancel()`` and ``cancel()`` are thread-safe as long
as the behaviour exists. In simulation, a ``runAsync()`` task runs in place:
call ``respond()`` when its result is ready, not from the task.

Stopping a task can take longer than accepting it (stopping an arm, for
example). ``setCancelTimeout(ms)``, before ``cancel()``, gives the reply to the
``CANCEL`` its own timeout, counted from when it is sent. Without it, the
timeout is ``timeout_ms``: a short timeout spots a silent agent quickly
without taking an agent that is stopping cleanly for a silent one.

A request that carries ``:reply-by`` as a FIPA date has an end of life: if it
is still deferred at that date, the participant drops it
(``handleExpired()``, ``request_expired`` trace) and answers ``FAILURE``,
content ``(expired)``: the initiator knows at once that nothing will come.
The initiator also derives its first-reply timeout from ``:reply-by``.

Examples: ``tests/test_deferred_reply.cpp``.

Subcontracting: child conversations
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

To keep its promise, an agent often calls on others. Linked to the original
request, these conversations are cancelled with it: their identifier starts with
their parent's (``cnp-client-1/req-a-4``).

.. code-block:: cpp

   class Contractor : public ContractNetParticipant {
       // prepareProposal(), executeTask()...
       Decision decide(const ACLMessage&) override { return Decision::Defer; }

       void handleDeferred(const ACLMessage& accept) override {
           auto* sub = new MyRequest(this_agent, "a", "b", "open the door");
           sub->setParentConversation(accept.getConversationId());
           this_agent->addBehaviour(sub);          // its result will call respond()
       }
       bool handleCancel(const ACLMessage& c) override { return cascadeCancel(c); }
   };

``setParentConversation()`` exists on the four initiators (Request, Contract Net,
Propose, Subscribe); call it once, before ``addBehaviour()``.
``cascadeCancel()``, on ``RequestParticipant`` and ``ContractNetParticipant``,
cancels the child conversations and confirms when all of them have ended. If
``b`` also subcontracts, the cancellation keeps going down.

- A subcontractor that refuses the cancellation finishes its work: if its result
  is given to ``respond()``, that is what is sent, not the confirmation.
- A silent subcontractor does not block: the confirmation is sent when the
  sub-request times out. The initiator's delay must therefore be longer than that
  of its sub-requests.

For a goal the agent sets itself, create the root:

.. code-block:: cpp

   const std::string goal = makeConversationId(this, "goal", "a");
   request->setParentConversation(goal);
   subscription->setParentConversation(goal);
   // stop everything
   subConversations()->cancel(goal, [this] { /* all ended */ });

``MessageTemplate::conversationTree(goal)`` claims all the messages of a goal,
except those of a conversation already claimed or of a participant.

Examples: ``tests/test_sub_conversations.cpp``.

Complete example
~~~~~~~~~~~~~~~~

See ``tests/test_request.cpp`` - an agent computes 3+4 remotely.

.. code-block:: bash

   cd build/tests
   ./test_request

Query (FIPA SC00027H)
---------------------

To **ask a question** rather than request an action: ``QUERY_IF`` (is this
proposition true?) or ``QUERY_REF`` (what is this value?).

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

   class Answer : public QueryParticipant {
   public:
       Answer(Agent* ag) : QueryParticipant(ag, "bob") {}
       ACLMessage handleQuery(const ACLMessage& q) override {
           return answer(q, q.getContent() == "(door-open)" ? "true" : "false");
       }
   };

Everything else works as in Request: same methods to override, cancellation,
deferred reply and child conversations. The form of the answer is up to you;
for queries and answers in FIPA-SL, see :doc:`fipa_sl`.

Irregular cases
---------------

What the protocols do when the exchange does not follow the diagram:

- **No conversation identifier**: the standard makes ``:conversation-id``
  optional, and an agent of another platform may leave it out. A ``CFP`` or
  ``SUBSCRIBE`` without it is accepted. What follows is recognised by the
  sender and by the tags: each reply carries in ``:in-reply-to`` the
  ``:reply-with`` of the message it answers, and the proposal carries a
  ``:reply-with`` that the ``ACCEPT_PROPOSAL`` must repeat (or leave
  empty). The notifications of a subscription repeat the ``:reply-with`` of
  the ``SUBSCRIBE``. Limits: a single subscription without identifier per
  agent, and the next round of an iterated Contract Net is not followed
  without an identifier. gAgent initiators always set an identifier.
  ``MessageTemplate::conversation("")`` claims nothing.
- **Refused send**: when the message that opens a conversation does not
  leave (receiver queue full, message too long), the initiator ends at
  once: ``handleNotSent()`` receives a ``FAILURE`` built locally, content
  ``(not-sent <receiver>)``, and by default calls ``handleFailure()``
  (``handleProxyFailure()`` for Brokering and Recruiting,
  ``handleTimeout()`` for Propose, whose ``outcome()`` is ``NotSent``;
  ``handleRefuse()`` for an invited agent of a Contract Net, which is then
  not waited for). A participant's reply that does not leave writes the
  ``acl_not_sent`` trace, with the conversation.
- **Giving up**: an initiator sends a single give-up ``CANCEL`` per
  conversation. If the participant refuses it, the result is awaited for one
  more timeout, then the conversation ends. If the participant answers
  ``FAILURE``, ``(unknown-conversation)`` (it may have been restarted), the
  conversation ends at once (``handleCancelUnknown()``, which by default
  calls ``handleCancelRefused()``).
- **Contract Net**: a single proposal and a single result count per agent;
  the proposal of an agent that did not receive the ``CFP``, or the result
  of an agent that was not selected, is ignored (``cnp_ignored`` trace).
  When a winner does not return its result in time,
  ``handleResultTimeout()`` is called for it and it receives ``CANCEL``. The
  proposal deadline follows the ``:reply-by`` of the ``CFP`` when it is a
  FIPA date.
- **Iterated Contract Net**: a revised ``CFP`` carries over the language,
  ontology, ``:reply-by``, ``:reply-to`` and ``X-`` parameters of the
  previous one, except an absolute ``:reply-by`` already past (the round
  then has the proposal timeout); a kept participant that does not answer a round receives
  ``REJECT_PROPOSAL`` at the end.
- **Subscribe**: ``SUBSCRIBE`` and ``CANCEL`` carry ``:receiver``; a
  notification that arrives before the ``AGREE`` is kept; ``FAILURE`` ends
  the subscription (``handleFailure()``); without an ``AGREE`` in time, the
  subscriber sends ``CANCEL`` before giving up; the publisher confirms a
  ``CANCEL`` with an ``INFORM`` whose ``:in-reply-to`` repeats the
  ``:reply-with`` of the ``CANCEL``, which tells it apart from a
  notification. A ``CANCEL`` without ``:reply-with`` (subscriber of version
  3.7 or earlier) only receives, as before, the last message of
  ``handleCancel()`` if there is one.
- **Propose**: the ``CANCEL`` of a proposal reaches the responder even
  without a ``:protocol`` field; the state of answered proposals is kept for
  the last ``ProposeResponder::MAX_ANSWERED`` (1024).
- **Cancellation and ``:reply-to``**: the confirmation or refusal of a
  ``CANCEL`` goes to whoever sent the ``CANCEL`` (or to its ``:reply-to``),
  not to the receivers designated by the original request.
- **CANCEL without a request in progress** (Request, Request-When): for a
  conversation the participant has never seen, it answers ``FAILURE``,
  ``(unknown-conversation)``, and the canceller does not wait for its
  timeout; for a conversation already finished, it does not answer, the
  reply already sent is enough. The participant remembers its last 256
  conversations for this.
- **Message that arrives after its ``:reply-by``**: a late ``CFP``,
  ``PROPOSE`` or ``SUBSCRIBE`` is ignored, without a reply, with the
  ``expired_on_arrival`` trace (fields ``agent``, ``from``, ``conv``,
  ``perf`` and ``reply_by``): its sender has already stopped waiting, a reply would reach a
  closed conversation. A request already accepted, however, is not dropped
  silently: at the deadline, the participant of Request, Request-When and
  Contract Net answers ``FAILURE``, ``(expired)`` (``handleExpired()``). A
  deferred proposal of Propose is dropped without a reply, since that
  protocol has no ``FAILURE``. A relative date is counted from the
  reception of the message.
- **Addressing oneself**: an initiator only claims the replies of its
  conversation, not the act that opens it; an agent can therefore be both
  initiator and participant of the same conversation.

Content languages
-----------------

An agent can declare the languages (``:language``) it understands, with an
optional check of the content:

.. code-block:: cpp

   void setup() override {
       languages().add("scheme");
       languages().add("pddl", [](const std::string& text, const std::string& ontology) {
           return std::string(text.empty() ? "empty content" : "");   // empty: valid
       });
   }

The participants of every protocol then answer ``NOT_UNDERSTOOD`` by themselves to
a request in another language (``(unsupported-language x)``) or with invalid
content (``(invalid-content reason)``), without calling your code. A request with
no ``:language`` is passed on; with no declared language, nothing is checked.

Languages added in ``setup()`` are announced to the DF. To pick a language the
other agent understands, in order of preference:

.. code-block:: cpp

   gagent::platform::DFClient df;
   auto lang = df.commonLanguage("bob", {"pddl", "scheme"});   // std::optional

The ``fipa-sl`` language is provided, with its reader and its check:
``languages().add(sl::language())``, see :doc:`fipa_sl`.

Examples: ``tests/test_query_language.cpp``.

ACL messaging - AclMQ
---------------------

The low-level functions are available separately for direct use:

.. note::

   These low-level functions wait with a blocking call (``acl_receive``
   with a timeout). They are meant for use outside an agent (tools, tests) or
   in a ``ThreadedBehaviour``. In an ordinary behaviour, use ``listen()``,
   ``receive()`` and ``block()``, which do not block the agent thread: see the
   example in :doc:`messaging` and :doc:`migration`.

.. code-block:: cpp

   #include <gagent/messaging/AclMQ.hpp>
   using namespace gagent::messaging;

   // Send
   acl_send("bob", msg);

   // Receive with a timeout
   auto opt = acl_receive("alice", 5000);  // ms
   if (opt) { /* process *opt */ }

   // Release the queue at the end of the agent (in takeDown())
   acl_unlink("alice");

Complete example (Contract Net)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

See ``tests/test_contract_net.cpp`` - delivery auction with 3 carriers
and selection of the cheapest one.

.. code-block:: bash

   cd build/tests
   ./test_contract_net
