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
risk of corruption. The mutex is held for the whole ZeroMQ send.
