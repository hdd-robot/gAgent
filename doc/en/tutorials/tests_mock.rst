Testing your agents with MockTransport
======================================

The usual tests of gAgent agents start real processes, open ZeroMQ
sockets and wait for network messages. This takes several seconds and
can fail for reasons outside the code (port in use, network timing,
etc.).

``MockTransport`` solves this problem: it is an **in-memory** transport
that lets you test FIPA protocols without any network infrastructure,
without ``fork()``, in a few milliseconds.

Principle
---------

.. code-block:: text

   Normal test (ZMQ)                  Test with MockTransport
   -------------------------          -------------------------
   fork() x 2 processes               A single process
   ZeroMQ sockets                     In-memory queues (MockBus)
   Waiting for network timing         Deterministic, instantaneous
   ~1-16 seconds per test             < 1 millisecond per test

The mechanism is simple: ``MockBus`` is a mailbox shared by all the
agents of the test. When Alice sends to Bob, the message lands in Bob's
queue immediately. Bob can read it on the next call to ``receive()``.

Components
----------

.. code-block:: cpp

   #include <gagent/messaging/MockTransport.hpp>
   using namespace gagent::messaging;

   // The shared bus - a single instance per test
   auto bus = std::make_shared<MockBus>();

   // One transport per agent, all plugged into the same bus
   auto transport_alice = std::make_shared<MockTransport>(bus);
   auto transport_bob   = std::make_shared<MockTransport>(bus);

``MockBus`` also exposes a helper method for assertions:

.. code-block:: cpp

   // How many messages are waiting for Bob?
   int n = bus->pending("bob");

The test agent: ``StubAgent``
-----------------------------

Normal agents start with ``init()``, which calls ``fork()``. For tests,
create a minimal agent without fork:

.. code-block:: cpp

   // To declare in your test file
   class StubAgent : public Agent {
   public:
       explicit StubAgent(std::shared_ptr<ITransport> t) {
           setTransport(std::move(t));
       }
       void setup() override {}  // no automatic behaviours
   };

Driving the state machines by hand
----------------------------------

Without threads or an event loop, you call ``onStart()`` and
``action()`` yourself, in the order you want. Each call to ``action()``
moves the state machine one step forward.

.. code-block:: cpp

   // Create the test agents
   StubAgent alice(std::make_shared<MockTransport>(bus));
   StubAgent bob  (std::make_shared<MockTransport>(bus));

   // Instantiate the behaviours directly
   MyRequester req(&alice, ...);
   MyServer    srv(&bob,   ...);

   // Initialize (equivalent of onStart() called by the framework)
   req.onStart();
   srv.onStart();

   // Drive step by step
   req.action();   // Alice sends REQUEST
   srv.action();   // Bob receives REQUEST, sends INFORM
   req.action();   // Alice receives INFORM -> handleInform()

   // Check the result
   assert(req.done());

Example 1 - Request protocol
----------------------------

Full test of the REQUEST -> INFORM flow:

.. code-block:: cpp

   #include <gagent/messaging/MockTransport.hpp>
   #include <gagent/protocols/Request.hpp>
   #include <cassert>
   using namespace gagent::messaging;
   using namespace gagent::protocols;

   class StubAgent : public Agent {
   public:
       explicit StubAgent(std::shared_ptr<ITransport> t) { setTransport(std::move(t)); }
       void setup() override {}
   };

   int main() {
       auto bus = std::make_shared<MockBus>();
       StubAgent alice(std::make_shared<MockTransport>(bus));
       StubAgent bob  (std::make_shared<MockTransport>(bus));

       bool inform_received = false;

       // Define the behaviours
       struct Client : RequestInitiator {
           bool& flag_;
           Client(Agent* ag, bool& f)
               : RequestInitiator(ag, "alice", "bob", "6*7", "math", 500)
               , flag_(f) {}
           void handleInform(const ACLMessage& msg) override {
               std::cout << "Result: " << msg.getContent() << "\n";
               flag_ = true;
           }
       };

       struct Server : RequestParticipant {
           Server(Agent* ag) : RequestParticipant(ag, "bob") {}
           ACLMessage handleRequest(const ACLMessage& req) override {
               auto r = req.createReply(ACLMessage::Performative::INFORM);
               r.setSender(AgentIdentifier{"bob"});
               r.setContent("42");
               return r;
           }
       };

       Client client(&alice, inform_received);
       Server server(&bob);

       client.onStart();   // bind("alice")
       server.onStart();   // bind("bob")

       client.action();    // sends REQUEST to bob
       server.action();    // receives REQUEST, sends INFORM to alice
       client.action();    // receives INFORM -> handleInform()

       assert(inform_received);     // alice got the answer
       assert(client.done());       // protocol finished
       std::cout << "Test OK\n";
   }

Output:

.. code-block:: text

   Result: 42
   Test OK

Example 2 - AGREE + deferred INFORM
-----------------------------------

Testing the REQUEST -> AGREE -> INFORM flow:

.. code-block:: cpp

   struct SlowServer : RequestParticipant {
       SlowServer(Agent* ag) : RequestParticipant(ag, "bob") {}

       bool prepareAgree(const ACLMessage&) override { return true; }

       ACLMessage handleRequest(const ACLMessage& req) override {
           // No sleep in tests - MockTransport is synchronous
           auto r = req.createReply(ACLMessage::Performative::INFORM);
           r.setContent("processing finished");
           return r;
       }
   };

   bool agree_received  = false;
   bool inform_received = false;

   struct AgreeableClient : RequestInitiator {
       bool& agree_;
       bool& inform_;
       AgreeableClient(Agent* ag, bool& a, bool& i)
           : RequestInitiator(ag, "alice", "bob", "task", "", 500)
           , agree_(a), inform_(i) {}
       void handleAgree (const ACLMessage&) override { agree_  = true; }
       void handleInform(const ACLMessage&) override { inform_ = true; }
   };

   AgreeableClient client(&alice, agree_received, inform_received);
   SlowServer      server(&bob);

   client.onStart();
   server.onStart();

   client.action();   // sends REQUEST
   server.action();   // receives REQUEST -> sends AGREE then INFORM
   client.action();   // receives AGREE -> handleAgree()
   client.action();   // receives INFORM -> handleInform()

   assert(agree_received && inform_received);

Example 3 - Contract Net
------------------------

Testing a full call for tenders with two participants:

.. code-block:: cpp

   #include <gagent/protocols/ContractNet.hpp>
   using namespace gagent::protocols;

   // Manager: takes the cheapest offer
   struct Manager : ContractNetInitiator {
       std::string& winner_;
       Manager(Agent* ag, std::vector<AgentIdentifier> parts, std::string& w)
           : ContractNetInitiator(ag, "manager", make_cfp(), parts, 500, 500)
           , winner_(w) {}

       std::vector<std::string> selectProposals(
               const std::vector<ACLMessage>& proposals) override {
           auto best = std::min_element(proposals.begin(), proposals.end(),
               [](const ACLMessage& a, const ACLMessage& b) {
                   return std::stoi(a.getContent()) < std::stoi(b.getContent());
               });
           winner_ = best->getSender().name;
           return { winner_ };
       }

       static ACLMessage make_cfp() {
           ACLMessage cfp(ACLMessage::Performative::CFP);
           cfp.setContent("task");
           return cfp;
       }
   };

   // Worker: proposes a fixed cost
   struct Worker : ContractNetParticipant {
       int cost_;
       Worker(Agent* ag, const std::string& name, int c)
           : ContractNetParticipant(ag, name, 500), cost_(c) {}
       ACLMessage prepareProposal(const ACLMessage&) override {
           ACLMessage p(ACLMessage::Performative::PROPOSE);
           p.setContent(std::to_string(cost_));
           return p;
       }
       ACLMessage executeTask(const ACLMessage&) override {
           ACLMessage r(ACLMessage::Performative::INFORM);
           r.setContent("done");
           return r;
       }
   };

   // -- Test -----------------------------------------------------------------

   auto bus = std::make_shared<MockBus>();
   StubAgent ag_manager(std::make_shared<MockTransport>(bus));
   StubAgent ag_bob    (std::make_shared<MockTransport>(bus));
   StubAgent ag_carol  (std::make_shared<MockTransport>(bus));

   std::string winner;
   std::vector<AgentIdentifier> parts = {
       AgentIdentifier{"bob"}, AgentIdentifier{"carol"}
   };

   Manager manager(&ag_manager, parts, winner);
   Worker  bob    (&ag_bob,   "bob",   10);  // cost 10
   Worker  carol  (&ag_carol, "carol",  5);  // cost 5  <- cheapest

   manager.onStart(); bob.onStart(); carol.onStart();

   manager.action();  // sends CFP to bob and carol
   bob.action();      // receives CFP -> sends PROPOSE(10)
   carol.action();    // receives CFP -> sends PROPOSE(5)
   manager.action();  // receives PROPOSE from bob   (1/2)
   manager.action();  // receives PROPOSE from carol (2/2)
   manager.action();  // HANDLE_PROPOSALS -> ACCEPT carol, REJECT bob
   bob.action();      // receives REJECT -> done
   carol.action();    // receives ACCEPT -> execute -> sends INFORM
   manager.action();  // receives INFORM -> handleInform -> state=DONE
   manager.action();  // DONE -> done_ = true

   assert(winner == "carol");    // carol selected (cheapest)
   assert(manager.done());
   assert(bob.done());
   assert(carol.done());

Good practices
--------------

**Name agents differently in each test**

To avoid collisions between tests running in parallel, prefix the names
with a test identifier:

.. code-block:: cpp

   // In test_compute
   RequestInitiator(ag, "test1-alice", "test1-bob", ...)

   // In test_refusal
   RequestInitiator(ag, "test2-alice", "test2-bob", ...)

**Check pending messages**

If a test fails, ``bus->pending()`` tells you whether some messages were
not consumed:

.. code-block:: cpp

   if (bus->pending("bob") > 0) {
       std::cerr << "Bob has unread messages!\n";
   }

**No sleep() in MockTransport tests**

``sleep()`` or ``sleep_for()`` make no sense with MockTransport, since
messages arrive instantly. Remove them from your ``handleRequest()``
during tests.

Summary
-------

.. list-table::
   :widths: 30 70
   :header-rows: 1

   * - Item
     - Role
   * - ``MockBus``
     - In-memory bus shared by the agents of the test
   * - ``MockTransport``
     - Transport without a network - ``receive()`` returns immediately
   * - ``StubAgent``
     - Minimal agent without fork or event loop
   * - ``onStart()`` / ``action()``
     - Drive the state machines by hand, step by step
   * - ``bus->pending(name)``
     - Check unconsumed messages in assertions
