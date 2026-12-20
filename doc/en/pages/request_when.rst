Request-When and Request-Whenever
=================================

"Do this action **when** this condition becomes true." The FIPA Request-When
protocol (SC00028H, ``fipa-request-when``) hands an agent an action to do
later: it keeps the request, watches the condition, does the action when the
time comes, and reports the result.

- ``REQUEST_WHEN``: the action is done **once**, then the request is over;
- ``REQUEST_WHENEVER``: the action is done again **each time** the condition
  becomes true again, until cancellation.

.. code-block:: cpp

   #include <gagent/protocols/RequestWhen.hpp>

   using namespace gagent;
   using namespace gagent::protocols;

.. code-block:: text

   Initiator             Participant
       |-- REQUEST_WHEN ---->|   (action, condition), in FIPA-SL
       |<-- REFUSE ----------|   (or NOT_UNDERSTOOD)
       |<-- AGREE -----------|   the request is kept
       |                [the condition becomes true]
       |<-- INFORM ----------|   the action is done
       |   (or FAILURE)      |   it failed

In short
--------

The participant says how to tell whether a condition holds, and how to do
the action:

.. code-block:: cpp

   class Doorman : public RequestWhenParticipant {
   public:
       explicit Doorman(Agent* ag) : RequestWhenParticipant(ag, "bob") {}

       // Does the condition of this request hold now?
       bool conditionHolds(const ACLMessage&, const sl::Node& condition) override {
           return facts_.count(sl::print(condition)) != 0;
       }

       // It does: do the action, and give the result.
       void performAction(const ACLMessage& request, const sl::Node& action) override {
           std::cout << "opening\n";
           respond(request.getConversationId(), informDone(action));
       }

       // The application tells when its state changes.
       void learn(const std::string& fact) {
           facts_.insert(fact);
           conditionChanged();
       }

   private:
       std::set<std::string> facts_;
   };

The initiator gives the action and the condition, in FIPA-SL (:doc:`fipa_sl`):

.. code-block:: cpp

   class Open : public RequestWhenInitiator {
   public:
       explicit Open(Agent* ag)
           : RequestWhenInitiator(ag, "alice", "bob",
                 sl::action(sl::agent(AgentIdentifier{"bob"}),
                            sl::function("open", {sl::symbol("door")})),
                 sl::atom("present", {sl::symbol("alice")})) {}

       void handleAgree(const ACLMessage&) override    { std::cout << "request kept\n"; }
       void handleInform(const ACLMessage& m) override { std::cout << "done: " << m.getContent() << "\n"; }
       void handleRefuse(const ACLMessage& m) override { std::cout << "refused: " << m.getContent() << "\n"; }
   };

   // In setup()
   //   bob:   languages().add(sl::language());
   //          addBehaviour(new Doorman(this));
   //   alice: addBehaviour(new Open(this));

The content
-----------

Two FIPA-SL expressions: the action, then the condition.

.. code-block:: text

   (request-when
    :sender (agent-identifier :name alice)
    :receiver (agent-identifier :name bob)
    :content "((action (agent-identifier :name bob) (open door)) (present alice))"
    :language fipa-sl
    :protocol fipa-request-when
    :conversation-id rqw-alice-1)

The action is an ``(action agent term)``, a sequence ``(; a b)`` or a choice
``(| a b)``; the condition is any formula. ``requestWhenContent()`` writes
this content and ``readRequestWhenContent()`` reads it, with ``sl::parse``:

.. code-block:: cpp

   void read(const ACLMessage& request) {
       std::string reason;
       auto content = readRequestWhenContent(request.getContent(), &reason);
       if (!content) { std::cerr << reason << "\n"; return; }
       std::cout << sl::print(content->action) << " when "
                 << sl::print(content->condition) << "\n";
   }

A malformed content, or one that does not have this shape, gets
``NOT_UNDERSTOOD`` with ``(invalid-content ...)``; a language other than
``fipa-sl`` gets ``(unsupported-language ...)``, as in the other protocols
(see "Content languages" in :doc:`protocols`). A request without
``:language`` is read as FIPA-SL. The reasons are written in French.

gAgent does not reason about formulas: the application says whether a
condition holds.

Participant side
----------------

.. list-table::
   :widths: 38 62
   :header-rows: 1

   * - Function to override
     - Role
   * - ``acceptRequest(request, content, why)``
     - keep this request? False: ``REFUSE``, with ``why`` as content.
       Default: yes
   * - ``conditionHolds(request, condition)``
     - does the condition hold now? Default: only if it is ``true``
   * - ``performAction(request, action)``
     - do the action, without blocking; the result leaves through
       ``respond()``
   * - ``handleCancel(cancel)``
     - ``CANCEL`` received during the action: true if it is going to stop
   * - ``handleWithdrawn(request)``
     - ``CANCEL`` received outside an action: the request is no longer kept

The participant keeps as many requests as it accepts, each in its own
conversation; ``pendingCount()`` counts them.

**When the condition is evaluated.** ``conditionHolds()`` is called on the
agent's thread:

- when the request is accepted: if the condition already holds, the action
  starts at once, after the ``AGREE``;
- every ``poll_ms`` (third constructor parameter, 500 ms by default), counted
  from the acceptance;
- on the turn that follows a call to ``conditionChanged()``, for every kept
  request.

An application that knows when its state changes calls ``conditionChanged()``
and sets ``poll_ms`` to 0: nothing is then evaluated needlessly, and the
action starts at the instant of the change. ``conditionChanged()`` may be
called from any thread.

**The result of the action.** ``performAction()`` must not block. The result
leaves through ``respond(conversation, message)``, called inside
``performAction()`` or later, from any thread; meanwhile the agent serves its
other requests. Three functions write the message:

.. list-table::
   :widths: 40 60
   :header-rows: 1

   * - Call
     - Message
   * - ``informDone(action)``
     - ``INFORM`` ``((done action))``
   * - ``informResult(action, value)``
     - ``INFORM`` ``((result action value))``
   * - ``failure(action, reason)``
     - ``FAILURE`` ``(action reason)``; ``reason`` is a formula

A long action, done by another thread:

.. code-block:: cpp

   class Meter : public RequestWhenParticipant {
   public:
       explicit Meter(Agent* ag) : RequestWhenParticipant(ag, "bob", 0) {}
       ~Meter() override { for (auto& t : threads_) t.join(); }

       bool conditionHolds(const ACLMessage&, const sl::Node&) override { return ready_; }

       void performAction(const ACLMessage& request, const sl::Node& action) override {
           threads_.emplace_back([this, conv = request.getConversationId(), action] {
               const long long value = 42;   // the work, on this thread
               respond(conv, informResult(action, sl::integer(value)));
           });
       }

       // From the sensor's thread.
       void sensorReady() { ready_ = true; conditionChanged(); }

   private:
       std::atomic<bool>        ready_{false};
       std::vector<std::thread> threads_;
   };

Initiator side
--------------

.. list-table::
   :widths: 38 62
   :header-rows: 1

   * - Function called
     - When
   * - ``handleAgree()``
     - the request is kept
   * - ``handleInform()``
     - the action is done (``REQUEST_WHENEVER``: each time)
   * - ``handleFailure()``
     - the action failed: the request is over
   * - ``handleRefuse()``, ``handleNotUnderstood()``
     - the request is refused, or not understood
   * - ``handleTimeout()``
     - no reply within the delay
   * - ``handleCancelConfirmed()``, ``handleCancelRefused()``
     - outcome of ``cancel()``

Two delays, given to the constructor: ``timeout_ms`` (10 s by default) for
the first reply, ``AGREE`` included; ``result_timeout_ms`` for the result,
counted from the ``AGREE``. This second delay is 0 by default: **no limit**,
since the condition may stay false for a long time.

``prepareRequest()`` completes the request before it is sent (a
``:reply-to``, for instance: the ``AGREE`` and the result then go to the
designated agents); ``setParentConversation()`` makes it a child
conversation, cancelled with its parent (see "Subcontracting: child
conversations" in :doc:`protocols`).

Request-Whenever
----------------

``RequestWheneverInitiator`` is used like ``RequestWhenInitiator``; the
participant is the same.

.. code-block:: cpp

   class Light : public RequestWheneverInitiator {
   public:
       explicit Light(Agent* ag)
           : RequestWheneverInitiator(ag, "alice", "bob",
                 sl::action(sl::agent(AgentIdentifier{"bob"}),
                            sl::function("switch-on", {sl::symbol("lamp")})),
                 sl::atom("night")) {}

       // Called at each execution.
       void handleInform(const ACLMessage&) override {
           if (++times_ == 3) cancel();   // three times are enough
       }

   private:
       int times_ = 0;
   };

The action is done when the condition **becomes** true: after an execution,
it is done again only if the condition has been seen false, then true again.
A condition that already holds at acceptance counts as a first time. During
an execution, the condition of that request is not evaluated: two executions
of the same request never overlap.

The request ends with a cancellation, or with a ``FAILURE``: a failure of the
action ends the request. If ``result_timeout_ms`` is given, it restarts at
each ``INFORM``.

Cancellation
------------

``cancel()`` sends ``CANCEL``, as for Request (see "Deferred reply and
cancellation" in :doc:`protocols`); ``setCancelTimeout()`` sets the delay of
the reply.

.. list-table::
   :widths: 34 66
   :header-rows: 1

   * - When the ``CANCEL`` arrives
     - What the participant does
   * - before the condition, or between two executions
     - drops the request, calls ``handleWithdrawn()``, confirms (``INFORM``)
   * - during the action, ``handleCancel()`` returns true
     - the application stops the action and calls ``confirmCancel()``:
       ``INFORM``
   * - during the action, ``handleCancel()`` returns false (default)
     - ``REQUEST_WHEN``: refuses (``FAILURE``), the result will come.
       ``REQUEST_WHENEVER``: the current execution runs to its end, its
       result leaves, then the cancellation is confirmed
   * - after the result
     - nothing: the result crossed the ``CANCEL``, and it is the one that
       counts

Through a broker
----------------

A broker or a recruiter (:doc:`brokering`) forwards a ``REQUEST_WHEN`` like
any other act:

.. code-block:: cpp

   ACLMessage openAct() {
       ACLMessage act(ACLMessage::Performative::REQUEST_WHEN);
       act.setContent(requestWhenContent(
           sl::action(sl::agent(AgentIdentifier{"bob"}), sl::function("open", {sl::symbol("door")})),
           sl::atom("present", {sl::symbol("alice")})));
       act.setLanguage(sl::FIPA_SL);
       act.setProtocol(FIPA_REQUEST_WHEN);
       return act;
   }
   // new BrokeringInitiator(this, "alice", "broker", namedAgents({"bob"}), openAct())

The broker then holds a real ``fipa-request-when`` conversation with each
agent: it waits for the condition with no time limit
(``Options::sub_condition_timeout_ms``, 0 by default; a positive value bounds
the wait), and relays every result. Of a ``REQUEST_WHENEVER``, all executions
are relayed, until cancellation. A ``CANCEL`` from the initiator is passed on
to the agents; when the broker gives up (timeout), it sends ``CANCEL`` to the
agent itself, which therefore does not keep the request.

Lifetime, actor, giving up
--------------------------

- ``:reply-by`` (FIPA date, see :doc:`fipa_acl`) is enforced on both sides.
  The initiator derives its first-reply timeout from it. The participant
  stops keeping the request at that date: ``handleExpired()`` is called, the
  ``request_expired`` trace is written, and the initiator receives
  ``FAILURE``, ``(expired)``. A relative date is counted from reception.
- The actor of the action must be the participant: a request whose action
  names another agent receives ``REFUSE``, ``(unexpected-actor <name>)``. The
  short name and ``name@platform`` are accepted, for the agent name as well
  as for the name of the queue the participant listens on.
- ``setCancelOnTimeout(true)`` on the initiator: at the timeout, it sends
  ``CANCEL`` before giving up, so that the participant does not keep a
  request nobody waits for. False by default. A single give-up ``CANCEL``
  leaves per conversation: if it is refused, the result is awaited for one
  more timeout, then ``handleTimeout()``; if the participant does not know
  the conversation (``FAILURE``, ``(unknown-conversation)``),
  ``handleTimeout()`` is called at once.
- Request that did not leave (refused send): ``handleNotSent()``, which by
  default calls ``handleFailure()`` with the content
  ``(not-sent <receiver>)``.
- An ``INFORM`` of ``REQUEST_WHENEVER`` received without ``AGREE`` counts as
  agreement: the first-reply timeout no longer runs.

Compared with the standard
--------------------------

- Standard SC00028H describes ``REQUEST_WHEN``. ``REQUEST_WHENEVER`` is an
  act of SC00037 with no protocol of its own: gAgent serves it in the same
  protocol, under the same name ``fipa-request-when``.
- The ``AGREE`` is always sent, even if the condition already holds.
- The semantics of FIPA-SL are not followed: "the condition becomes true" is
  whatever ``conditionHolds()`` answers.
- A kept request without ``:reply-by`` stays kept until someone cancels it:
  the participant does not know whether the initiator still exists.

Tests
-----

``tests/test_request_when.cpp`` plays the protocol in simulation, at exact
virtual instants: condition already true, true later, never true, refusal,
failure, cancellations, several requests at once, ``REQUEST_WHENEVER``
repetitions, ``:reply-to``, broker; then in real time, with calls from other
threads.
