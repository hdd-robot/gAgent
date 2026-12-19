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
       carried, not enforced by the protocols. See :ref:`below <acl-reply-by>`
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

The name is given in full, ``X-`` included, and is made of letters, digits,
``_``, ``-`` or ``.``; any other name throws ``std::invalid_argument``. The
value is a text: a word is written as is, anything else between quotes. An
empty value removes the parameter.

An unknown parameter that does not start with ``X-`` (``:priority 5``) is
still an error: ``ACLMessage::parse()`` returns ``std::nullopt``.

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

The protocols do not enforce the deadline by themselves: it is up to the
agent that receives the message to take it into account.
