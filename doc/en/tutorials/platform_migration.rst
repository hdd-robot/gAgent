Agent migration
===============

**Agent migration** moves a running agent from one machine to another.
The agent transfers its **attributes** (its observable state) and is
re-created on the target machine, thanks to a factory registered on the
destination side.

.. note::

   In C++, objects cannot be serialized automatically as in Java. gAgent
   migration transfers the **attributes** of the agent (``addAttribut`` /
   ``setAttribut``), but not the internal state of the behaviours. The
   agent starts again from ``setup()`` with its attributes restored.

----

How it works
------------

.. figure:: /figures/seq-migration.svg
   :align: center

The migration port is ``control_port + 1`` (default: **40016**).

----

Step 1 - Declaring the agent type
---------------------------------

Each migratable agent must override ``agentTypeName()`` to return a
unique type identifier:

.. code-block:: cpp

   #include <gagent/core/Agent.hpp>
   #include <gagent/core/AgentFactory.hpp>

   class MobileAgent : public Agent {
       int missions_done_ = 0;

   public:
       // <- Required for migration
       std::string agentTypeName() const override { return "MobileAgent"; }

       void setup() override {
           // Attributes are restored BEFORE setup()
           std::string pos = getAttribut("position");
           std::cout << "Starting at position: " << pos << "\n";

           addBehaviour(new MissionBehaviour(this));
       }
   };

----

Step 2 - Registering the type and starting the migration server
---------------------------------------------------------------

In the ``main()`` of **each participating machine**:

.. code-block:: cpp

   #include <gagent/core/AgentFactory.hpp>
   #include <thread>

   int main() {
       // Register the type
       AgentFactory::instance().registerType(
           "MobileAgent",
           []() -> Agent* { return new MobileAgent(); }
       );

       // Start the migration server in the background (port 40016 by default)
       std::thread([] {
           AgentFactory::instance().startMigrationServer();
       }).detach();

       // Create and start the agent normally
       MobileAgent ag;
       ag.init();

       AgentCore::syncAgentSystem();
       return 0;
   }

.. warning::

   The migration server listens on all interfaces (``0.0.0.0:40016``)
   and does not authenticate its clients: any machine able to reach this
   port can make this node instantiate any type registered with
   ``registerType()``, as many times as it wants. Only start it on a
   trusted network - see :doc:`platform_multihost`, "Threat model"
   section.

----

Step 3 - Triggering migration from a behaviour
----------------------------------------------

From any behaviour, call ``doMove(target)``:

.. code-block:: cpp

   #include <gagent/core/Agent.hpp>

   class MissionBehaviour : public Behaviour {
       int steps_ = 0;
   public:
       MissionBehaviour(Agent* ag) : Behaviour(ag) {}

       void action() override {
           steps_++;
           this_agent->setAttribut("steps", std::to_string(steps_));
           std::cout << "Step " << steps_ << " done\n";

           if (steps_ >= 3) {
               std::cout << "Migrating to 192.168.1.20...\n";
               // doMove suspends the behaviours, serializes the attributes,
               // contacts the destination and deletes itself on success.
               this_agent->doMove(Agent::MigrationTarget{"192.168.1.20"});
           }
       }

       bool done() override { return false; }  // migration calls _exit(0)
   };

----

Complete example - nomadic agent
--------------------------------

Two machines: ``192.168.1.10`` (A) and ``192.168.1.20`` (B). The agent
starts on A, migrates to B after 3 iterations, then ends.

**Common code (same binary deployed on A and B):**

.. code-block:: cpp

   #include <gagent/core/Agent.hpp>
   #include <gagent/core/AgentCore.hpp>
   #include <gagent/core/AgentFactory.hpp>
   #include <iostream>
   #include <thread>

   class NomadBehaviour : public Behaviour {
       int rounds_ = 0;
   public:
       NomadBehaviour(Agent* ag) : Behaviour(ag) {}

       void onStart() override {
           // Get the counter back from the migrated attributes
           std::string s = this_agent->getAttribut("rounds");
           if (!s.empty()) rounds_ = std::stoi(s);
           std::cout << "[" << this_agent->getAgentId().getAgentName()
                     << "] Started, rounds = " << rounds_ << "\n";
       }

       void action() override {
           rounds_++;
           this_agent->setAttribut("rounds", std::to_string(rounds_));
           std::cout << "[agent] Round " << rounds_ << "\n";
           block(std::chrono::seconds(1));

           if (rounds_ == 3) {
               std::cout << "[agent] Migrating to B...\n";
               this_agent->doMove(Agent::MigrationTarget{"192.168.1.20"});
           }
       }

       bool done() override { return rounds_ >= 6; }
       void onEnd() override { this_agent->doDelete(); }
   };

   class NomadAgent : public Agent {
   public:
       std::string agentTypeName() const override { return "NomadAgent"; }

       void setup() override {
           addAttribut("rounds");
           addBehaviour(new NomadBehaviour(this));
       }
   };

   int main() {
       AgentFactory::instance().registerType(
           "NomadAgent", []() -> Agent* { return new NomadAgent(); });

       std::thread([] {
           AgentFactory::instance().startMigrationServer();
       }).detach();

       // On machine A only: create the initial agent
       NomadAgent ag;
       ag.setAgentName("nomad");
       ag.init();

       AgentCore::syncAgentSystem();
       return 0;
   }

**Start-up:**

.. code-block:: bash

   # On B (start the receiving server first):
   ./nomad_agent   # the migration server listens on :40016

   # On A (create the agent):
   ./nomad_agent   # the agent starts, migrates to B after 3 rounds

----

Attributes and migration
------------------------

Only the attributes declared with ``addAttribut()`` are transferred.
Declare them in ``setup()`` before using ``setAttribut()``:

.. code-block:: cpp

   void setup() override {
       addAttribut("position");   // declare
       addAttribut("counter");

       // Read the migrated value (empty on first start)
       std::string pos = getAttribut("position");
       if (pos.empty()) pos = "start";

       setAttribut("position", pos);
       // ...
   }

----

Limitations
-----------

- The **internal** state of the behaviours (local variables, counters) is
  not migrated automatically - pass it through attributes, as in the
  example.
- The agent's class must be **compiled and registered** on the target
  machine.
- If the connection to the destination fails, the migration is
  cancelled and the agent resumes its execution normally.
- Port 40016 (``control_port + 1``) must be open between the machines.
