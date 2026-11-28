Quick start
===========

Prerequisites
-------------

.. code-block:: bash

   # Debian/Ubuntu
   sudo apt install cmake g++ libboost-all-dev libconfig++-dev flex bison libzmq3-dev \
                    nlohmann-json3-dev

Build
-----

.. code-block:: bash

   mkdir build && cd build
   cmake .. -DBUILD_TESTS=ON -DBUILD_EXAMPLES=ON
   make -j$(nproc)

CMake options
~~~~~~~~~~~~~

.. list-table::
   :widths: 30 15 55
   :header-rows: 1

   * - Option
     - Default
     - Description
   * - ``BUILD_TESTS``
     - ``ON``
     - Builds the tests
   * - ``BUILD_EXAMPLES``
     - ``ON``
     - Builds the examples
   * - ``BUILD_PLATFORM``
     - ``ON``
     - Builds ``agentplatform`` / ``agentmanager`` / ``agentmonitor``
   * - ``BUILD_VIEW``
     - ``ON``
     - Builds ``agentview`` (web visualization)

First agent
-----------

.. code-block:: cpp

   #include <gagent/core/Agent.hpp>
   #include <gagent/core/Behaviour.hpp>
   #include <gagent/core/AgentCore.hpp>
   #include <gagent/env/Environnement.hpp>
   #include <chrono>
   #include <iostream>

   using namespace gagent;

   // Behaviour: prints "hello" every second, 3 times
   class HelloBehaviour : public Behaviour {
       int count_ = 0;
   public:
       HelloBehaviour(Agent* ag) : Behaviour(ag) {}

       void action() override {
           std::cout << "Hello from agent! (" << ++count_ << "/3)\n";
           // give control back; next action in 1 s
           block(std::chrono::seconds(1));
       }

       bool done() override { return count_ >= 3; }
   };

   class HelloAgent : public Agent {
   public:
       void setup() override {
           addBehaviour(new HelloBehaviour(this));
       }
   };

   // Minimal environment
   class MyEnv : public Environnement {
   public:
       void init_env()      override {}
       void link_attribut() override {}
       void event_loop()    override {}
   };

   int main() {
       AgentCore::initAgentSystem();

       HelloAgent agent;
       agent.init();

       AgentCore::syncAgentSystem();
       return 0;
   }

ACL exchange example
--------------------

See :doc:`messaging` for a complete REQUEST/INFORM exchange between two
agents.

Running the tests
-----------------

.. code-block:: bash

   cd build
   ctest --output-on-failure   # the whole suite

   cd tests
   ./two_agents_acl        # FIPA ACL exchange (3 REQUEST/INFORM cycles)
   ./test_acl              # ACLMessage unit tests (66 assertions)
   ./test_request          # FIPA Request protocol (16 assertions)
   ./test_contract_net     # Contract Net protocol (9 assertions)
   ./test_subscribe_notify # Subscribe-Notify protocol (9 assertions)
   ./test_concurrent_send  # PushCache thread safety (3 assertions)

   # Platform integration tests (agentplatform must be running)
   ../platform/agentplatform &
   ./test_platform         # AMS + DF (24 assertions)
   kill %1

Web visualization
-----------------

.. code-block:: bash

   # Start your simulation
   ./my_application &

   # Start the visualization server
   ./view/agentview       # -> http://localhost:8080

See :doc:`visualization` for the full documentation.
