7 - The Request protocol
========================

The **Request** protocol is the simplest and most common FIPA protocol.
It models an everyday situation: an agent asks another to do something
and waits for its answer.

The logic of the protocol
-------------------------

Think of a customer placing an order with a supplier. The customer
states the request; the supplier can accept and deliver, refuse, or
report a problem. The Request protocol formalizes exactly this
scenario.

.. figure:: /figures/seq-request.svg
   :align: center

The most frequent case is **REQUEST -> INFORM**: the request succeeds
directly. The other cases handle more complex situations.

When to use AGREE?
~~~~~~~~~~~~~~~~~~

When processing takes time, the executor first sends an ``AGREE`` to
say "I got your request, I'm on it", then, once the work is done, sends
the ``INFORM`` with the result.

Without ``AGREE``, the requester would not know whether the executor
received the request or whether it was lost on the way.

The two roles
-------------

- **The initiator** (``RequestInitiator``) - the one who makes the
  request and handles the possible answers
- **The participant** (``RequestParticipant``) - the one who receives
  the requests, processes them and sends back an answer

The initiator - ``RequestInitiator``
------------------------------------

The initiator sends the request and waits for the answer. You only
implement the methods for the answers you care about.

**Constructor:**

.. code-block:: cpp

   RequestInitiator(ag, "my-name", "target-name", "content", "ontology", timeout_ms)
   //               |    |          |              |          |           |
   //               |    |          |              |          |           + maximum delay (ms)
   //               |    |          |              |          + optional
   //               |    |          |              + what you ask for
   //               |    |          + who you send the request to
   //               |    + your name
   //               + this (the agent)

**Methods to override:**

.. list-table::
   :widths: 35 15 50
   :header-rows: 1

   * - Method
     - Required
     - Called when...
   * - ``handleInform(msg)``
     - No
     - The request succeeded - ``msg`` contains the result
   * - ``handleRefuse(msg)``
     - No
     - The request was refused - ``msg`` contains the reason
   * - ``handleFailure(msg)``
     - No
     - The executor had accepted but failed
   * - ``handleAgree(msg)``
     - No
     - The executor accepted the request (result to come)
   * - ``handleTimeout()``
     - No
     - No answer within the allowed time
   * - ``prepareRequest(req)``
     - No
     - Just before sending: to complete the request, for example
       ``req.setLanguage("scheme")`` (the conversation-id does not change)

**Example - asking for a computation:**

.. code-block:: cpp

   #include <gagent/protocols/Request.hpp>
   using namespace gagent::protocols;

   class ComputeRequest : public RequestInitiator {
   public:
       ComputeRequest(Agent* ag)
           : RequestInitiator(
               ag,
               "alice",       // my name
               "calculator",  // who I ask
               "6 * 7",       // what I ask for
               "",            // ontology (empty here)
               5000           // wait 5 seconds max
             )
       {}

       void handleInform(const ACLMessage& msg) override {
           std::cout << "[Alice] Result: " << msg.getContent() << std::endl;
       }

       void handleRefuse(const ACLMessage& msg) override {
           std::cout << "[Alice] Refused: " << msg.getContent() << std::endl;
       }

       void handleTimeout() override {
           std::cout << "[Alice] No answer." << std::endl;
       }
   };

The participant - ``RequestParticipant``
----------------------------------------

The participant runs continuously, listens for incoming requests, and
calls ``handleRequest()`` for each one to build the answer.

You implement **a single method**: ``handleRequest()``. It receives the
request and must return a reply message - either ``INFORM`` with the
result, or ``REFUSE`` or ``FAILURE`` as appropriate.

.. code-block:: cpp

   class ComputeService : public RequestParticipant {
   public:
       ComputeService(Agent* ag)
           : RequestParticipant(ag, "calculator")
       {}

       ACLMessage handleRequest(const ACLMessage& req) override {
           std::string request = req.getContent();  // e.g. "6 * 7"

           // Process the request
           int result = 42;  // your logic here

           // Return the result
           ACLMessage reply = req.createReply(ACLMessage::Performative::INFORM);
           reply.setSender(AgentIdentifier{"calculator"});
           reply.setContent(std::to_string(result));
           return reply;
       }
   };

To refuse a request:

.. code-block:: cpp

   ACLMessage handleRequest(const ACLMessage& req) override {
       if (/* refusal condition */) {
           ACLMessage refusal = req.createReply(ACLMessage::Performative::REFUSE);
           refusal.setSender(AgentIdentifier{"calculator"});
           refusal.setContent("unsupported operation");
           return refusal;
       }
       // otherwise process normally...
   }

The AGREE case - long processing
--------------------------------

When processing takes time, the participant can send an ``AGREE``
immediately to confirm receipt, then send the ``INFORM`` once the work
is done (FIPA SC00026H §3.4).

Just override **two methods** in ``RequestParticipant``:

- ``prepareAgree()`` - return ``true`` to send the ``AGREE`` automatically
- ``handleRequest()`` - your processing (the ``AGREE`` has already gone)

``handleRequest()`` runs on the agent thread. Processing that waits or
computes for a long time would block the agent's other behaviours: so this
participant is added with ``addThreadedBehaviour()``, which gives it its
own thread.

.. code-block:: cpp

   class SlowService : public RequestParticipant {
   public:
       SlowService(Agent* ag)
           : RequestParticipant(ag, "slow-service") {}

       // Return true -> AGREE sent automatically before handleRequest()
       bool prepareAgree(const ACLMessage& /*req*/) override {
           return true;
       }

       ACLMessage handleRequest(const ACLMessage& req) override {
           // The requester has already received AGREE - we can take our time
           std::this_thread::sleep_for(std::chrono::seconds(3));

           ACLMessage rep = req.createReply(ACLMessage::Performative::INFORM);
           rep.setSender(AgentIdentifier{"slow-service"});
           rep.setContent("processing finished");
           return rep;
       }
   };

   class SlowServiceAgent : public Agent {
   public:
       void setup() override {
           // its own thread: the wait does not block the other behaviours
           addThreadedBehaviour(new SlowService(this));
       }
   };

On the requester side, ``handleAgree()`` is called as soon as the
``AGREE`` is received:

.. code-block:: cpp

   class MyClient : public RequestInitiator {
   public:
       MyClient(Agent* ag)
           : RequestInitiator(ag, "client", "slow-service", "long-task", "", 30000) {}

       void handleAgree(const ACLMessage&) override {
           std::cout << "[Client] The service accepted, result in progress...\n";
       }

       void handleInform(const ACLMessage& msg) override {
           std::cout << "[Client] Result: " << msg.getContent() << "\n";
       }
   };

The full flow is then:

.. figure:: /figures/seq-request-agree.svg
   :align: center

.. note::

   If ``prepareAgree()`` is not overridden (or returns ``false``), the
   default behaviour is a **direct REQUEST -> INFORM** - no ``AGREE`` is
   sent. This is the most frequent case for fast processing.

Complete example
----------------

.. code-block:: cpp

   #include <gagent/core/Agent.hpp>
   #include <gagent/core/Behaviour.hpp>
   #include <gagent/core/AgentCore.hpp>
   #include <gagent/protocols/Request.hpp>
   #include <iostream>

   using namespace gagent;
   using namespace gagent::protocols;
   using namespace gagent::messaging;

   // -- The service: answers computation requests ----------------------------

   class ComputeService : public RequestParticipant {
   public:
       ComputeService(Agent* ag) : RequestParticipant(ag, "calculator") {}

       ACLMessage handleRequest(const ACLMessage& req) override {
           std::cout << "[Calculator] Request received: "
                     << req.getContent() << std::endl;

           ACLMessage rep = req.createReply(ACLMessage::Performative::INFORM);
           rep.setSender(AgentIdentifier{"calculator"});
           rep.setContent("42");
           return rep;
       }
   };

   class CalculatorAgent : public Agent {
   public:
       void setup() override {
           addBehaviour(new ComputeService(this));
       }
   };

   // -- The client: sends a request and handles the answer -------------------

   class ComputeRequest : public RequestInitiator {
   public:
       ComputeRequest(Agent* ag)
           : RequestInitiator(ag, "alice", "calculator", "6 * 7", "", 5000) {}

       void handleInform(const ACLMessage& msg) override {
           std::cout << "[Alice] Result: " << msg.getContent() << std::endl;
       }

       void handleRefuse(const ACLMessage& msg) override {
           std::cout << "[Alice] Refused: " << msg.getContent() << std::endl;
       }

       void handleTimeout() override {
           std::cout << "[Alice] No answer in time." << std::endl;
       }
   };

   class AliceAgent : public Agent {
   public:
       void setup() override {
           addBehaviour(new ComputeRequest(this));
       }
   };

   // -- main -----------------------------------------------------------------

   int main() {
       AgentCore::initAgentSystem();

       CalculatorAgent calculator;
       AliceAgent      alice;

       calculator.init();
       alice.init();

       AgentCore::syncAgentSystem();  // waits until all agents have finished
       return 0;
   }

Output:

.. code-block:: text

   [Calculator] Request received: 6 * 7
   [Alice] Result: 42

Summary
-------

.. list-table::
   :widths: 30 70
   :header-rows: 1

   * - Item
     - Role
   * - ``RequestInitiator``
     - Sends the request, handles every possible answer through callbacks
   * - ``RequestParticipant``
     - Listens for requests continuously, returns an answer through ``handleRequest()``
   * - ``handleRequest()``
     - Only required method on the participant side - return INFORM, REFUSE or FAILURE
   * - ``handleInform()``
     - Initiator side - the request succeeded
   * - ``handleRefuse()``
     - Initiator side - the request was refused
   * - ``handleTimeout()``
     - Initiator side - no answer in time
   * - ``prepareAgree()``
     - Participant side - return ``true`` to send ``AGREE`` before processing
