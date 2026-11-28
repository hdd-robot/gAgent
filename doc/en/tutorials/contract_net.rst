8 - Contract Net
================

The **Contract Net** protocol is the protocol for **negotiation and task
allocation** between agents. It answers a very concrete question: *I
have something to get done - who can do it, and which one will I
choose?*

The logic of Contract Net
-------------------------

Imagine a project manager with an urgent task to delegate. They will not
pick a contractor at random - they will issue a call for tenders,
compare the answers, and keep the best proposal.

This is exactly how Contract Net works:

1. A **coordinator** agent issues a call for proposals (``CFP``)
2. Several **candidate** agents receive the call and decide to propose
   (``PROPOSE``) or refuse (``REFUSE``)
3. The coordinator compares all proposals and **selects** the winner(s)
4. It sends an ``ACCEPT_PROPOSAL`` to the winner(s) and a
   ``REJECT_PROPOSAL`` to the others
5. The winner(s) **execute the task** and send back the result
   (``INFORM``) or report a failure (``FAILURE``)

The full sequence
-----------------

.. figure:: /figures/seq-contract-net.svg
   :align: center

Special cases
~~~~~~~~~~~~~

**All candidates refuse** - nobody is available. The coordinator
selects nobody and sends no ACCEPT. The negotiation ends without a
result.

.. figure:: /figures/seq-contract-net-refuse.svg
   :align: center

**The winner fails during execution** - it had promised but could not
deliver.

.. figure:: /figures/seq-contract-net-failure.svg
   :align: center

**Several winners** - the coordinator can accept several proposals at
once if the task can be split.

The two roles
-------------

The protocol always involves two types of agents:

- **The initiator** (``ContractNetInitiator``) - the one who issues the
  call for tenders and chooses
- **The participant** (``ContractNetParticipant``) - the one who answers
  the call and executes if selected

Each role is a behaviour to add in ``setup()``.

The initiator - ``ContractNetInitiator``
----------------------------------------

The initiator handles all the mechanics of the protocol automatically.
You only implement two things:

**1. ``selectProposals()``** - the selection logic

This is where you decide whom to keep among all the proposals received.
You get the list of ``PROPOSE`` messages and you return the names of the
selected agents.

**2. ``handleInform()``** - handling the result

Called when the winner has finished its task and sends its result.

.. code-block:: cpp

   #include <gagent/protocols/ContractNet.hpp>
   using namespace gagent::protocols;
   using namespace gagent::messaging;

   class DeliveryCoordinator : public ContractNetInitiator {
   public:
       DeliveryCoordinator(Agent* ag, std::vector<AgentIdentifier> candidates)
           : ContractNetInitiator(
               ag,
               "coordinator",           // my name
               prepareCFP(),            // the CFP message
               candidates,              // whom to send it to
               5000,                    // wait for offers 5 seconds max
               10000                    // wait for the result 10 seconds max
             )
       {}

       // Choose the cheapest among the proposals
       std::vector<std::string> selectProposals(
               const std::vector<ACLMessage>& proposals) override
       {
           if (proposals.empty()) {
               std::cout << "No proposal received." << std::endl;
               return {};
           }

           // Find the proposal with the lowest price
           const ACLMessage* best = &proposals[0];
           for (const auto& prop : proposals) {
               int price = std::stoi(prop.getContent());
               if (price < std::stoi(best->getContent()))
                   best = &prop;
           }

           std::cout << "Winner: " << best->getSender().name
                     << " for " << best->getContent() << " euros" << std::endl;
           return { best->getSender().name };
       }

       // Handle the result of the delivery
       void handleInform(const ACLMessage& msg) override {
           std::cout << "Result: " << msg.getContent() << std::endl;
       }

       // Optional: handle refusals
       void handleRefuse(const ACLMessage& msg) override {
           std::cout << msg.getSender().name << " is unavailable." << std::endl;
       }

   private:
       static ACLMessage prepareCFP() {
           ACLMessage cfp(ACLMessage::Performative::CFP);
           cfp.setContent("delivery Paris->Lyon, 500kg");
           return cfp;
       }
   };

   class CoordinatorAgent : public Agent {
       std::vector<AgentIdentifier> candidates_;
   public:
       CoordinatorAgent(std::vector<AgentIdentifier> c)
           : candidates_(std::move(c)) {}

       void setup() override {
           addBehaviour(new DeliveryCoordinator(this, candidates_));
       }
   };

The participant - ``ContractNetParticipant``
--------------------------------------------

The participant waits for a CFP, decides whether to propose or refuse,
and if selected, executes the task. You implement two methods:

**1. ``prepareProposal()``** - deciding to propose or refuse

You get the CFP and you return either a ``PROPOSE`` message with your
offer, or a ``REFUSE`` message with the reason.

**2. ``executeTask()``** - executing the task if selected

Called only if your PROPOSE was accepted. You do the work and you
return an ``INFORM`` with the result, or a ``FAILURE`` if something went
wrong.

.. code-block:: cpp

   class CarrierBehaviour : public ContractNetParticipant {
       std::string name_;
       int         price_;
       bool        available_;
   public:
       CarrierBehaviour(Agent* ag, std::string name, int price, bool available)
           : ContractNetParticipant(ag, name)
           , name_(name), price_(price), available_(available)
       {}

       ACLMessage prepareProposal(const ACLMessage& cfp) override {
           if (!available_) {
               // I can't - I refuse
               ACLMessage refusal(ACLMessage::Performative::REFUSE);
               refusal.setContent("vehicle unavailable");
               return refusal;
           }

           // I can - I propose my price
           ACLMessage proposal(ACLMessage::Performative::PROPOSE);
           proposal.setContent(std::to_string(price_));
           return proposal;
       }

       ACLMessage executeTask(const ACLMessage& accept) override {
           std::cout << name_ << ": delivery in progress..." << std::endl;
           // ... delivery (a long computation would go through runAsync()) ...

           ACLMessage result(ACLMessage::Performative::INFORM);
           result.setContent("delivery done");
           return result;
       }
   };

   class CarrierAgent : public Agent {
       std::string name_;
       int         price_;
       bool        available_;
   public:
       CarrierAgent(std::string name, int price, bool available)
           : name_(name), price_(price), available_(available) {}

       void setup() override {
           addBehaviour(new CarrierBehaviour(this, name_, price_, available_));
       }
   };

Putting it all together in ``main()``
-------------------------------------

.. code-block:: cpp

   int main() {
       AgentCore::initAgentSystem();

       // The three candidates
       CarrierAgent a("carrier-a", 120, true);
       CarrierAgent b("carrier-b",  95, true);
       CarrierAgent c("carrier-c",   0, false);  // unavailable

       // The coordinator knows the names of the candidates
       std::vector<AgentIdentifier> candidates = {
           {"carrier-a"},
           {"carrier-b"},
           {"carrier-c"}
       };
       CoordinatorAgent coordinator(candidates);

       // Start-up - the order does not matter
       a.init();
       b.init();
       c.init();
       coordinator.init();

       // Wait until all agents have finished
       AgentCore::syncAgentSystem();

       return 0;
   }

Expected output:

.. code-block:: text

   carrier-c is unavailable.
   Winner: carrier-b for 95 euros
   carrier-b: delivery in progress...
   Result: delivery done

Timeouts
--------

The coordinator waits for proposals for a configurable delay. If a
candidate does not answer in time, it is simply ignored - the selection
is made with the proposals received.

.. code-block:: cpp

   ContractNetInitiator(
       ag,
       "coordinator",
       cfp,
       candidates,
       5000,    // wait for proposals 5 seconds max
       10000    // wait for the result 10 seconds max
   )

Likewise, the participant waits for the CFP for a given delay. If no
CFP arrives, it ends on its own.

.. code-block:: cpp

   ContractNetParticipant(
       ag,
       "carrier-a",
       8000    // wait for a CFP 8 seconds max
   )

.. tip::

   Set the participants' timeout longer than the initiator's proposal
   timeout. This leaves the initiator time to send the CFP before the
   participants shut down.

Method summary
--------------

**Initiator** (``ContractNetInitiator``):

.. list-table::
   :widths: 35 15 50
   :header-rows: 1

   * - Method
     - Required
     - Role
   * - ``selectProposals(proposals)``
     - Yes
     - Choose the winners among the PROPOSE messages received
   * - ``handleInform(msg)``
     - No
     - Handle the result of the task (INFORM)
   * - ``handleFailure(msg)``
     - No
     - Handle an execution failure (FAILURE)
   * - ``handleRefuse(msg)``
     - No
     - Be notified of refusals (REFUSE)

**Participant** (``ContractNetParticipant``):

.. list-table::
   :widths: 35 15 50
   :header-rows: 1

   * - Method
     - Required
     - Role
   * - ``prepareProposal(cfp)``
     - Yes
     - Return a PROPOSE or a REFUSE in answer to the CFP
   * - ``executeTask(accept)``
     - Yes
     - Execute the task and return an INFORM or a FAILURE
