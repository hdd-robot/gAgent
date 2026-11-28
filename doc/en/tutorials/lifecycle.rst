Agent life cycle
================

A gAgent agent goes through a series of well-defined **states**, from
start-up to deletion. Understanding these states is essential to design
robust agents.

The states of an agent
----------------------

.. figure:: /figures/lifecycle-states.svg
   :align: center

.. list-table::
   :widths: 20 80
   :header-rows: 1

   * - State
     - Meaning
   * - ``INITED``
     - Agent created, behaviours started, waiting for AMS registration
   * - ``ACTIVE``
     - Agent registered, all its activities run normally
   * - ``SUSPENDED``
     - All behaviours are paused (they keep their internal state)
   * - ``WAITING``
     - The agent waits for an external event before resuming
   * - ``TRANSIT``
     - The agent is migrating to another machine
   * - ``DELETED``
     - The agent has finished its life cycle, its resources are released

Suspending and resuming
-----------------------

``doSuspend()`` pauses all the behaviours of the agent. They no longer
use resources but keep their internal state. Useful to "pause" an agent
until an external condition is met.

``doWake()`` resumes execution from where it was suspended.

.. code-block:: cpp

   #include <gagent/core/Agent.hpp>
   #include <gagent/core/Behaviour.hpp>
   #include <gagent/core/AgentCore.hpp>
   using namespace gagent;

   class PeriodicWork : public TickerBehaviour {
       int counter_ = 0;
   public:
       PeriodicWork(Agent* ag)
           : TickerBehaviour(ag, 1000) {}   // one tick per second

       void onTick() override {
           counter_++;
           std::cout << "[Agent] tick #" << counter_ << "\n";

           if (counter_ == 3) {
               std::cout << "[Agent] suspending myself for 5 seconds\n";
               this_agent->doSuspend();

               // In a real system, another thread or agent would call
               // doWake() 5 seconds later.
               // Here we simulate it with a separate thread:
               std::thread([ag = this_agent]() {
                   std::this_thread::sleep_for(std::chrono::seconds(5));
                   std::cout << "[External] waking the agent up\n";
                   ag->doWake();
               }).detach();
           }

           if (counter_ == 6) {
               std::cout << "[Agent] work finished, deleting\n";
               this_agent->doDelete();
           }
       }
   };

   class MyAgent : public Agent {
   public:
       void setup() override {
           addBehaviour(new PeriodicWork(this));
       }
   };

Expected output:

.. code-block:: text

   [Agent] tick #1
   [Agent] tick #2
   [Agent] tick #3
   [Agent] suspending myself for 5 seconds
   [External] waking the agent up
   [Agent] tick #4
   [Agent] tick #5
   [Agent] tick #6
   [Agent] work finished, deleting

Waiting for an event with ``doWait()``
--------------------------------------

``doWait()`` is semantically close to ``doSuspend()`` but explicitly
signals that the agent **is waiting for an event** (a reply, an
available resource, a released lock). Another agent can then send a
wake-up message.

.. code-block:: cpp

   class CoordinatorAgent : public Agent {
   public:
       void setup() override {
           addBehaviour(new WaitForFile(this));
       }
   };

   class WaitForFile : public CyclicBehaviour {
       bool file_available_ = false;
   public:
       WaitForFile(Agent* ag) : CyclicBehaviour(ag) {}

       void action() override {
           if (!file_available_) {
               std::cout << "[Coord] waiting for the file...\n";
               this_agent->doWait();
               return;   // no action() until the next doWake()
           }
           std::cout << "[Coord] file available, processing\n";
           file_available_ = false; // reset for next time
       }
   };

Deleting an agent with ``doDelete()``
-------------------------------------

``doDelete()`` ends the agent cleanly: the behaviours get their
``onEnd()``, ``takeDown()`` is called, then the process ends.

Always release resources in ``takeDown()`` before deletion:

.. code-block:: cpp

   #include <gagent/messaging/AclMQ.hpp>
   using namespace gagent::messaging;

   class MyAgent : public Agent {
   public:
       void setup() override {
           setAgentName("my-agent");
           addBehaviour(new MyBehaviour(this));
       }

       void takeDown() override {
           // Release the messaging queue
           acl_unlink("my-agent");

           // Deregister from the DF if the agent had advertised services
           // DFClient df; df.deregisterAgent("my-agent");

           std::cout << "[MyAgent] resources released\n";
       }
   };

Reading the current state
-------------------------

The current state is available through ``agentStatus``:

.. code-block:: cpp

   void action() override {
       if (this_agent->agentStatus == Agent::AGENT_ACTIVE) {
           // active agent, normal processing
       } else if (this_agent->agentStatus == Agent::AGENT_SUSPENDED) {
           // should not happen (behaviours suspended)
       }
   }

.. list-table::
   :widths: 35 65
   :header-rows: 1

   * - Constant
     - Value
   * - ``Agent::AGENT_INITED``
     - Agent started, not yet registered with the AMS
   * - ``Agent::AGENT_ACTIVE``
     - Active and registered
   * - ``Agent::AGENT_SUSPENDED``
     - All behaviours paused
   * - ``Agent::AGENT_WAITING``
     - Waiting for an event
   * - ``Agent::AGENT_TRANSIT``
     - Migrating
   * - ``Agent::AGENT_DELETED``
     - Deleted

External control with ``agentmanager``
--------------------------------------

An agent can also be suspended/woken up from the command line without
changing its code (see the :doc:`platform_outils` tutorial):

.. code-block:: bash

   # Suspend an agent
   agentmanager suspend my-agent

   # Wake it up
   agentmanager wake my-agent

   # Delete it
   agentmanager kill my-agent

Summary
-------

.. list-table::
   :widths: 25 75
   :header-rows: 1

   * - Method
     - Effect
   * - ``doSuspend()``
     - Pauses all behaviours (state kept)
   * - ``doWait()``
     - Pauses, signalling that the agent waits for an event
   * - ``doWake()``
     - Resumes from SUSPENDED or WAITING
   * - ``doDelete()``
     - Clean stop: takeDown(), then end of the process
   * - ``doActivate()``
     - Reactivates an INITED agent (normally automatic)
