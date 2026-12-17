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
     - Deadline for the reply (``setReplyBy()``), for example
       ``2026-03-24T10:00:00.000Z``; carried, not enforced by the protocols
   * - ``:encoding``
     - Content encoding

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
