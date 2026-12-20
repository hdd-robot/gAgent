Messaging between agents
========================

Communication architecture
--------------------------

Each agent exposes a **ZeroMQ PULL socket** bound to an IPC endpoint:

.. list-table::
   :widths: 30 70
   :header-rows: 1

   * - Endpoint
     - Use
   * - ``ipc:///tmp/acl_<name>``
     - Application FIPA ACL messages (default local transport)
   * - ``GAGENT_ENDPOINT_<NAME>=tcp://host:port``
     - Override for multi-machine deployment

Messages are sent through persistent PUSH sockets (``PushCache``), one
per destination, reused between calls to avoid the cost of reconnecting.

.. note::

   The internal control channel of each agent (life-cycle signals) still
   uses a **POSIX MQ queue** ``/{8-char-id}``. Only application FIPA ACL
   messaging goes through ZeroMQ.

Messaging helpers
-----------------

Low-level messaging functions:

.. note::

   These low-level functions wait with a blocking call (``acl_receive``
   with a timeout). They are meant for use outside an agent (tools, tests) or
   in a ``ThreadedBehaviour``. In an ordinary behaviour, use ``listen()``,
   ``receive()`` and ``block()``, which do not block the agent thread: see the
   example below and :doc:`migration`.

.. code-block:: cpp

   #include <gagent/messaging/AclMQ.hpp>
   using namespace gagent::messaging;

   // Pre-bind the PULL socket in onStart() before sending
   void onStart() override {
       acl_bind("myagent");
   }

   // Send an ACLMessage to agent "bob"
   acl_send("bob", msg);

   // Wait for a message on our own queue (5 s timeout)
   auto opt = acl_receive("myagent", 5000);
   if (opt) {
       const ACLMessage& m = *opt;
       // processing...
   }

.. warning::

   Always call ``acl_bind(name)`` in ``onStart()`` **before** any
   ``acl_receive()``. This guarantees that the PULL socket is bound before
   the other agent tries to connect to it.

Complete example: REQUEST <-> INFORM
------------------------------------

See ``tests/two_agents_acl.cpp`` for a working example.

Alice sends 3 requests to Bob, who answers each time:

.. code-block:: text

   [Alice -> Bob] REQUEST : "cycle 1"
   [Bob -> Alice] INFORM  : "ok:1"
   [Alice -> Bob] REQUEST : "cycle 2"
   [Bob -> Alice] INFORM  : "ok:2"
   [Alice -> Bob] REQUEST : "cycle 3"
   [Bob -> Alice] INFORM  : "ok:3"

General pattern of a communicating agent
----------------------------------------

.. code-block:: cpp

   class ReceiverBehaviour : public Behaviour {
       int count_ = 0;
   public:
       explicit ReceiverBehaviour(Agent* ag) : Behaviour(ag) {
           listen("receiver");                    // reception queue
       }

       void onStart() override {
           claim(MessageTemplate::any());         // every message of the queue
       }

       void action() override {
           auto msg = receive();                  // never blocks
           if (!msg) { block(); return; }         // nothing: wait for the next message

           ACLMessage reply = msg->createReply(ACLMessage::Performative::INFORM);
           reply.setSender (AgentIdentifier{"receiver"});
           reply.setContent("my answer");
           send(reply);                           // to the sender
           ++count_;
       }

       bool done() override { return count_ >= 5; }
   };

   class SenderBehaviour : public Behaviour {
       int  count_   = 0;
       bool waiting_ = false;
       time::TimePoint deadline_;
   public:
       explicit SenderBehaviour(Agent* ag) : Behaviour(ag) { listen("sender"); }

       void onStart() override { claim(MessageTemplate::any()); }

       void action() override {
           if (waiting_) {
               auto rep = receive();
               if (!rep && now() < deadline_) {   // no answer yet
                   blockUntil(deadline_);
                   return;
               }
               waiting_ = false;                  // answer received, or timeout
               ++count_;
           }
           if (count_ >= 5) return;

           ACLMessage req(ACLMessage::Performative::REQUEST);
           req.setSender  (AgentIdentifier{"sender"});
           req.addReceiver(AgentIdentifier{"receiver"});
           req.setContent ("my request");
           req.setConversationId("conv-" + std::to_string(count_));
           send(req);
           waiting_  = true;
           deadline_ = now() + std::chrono::seconds(5);   // 5 s at most
           blockUntil(deadline_);
       }

       bool done() override { return count_ >= 5; }
   };

Multi-machine deployment
------------------------

By default the transport is IPC (local). To connect agents on different
machines, set the environment variable before starting the receiving
agent:

.. code-block:: bash

   # Machine B - agent "bob" listens on TCP
   GAGENT_ENDPOINT_BOB=tcp://0.0.0.0:5555 ./my_app

   # Machine A - alice sends to bob on machine B
   GAGENT_ENDPOINT_BOB=tcp://192.168.1.42:5555 ./my_app_alice

.. note::

   The name in the environment variable is in **upper case**:
   ``GAGENT_ENDPOINT_<NAME_IN_UPPER_CASE>``.

Thread safety
-------------

``PushCache`` is thread-safe: several behaviours of the same agent can
call ``acl_send()`` to the same destination at the same time without
risk of corruption. Each receiver has its own lock: a send to one agent does
not hold back the sends to the others.

Absent or slow receiver
-----------------------

When the send queue of a receiver is full (dead agent, or one that no longer
reads), ``acl_send()`` waits once, two seconds at most. After that, as long as the
queue does not drain, every message to that receiver is dropped without
waiting: ``acl_send()`` returns false and writes the ``acl_drop`` trace,
reason ``send-queue-full``. A message larger than 16 MiB does not leave
either (reason ``acl_too_large``). A send that fails for another reason
leaves the ``acl_drop`` trace, reason ``not-sent``. Each refused send writes
one line only, which names the message (``msg`` field). In a cluster, if the AMS gives a new
address for that name, the socket is rebuilt; if the AMS does not answer,
the socket and the messages it has queued are kept. The protocols do not
leave a refused send without consequence: see "Refused send" in
:doc:`protocols`. A message sent to an agent that has not
started yet is still kept and delivered when it arrives, within the queue
limit.

Messages nobody claims
----------------------

A message no behaviour claims waits in the default queue of the mailbox. This
queue is bounded: **1000 messages** by default; beyond that, the oldest is
dropped, with the ``acl_drop`` trace, reason ``unclaimed-limit``. Messages
claimed by a behaviour are never dropped. There is no age limit.

A dropped message is not lost silently. ``Agent::droppedMessages()`` returns
the number of messages dropped since the start, over all the mailboxes of the
agent. ``Agent::setDroppedHandler(f)`` installs a function called for each
dropped message, with the mailbox name and the message:

.. code-block:: cpp

   setDroppedHandler([](const std::string& box, const ACLMessage& m) {
       std::cerr << box << ": message dropped, from " << m.getSender().name << "\n";
   });

This function runs on the agent's behaviours thread, between two
``action()`` calls, like the other callbacks: it can read and change the
agent's state without a lock. The thread that delivers the messages only
records the dropped message; the callback follows at the agent's next step,
in the order of the drops. ``droppedMessages()`` can be read at any time,
from any thread. After the agent has stopped, a dropped message is no longer
reported, but it is still counted.

``Mailbox::setDropHandler()``, for a mailbox used without an agent, is still
called by the delivering thread: its function must be short and thread-safe.

The limit is set, by order of priority:

1. ``Agent::setUnclaimedLimit(n)`` in the agent's code;
2. the ``unclaimed_limit`` key of the platform configuration file (see
   :doc:`platform`);
3. otherwise 1000.

A zero, negative or unreadable value is ignored, with a trace; there is no
"unlimited" value.

``MessageTemplate::conversation("")`` claims nothing (a conversation without
an identifier cannot be claimed). ``MessageTemplate::conversationReplies(id,
openers)`` claims the replies of a conversation, without the acts that open
it nor ``CANCEL``: this is what the initiators use, so that an agent can
address itself.
