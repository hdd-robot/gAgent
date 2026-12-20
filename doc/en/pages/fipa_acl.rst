FIPA ACL
========

The **FIPA ACL** standard (Agent Communication Language) defines a
communication protocol between agents based on **performatives** and
**s-expressions**.

Performatives
-------------

.. list-table::
   :widths: 25 75
   :header-rows: 1

   * - Performative
     - Meaning
   * - ``request``
     - Asks the receiving agent to perform an action
   * - ``inform``
     - States that the proposition is true
   * - ``query-ref``
     - Asks for the value of an expression
   * - ``query-if``
     - Asks whether a proposition is true
   * - ``cfp``
     - Call for Proposal (negotiation protocol)
   * - ``propose``
     - Answers a CFP with a proposal
   * - ``accept-proposal``
     - Accepts a proposal
   * - ``reject-proposal``
     - Rejects a proposal
   * - ``agree``
     - Agrees to perform an action
   * - ``refuse``
     - Refuses to perform an action
   * - ``failure``
     - Reports that an action failed
   * - ``not-understood``
     - Reports that the message was not understood
   * - ``subscribe``
     - Subscribes to notifications
   * - ``cancel``
     - Cancels a previous request

Message fields
--------------

.. list-table::
   :widths: 25 75
   :header-rows: 1

   * - Field
     - Description
   * - ``:sender``
     - Identifier of the sending agent
   * - ``:receiver``
     - Identifier(s) of the receiving agent(s)
   * - ``:content``
     - Message content (an expression in the declared language)
   * - ``:language``
     - Content language (``fipa-sl``, ``prolog``, etc.)
   * - ``:ontology``
     - Ontology shared by sender and receiver
   * - ``:protocol``
     - Interaction protocol in use
   * - ``:conversation-id``
     - Conversation identifier
   * - ``:reply-with``
     - Reference for the expected reply
   * - ``:in-reply-to``
     - Reference of the message being answered
   * - ``:reply-by``
     - Deadline for the reply (``setReplyBy()``, ``setReplyByTime()``);
       enforced by several protocols when it is a FIPA date. See
       :ref:`below <acl-reply-by>`
   * - ``:reply-to``
     - Agents to reply to, instead of the sender (``addReplyTo()``). See
       :ref:`below <acl-reply-to>`
   * - ``:encoding``
     - Content encoding
   * - ``:X-...``
     - User-defined parameters (``setUserParameter()``). See
       :ref:`below <acl-user-parameters>`

Usage in C++
------------

Creating a message
~~~~~~~~~~~~~~~~~~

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

Serializing
~~~~~~~~~~~

.. code-block:: cpp

   std::string raw = msg.toString();
   // -> (request
   //    :sender (agent-identifier :name alice)
   //    :receiver (set (agent-identifier :name bob))
   //    :content "(action bob (query-time))"
   //    :language fipa-sl
   //    :ontology time-ontology
   //    :conversation-id conv-42)

Parsing
~~~~~~~

.. code-block:: cpp

   auto opt = ACLMessage::parse(raw);
   if (opt) {
       ACLMessage& m = *opt;
       std::cout << m.getContent() << "\n";
   }

Creating a reply
~~~~~~~~~~~~~~~~

.. code-block:: cpp

   // Automatically creates a message with :in-reply-to filled in
   ACLMessage reply = msg.createReply(ACLMessage::Performative::INFORM);
   reply.setSender (AgentIdentifier{"bob"});
   reply.setContent("It is 21:00:00");

.. _acl-reply-to:

Replying to other agents: ``:reply-to``
---------------------------------------

A message can name the agents the reply must go to, instead of its sender
(FIPA SC00061):

.. code-block:: cpp

   ACLMessage req(ACLMessage::Performative::REQUEST);
   req.setSender  (AgentIdentifier{"alice"});
   req.addReceiver(AgentIdentifier{"bob"});
   req.addReplyTo (AgentIdentifier{"carol"});
   req.addReplyTo (AgentIdentifier{"dave"});
   // -> :reply-to (set (agent-identifier :name carol) (agent-identifier :name dave))

   ACLMessage reply = req.createReply(ACLMessage::Performative::INFORM);
   // reply is addressed to carol and dave, not to alice

``createReply()`` addresses the reply to the agents of ``:reply-to`` when there
are any, otherwise to the sender, as before. ``replyDestinations()`` returns
these agents. The reply itself takes over neither ``:reply-to``, nor
``:reply-by``, nor the ``X-`` parameters.

The participants of every protocol (Request, Query, Contract Net, Propose,
Subscribe, the ``df`` and ``ams`` agents) send their replies to these agents.
The conversation therefore goes on with them: ``AGREE``, the result and the
notifications of a subscription reach them, and the sender receives nothing.
In a behaviour, ``protocols::sendReply()`` does this:

.. code-block:: cpp

   #include <gagent/protocols/Reply.hpp>

   ACLMessage r = msg.createReply(ACLMessage::Performative::INFORM);
   r.setSender(AgentIdentifier{"bob"});
   protocols::sendReply(this_agent, msg, r);   // to :reply-to, else to the sender

The Recruiting protocol relies on this field (:doc:`brokering`).

.. _acl-user-parameters:

User-defined parameters: ``:X-...``
-----------------------------------

The standard leaves to applications the parameters whose name starts with
``X-``. They are read, kept, and written back in the order of their names:

.. code-block:: cpp

   msg.setUserParameter("X-priority", "5");
   msg.setUserParameter("X-note", "handle \"quickly\"");
   // -> :X-note "handle \"quickly\""
   //    :X-priority 5

   if (auto p = msg.getUserParameter("X-priority")) std::cout << *p << "\n";
   for (const auto& [name, value] : msg.getUserParameters()) { /* ... */ }

When reading, the prefix is accepted in lower case (``:x-priority``), like the
other parameters; the kept name always starts with ``X-``.

The name is given in full, ``X-`` included, and is made of letters, digits,
``_``, ``-`` or ``.``; any other name throws ``std::invalid_argument``. The
value is a text: a word is written as is, anything else between quotes. An
empty value removes the parameter.

An unknown parameter that does not start with ``X-`` (``:priority 5``) is
still an error: ``ACLMessage::parse()`` returns ``std::nullopt``.

gAgent uses one itself: ``:X-gagent-msg-id``, the unique identifier of the
message, set when it is sent if absent and returned by
``ACLMessage::getMessageId()``. It links the send and the receive of one
message in the JSON log (:doc:`logging`). A message received without this
parameter is accepted.

.. _acl-reply-by:

Deadline: ``:reply-by`` as a FIPA date
--------------------------------------

The standard (SC00070) writes a date ``YYYYMMDD``, ``T``, ``HHMMSSmmm``, with
an optional final letter (``Z``: UTC): ``20261219T104000000Z``. With a leading
sign the date is relative: ``+00000000T000010000`` means "in ten seconds".

.. code-block:: cpp

   using namespace std::chrono;

   msg.setReplyByTime(system_clock::now() + seconds(30));
   // -> :reply-by 20261219T104030000Z

   if (auto deadline = msg.getReplyByTime()) {
       if (system_clock::now() > *deadline) { /* too late to reply */ }
   }

``setReplyByTime()`` writes an absolute date, in UTC, to the millisecond.
``getReplyByTime(now)`` returns the deadline when the field holds a FIPA date:
a relative date is counted from ``now`` (the system time by default; in a
simulation, pass the virtual time). An absolute date is read as UTC, whatever
its final letter. A relative date counts years of 365 days and months of 30
days.

``setReplyBy(text)`` still accepts any text (``2026-03-24T10:00:00.000Z``, for
instance): it is carried as is, and ``getReplyByTime()`` then returns
``std::nullopt``.

When ``:reply-by`` holds a FIPA date, the protocols enforce it where it is
safe: the initiator of Request and Request-When derives its first-reply
timeout from it, the participant of these two protocols drops a deferred or
kept request at that date (``handleExpired()``, ``request_expired`` trace,
``FAILURE`` reply with content ``(expired)``), and the Contract Net initiator derives the proposal deadline from it,
carried over to revised CFPs. On the participants of Contract Net, Propose
and Subscribe, a ``CFP``, ``PROPOSE`` or ``SUBSCRIBE`` that arrives after its
``:reply-by`` is ignored (its reply would no longer count;
``expired_on_arrival`` trace, with the sender and the conversation); a deferred
proposal of Propose, or a deferred task of Contract Net, is dropped at the
deadline (``handleExpired()``). Free text is not enforced.

Three rules to know:

- **A relative date is counted from the reception of the message**, by
  whoever reads it. The message does not carry its sending time: this is the
  only rule that can be applied. The sender counts it from the send: the two
  deadlines differ by the travel time.
- **An absolute date assumes the machines' clocks agree** (cluster mode); a
  relative date does not depend on them, and is therefore preferable between
  several machines.
- **In a simulation, the deadline follows the virtual clock**: a relative
  date is counted in simulated time, and an absolute date is read from epoch
  0 of the simulation (``19700101T000000500Z``: 500 ms after the start),
  like the timestamps of the traces.

What is written, what is read
-----------------------------

Every simple field (agent name, addresses, ``:language``, ``:encoding``,
``:ontology``, ``:protocol``, ``:conversation-id``, ``:reply-with``,
``:in-reply-to``, ``X-`` parameters) is written as a word if it reads back as
one, otherwise between quotes: a name with a space, a parenthesis, a quote,
or a reserved word such as ``inform`` or ``set``, no longer makes the message
unreadable. Only reserved words in exact lower case are quoted: ``Proxy`` or
``Set`` stay words, readable by an older version. Several receivers are written ``:receiver (set ...)``; a receiver
without a name is not written, and ``createReply()`` of a message without a
sender has no receiver.

When reading:

- keywords (performatives, field names, ``agent-identifier``, ``set``,
  ``sequence``) are recognised whatever their case; ``:x-name`` is read as
  ``:X-name``, and the kept name always starts with ``X-``;
- a reserved word is a value like any other where a value is expected,
  including in a content written without quotes;
- a word follows the standard: any character except blank, parenthesis and
  quote (``-5``, ``a=b``, ``été``, ``?x``); it starts with neither ``:`` nor
  ``#``;
- a string in a content written without quotes stays a string:
  ``:content (title "two words")`` yields ``(title "two words")``;
- ``:addresses`` and ``:resolvers`` of an ``agent-identifier`` are kept
  (``AgentIdentifier::addresses``, ``resolvers``) and written back;
- a NUL byte in a content does not cut the message;
- a message larger than ``ACLMessage::MAX_TEXT_SIZE`` (16 MiB), or with more
  than 512 nested parentheses, is refused; reading time is proportional to
  the size.

The maximum size is also checked when sending: a message that is too long
does not leave, ``send()`` returns false, and the ``acl_drop`` trace is
written with reason ``acl_too_large``.

``ACLMessage::parse(text, &error)`` gives the cause of a refusal. A received
message that cannot be read leaves the ``acl_parse_error`` trace (receiver,
size, cause).
