18 - AMS and DF: the platform directories
=========================================

In a FIPA MAS, agents do not necessarily know each other in advance.
Two directory services let them find and identify each other:

- **AMS** (*Agent Management System*) - the registry of agents. It
  knows who is alive, what its PID is, its messaging address, and its
  state.

- **DF** (*Directory Facilitator*) - the directory of services. An
  agent advertises what it can do; the others can search for "who can
  do X?".

.. figure:: /figures/platform-ams-df.svg
   :align: center

The AMS is handled automatically by gAgent - your agents register and
deregister without you doing it by hand. **The DF, on the other hand,
is filled in by you.**

.. note::

   Each agent has two entries in the AMS:

   - **Internal entry** (random name such as ``ab12cd34``) - handled
     automatically by ``AgentCore``, used for supervision.

   - **Routing entry** (visible name such as ``"alice"``) - created by
     ``acl_bind("alice")`` in your ``setup()``. This is the entry that
     ``acl_send("alice", msg)`` uses to resolve the destination ZMQ
     endpoint, including in cluster mode.

Is the platform required?
-------------------------

No. If ``agentplatform`` is not running, AMS and DF operations fail
silently - your MAS runs in degraded mode (local agents only, no
directory). The platform becomes essential as soon as you want to:

- supervise your system with ``agentmanager``
- let agents discover each other dynamically through the DF
- deploy on several machines

The DF - Directory Facilitator
------------------------------

The DF answers the question: *"I am looking for an agent that offers
this service - which one is it?"*

**Declaring a service in ``setup()``:**

.. code-block:: cpp

   #include <gagent/platform/DFClient.hpp>
   using namespace gagent::platform;

   class PlanningAgent : public Agent {
   public:
       void setup() override {
           DFClient df;
           df.registerService(
               "planner",         // name of this agent
               "planning",        // service type
               "htn-planner",     // service name
               "fipa-sl",         // language (optional)
               "logistics"        // ontology (optional)
           );

           addBehaviour(new PlanningBehaviour(this));
       }

       void takeDown() override {
           DFClient df;
           df.deregisterAgent("planner");  // cleanup
       }
   };

**Searching for a service from another agent:**

.. code-block:: cpp

   DFClient df;

   // Search by type
   auto services = df.search("planning");

   for (const auto& s : services) {
       std::cout << "Agent: " << s.agentName
                 << " - service: " << s.serviceName << std::endl;
   }

   // Search by type AND ontology
   auto services2 = df.search("planning", "logistics");

**Complete example - dynamic discovery:**

A coordinator agent looks in the DF for all agents of type
``"transport"`` and sends them a CFP.

.. code-block:: cpp

   #include <gagent/core/Agent.hpp>
   #include <gagent/core/Behaviour.hpp>
   #include <gagent/platform/DFClient.hpp>
   #include <gagent/messaging/AclMQ.hpp>
   #include <gagent/messaging/ACLMessage.hpp>

   using namespace gagent;
   using namespace gagent::messaging;
   using namespace gagent::platform;

   class DiscoveryBehaviour : public OneShotBehaviour {
   public:
       DiscoveryBehaviour(Agent* ag) : OneShotBehaviour(ag) {}

       void action() override {
           DFClient df;
           auto carriers = df.search("transport");

           if (carriers.empty()) {
               std::cout << "[Coord] no carrier found." << std::endl;
               return;
           }

           std::cout << "[Coord] " << carriers.size()
                     << " carrier(s) found:" << std::endl;

           ACLMessage cfp(ACLMessage::Performative::CFP);
           cfp.setSender(AgentIdentifier{"coordinator"});
           cfp.setContent("delivery Paris->Lyon, 500kg");

           for (const auto& s : carriers) {
               std::cout << "  -> " << s.agentName << std::endl;
               acl_send(s.agentName, cfp);
           }
       }
   };

   class CoordinatorAgent : public Agent {
   public:
       void setup() override {
           addBehaviour(new DiscoveryBehaviour(this));
       }
   };

Declaring several services
--------------------------

An agent can declare several services of different types:

.. code-block:: cpp

   void setup() override {
       DFClient df;

       df.registerService("my-agent", "planning",   "htn-planner");
       df.registerService("my-agent", "monitoring", "sensor-reader");
       df.registerService("my-agent", "transport",  "road-carrier",
                          "fipa-sl", "logistics");
   }

The AMS - checking the state of agents
--------------------------------------

The AMS is mainly used internally by gAgent, but you can query it
directly if you need to check that an agent is alive before sending it
a message.

.. code-block:: cpp

   #include <gagent/platform/AMSClient.hpp>
   using namespace gagent::platform;

   AMSClient ams;

   // Check that an agent is active before writing to it
   auto info = ams.lookup("planner");
   if (info && info->state == "active") {
       acl_send("planner", request);
   }

   // List all registered agents
   auto agents = ams.list();
   for (const auto& a : agents) {
       std::cout << a.name << " [" << a.state << "] pid=" << a.pid;
       if (!a.slave_ip.empty())
           std::cout << " slave=" << a.slave_ip;  // empty for a local agent
       std::cout << std::endl;
   }

Summary
-------

.. list-table::
   :widths: 20 40 40
   :header-rows: 1

   * - Service
     - Role
     - What you do
   * - **AMS**
     - Registry of agents (name, PID, ZMQ endpoint, state, machine)
     - Internal entry: automatic. Routing entry:
       ``acl_bind("name")`` in ``setup()``,
       ``acl_unlink("name")`` in ``takeDown()``
   * - **DF**
     - Directory of services
     - ``registerService()`` in ``setup()``,
       ``deregisterAgent()`` in ``takeDown()``
   * - **DF search**
     - Discover agents by skill
     - ``df.search(type)`` or ``df.search(type, ontology)``
