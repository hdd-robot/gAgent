5 - Sending and receiving a message
===================================

This tutorial presents the fundamental building blocks of communication
between agents: how to create a message, send it to another agent, and
receive it. Everything else - protocols, negotiation, subscriptions -
relies on these three operations.

Required includes
-----------------

.. code-block:: cpp

   #include <gagent/messaging/ACLMessage.hpp>
   #include <gagent/messaging/AgentIdentifier.hpp>
   #include <gagent/messaging/AclMQ.hpp>

   using namespace gagent;
   using namespace gagent::messaging;

Creating a message
------------------

A FIPA ACL message is built by giving its **performative**, then filling
in its fields one by one.

.. code-block:: cpp

   // 1. Create the message with its performative
   ACLMessage msg(ACLMessage::Performative::INFORM);

   // 2. Say who sends and who receives
   msg.setSender  (AgentIdentifier{"alice"});
   msg.addReceiver(AgentIdentifier{"bob"});

   // 3. Set the content
   msg.setContent("the temperature is 23°C");

   // Optional fields - useful to organize exchanges
   msg.setConversationId("conv-001");   // links the messages of one exchange
   msg.setOntology("weather");          // shared vocabulary
   msg.setLanguage("fipa-sl");          // content language

Only the performative and the content are really necessary for a simple
exchange. The other fields become useful as soon as several
conversations take place at the same time.

Preparing reception before sending
----------------------------------

Before it can receive messages, the agent must **open its inbox**. This
is done with ``acl_bind()`` in ``onStart()``.

.. code-block:: cpp

   void onStart() override {
       acl_bind("alice");   // opens the inbox of agent "alice"
   }

.. warning::

   Always call ``acl_bind()`` in ``onStart()``, **before** the first
   ``acl_receive()``. If the other agent sends a message before the inbox
   is open, the message is lost.

Sending a message
-----------------

``acl_send()`` sends a message to an agent identified by its name.

.. code-block:: cpp

   acl_send("bob", msg);

That's all. Whether bob is on the same machine or on a remote one, the
syntax is the same. The framework takes care of the transport.

``acl_send()`` returns ``true`` if the send succeeded, ``false``
otherwise (agent does not exist, network unavailable...).

.. code-block:: cpp

   if (!acl_send("bob", msg)) {
       std::cout << "Send failed." << std::endl;
   }

Receiving a message
-------------------

``acl_receive()`` waits for a message to arrive in the agent's inbox. It
takes two parameters: the agent name and a **timeout** in milliseconds.

.. code-block:: cpp

   auto opt = acl_receive("alice", 5000);   // waits up to 5 seconds

   if (!opt) {
       // No message received within the allowed time
       std::cout << "Timeout - no message." << std::endl;
       return;
   }

   // A message has arrived
   const ACLMessage& msg = *opt;
   std::cout << "Received from " << msg.getSender().name << std::endl;
   std::cout << "Content: " << msg.getContent() << std::endl;

``acl_receive()`` returns a ``std::optional<ACLMessage>``:

- **A message** if something arrived before the timeout
- **Empty** (``nullopt``) if the delay expired without a message

Several behaviours on the same queue
------------------------------------

An agent can host several protocols under the **same name** (for
example ``RequestParticipant`` + ``ContractNetParticipant`` +
``SubscribeParticipant`` on ``bob``) without losing any message.

The ``bob`` queue has a **mailbox** (``Agent::mailbox("bob")``), read by
a single thread: the ZeroMQ reader of the agent process. Each message is
routed to the behaviour that claims it:

1. by **conversation-id** (the initiator of a protocol claims its
   conversation before sending its first request);
2. otherwise by **protocol** (``fipa-request``, ``fipa-contract-net``,
   ``fipa-subscribe``);
3. otherwise by another criterion (performative, sender);
4. otherwise it waits in the **default queue**.

Nothing is thrown away: a message that arrived before a behaviour
claimed it goes to that behaviour as soon as it sets its rule, and the
remaining messages of a finished behaviour are routed again. Messages
that stay in the default queue are traced (``acl_unclaimed`` in the JSON
log).

In a behaviour, you claim, then read without waiting:

.. code-block:: cpp

   class MyServer : public Behaviour {
   public:
       explicit MyServer(Agent* ag) : Behaviour(ag) { listen("bob"); }

       void onStart() override {
           claim(MessageTemplate::forProtocol("my-protocol"));
       }
       void action() override {
           if (auto m = receive()) { process(*m); return; }
           block();   // nothing for me: wait for the next message
       }
       bool done() override { return false; }
   };

.. note::

   ``acl_receive("bob", ...)`` can still be used in an agent: it reads
   the default queue of the mailbox (messages claimed by no behaviour),
   with a blocking wait. Such a behaviour blocks the agent thread while
   it waits; if it lives next to other behaviours, wrap it in a
   ``ThreadedBehaviour`` (see :doc:`behaviours`).

Reading the content of a received message
-----------------------------------------

.. code-block:: cpp

   const ACLMessage& msg = *opt;

   // Who sent this message?
   std::string sender = msg.getSender().name;

   // What is the performative?
   auto perf = msg.getPerformative();
   if (perf == ACLMessage::Performative::INFORM) { /* ... */ }
   if (perf == ACLMessage::Performative::REQUEST) { /* ... */ }

   // What is the content?
   std::string content = msg.getContent();

   // Which conversation does this message belong to?
   std::string conv = msg.getConversationId();

Replying to a message
---------------------

The ``createReply()`` method automatically creates a reply that reuses
the fields of the conversation (``conversation-id``, ``in-reply-to``,
receiver swapped). It is the recommended way to reply, rather than
building a new message by hand.

.. code-block:: cpp

   auto opt = acl_receive("bob", 5000);
   if (!opt) return;

   const ACLMessage& request = *opt;

   // Create an INFORM reply
   ACLMessage reply = request.createReply(ACLMessage::Performative::INFORM);
   reply.setSender (AgentIdentifier{"bob"});
   reply.setContent("here is my answer");

   // Send the reply to the original sender
   acl_send(request.getSender().name, reply);

Complete example - two agents talking
-------------------------------------

Here is a minimal example: Alice sends a message to Bob, Bob answers,
Alice prints the answer. In a behaviour, you do not block on
``acl_receive()``: you read with ``receive()``, and if there is nothing,
you give control back with ``block()`` (woken up when a message
arrives).

.. code-block:: cpp

   #include <gagent/core/Agent.hpp>
   #include <gagent/core/Behaviour.hpp>
   #include <gagent/core/AgentCore.hpp>
   #include <gagent/messaging/ACLMessage.hpp>
   #include <gagent/messaging/AgentIdentifier.hpp>
   #include <iostream>

   using namespace gagent;
   using namespace gagent::messaging;

   // -- Bob: receives a question and answers ---------------------------------

   class BobBehaviour : public Behaviour {
   public:
       explicit BobBehaviour(Agent* ag) : Behaviour(ag) { listen("bob"); }

       void onStart() override {
           claim(MessageTemplate::any());   // opens the "bob" inbox
       }

       void action() override {
           auto question = receive();        // never blocks
           if (!question) { block(); return; }   // nothing: wait for the next message

           std::cout << "[Bob] Received from " << question->getSender().name
                     << ": " << question->getContent() << std::endl;

           ACLMessage reply = question->createReply(ACLMessage::Performative::INFORM);
           reply.setSender (AgentIdentifier{"bob"});
           reply.setContent("42");
           send(reply);
       }

       bool done() override { return false; }   // runs continuously
   };

   class BobAgent : public Agent {
   public:
       void setup() override {
           addBehaviour(new BobBehaviour(this));
       }
   };

   // -- Alice: sends a question and waits for the answer ---------------------

   class AliceBehaviour : public Behaviour {
       bool finished_ = false;
       time::TimePoint deadline_;
   public:
       explicit AliceBehaviour(Agent* ag) : Behaviour(ag) { listen("alice"); }

       void onStart() override {
           claim(MessageTemplate::any());

           // Send the question
           ACLMessage question(ACLMessage::Performative::REQUEST);
           question.setSender  (AgentIdentifier{"alice"});
           question.addReceiver(AgentIdentifier{"bob"});
           question.setContent ("what is the answer to everything?");
           question.setConversationId("conv-001");
           send(question);

           deadline_ = now() + std::chrono::seconds(5);   // 5 seconds at most
       }

       void action() override {
           if (auto rep = receive()) {
               std::cout << "[Alice] Answer from " << rep->getSender().name
                         << ": " << rep->getContent() << std::endl;
               finished_ = true;
           } else if (now() >= deadline_) {
               std::cout << "[Alice] No answer." << std::endl;
               finished_ = true;
           } else {
               blockUntil(deadline_);          // woken by a message or at the deadline
           }
       }

       bool done() override { return finished_; }
   };

   class AliceAgent : public Agent {
   public:
       void setup() override {
           addBehaviour(new AliceBehaviour(this));
       }
   };

   // -- main -----------------------------------------------------------------

   int main() {
       AgentCore::initAgentSystem();

       BobAgent   bob;
       AliceAgent alice;

       bob.init();
       alice.init();

       AgentCore::syncAgentSystem();  // waits until all agents have finished
       return 0;
   }

Output:

.. code-block:: text

   [Bob] Received from alice: what is the answer to everything?
   [Alice] Answer from bob: 42

Function summary
----------------

.. list-table::
   :widths: 35 65
   :header-rows: 1

   * - Function
     - Role
   * - ``acl_bind("name")``
     - Opens the inbox - call it in ``onStart()``
   * - ``acl_send("receiver", msg)``
     - Sends a message to an agent
   * - ``acl_receive("name", timeout_ms)``
     - Waits for a message, returns empty on timeout
   * - ``msg.createReply(performative)``
     - Creates a reply that reuses the conversation fields
   * - ``listen()``, ``claim()``, ``receive()``, ``block()``
     - In a behaviour: receive without blocking the agent thread
       (complete example above)
