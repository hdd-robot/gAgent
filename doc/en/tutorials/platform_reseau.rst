21 - Tutorial: first network deployment
=======================================

This tutorial walks you step by step through deploying a MAS on two
physical machines (or two VMs). At the end, a ``ping`` agent on machine
A exchanges messages with a ``pong`` agent on machine B.

**Assumptions:**

- Machine A (master): ``192.168.1.10``
- Machine B (slave): ``192.168.1.20``
- gAgent is built and ``dist/`` is available on both machines

.. note::

   If the two machines do not have gAgent yet, build it on one and copy
   the ``dist/`` directory to the other (same architecture):

   .. code-block:: bash

      # From machine A
      scp -r dist/ user@192.168.1.20:~/dist/

---

Step 1 - Opening the ports
--------------------------

On **both machines**, open the required ports:

.. code-block:: bash

   # AMS/DF ports of the master (from the slaves)
   sudo ufw allow 40011/tcp   # AMS
   sudo ufw allow 40012/tcp   # DF

   # Control port of the slave (from agentmanager)
   sudo ufw allow 40015/tcp

   # ZMQ range: direct communication between agents
   sudo ufw allow 50000:65000/tcp

Check connectivity before going on:

.. code-block:: bash

   # From machine B - must answer
   nc -zv 192.168.1.10 40011

---

Step 2 - Starting the master platform (machine A)
-------------------------------------------------

On **machine A**, open a dedicated terminal:

.. code-block:: bash

   ./dist/bin/agentplatform --master --ip 192.168.1.10

Expected output:

.. code-block:: text

   [AMS] socket Unix prêt : /tmp/gagent_ams.sock
   [AMS] socket TCP prêt sur port 40011
   [DF] socket Unix prêt : /tmp/gagent_df.sock
   [DF] socket TCP prêt sur port 40012
   [Platform] master démarré - IP=192.168.1.10 AMS TCP:40011 DF TCP:40012
   [platform] configuration écrite dans /tmp/gagent.cfg
   [Platform] en attente (Ctrl+C pour arrêter)...

The ``/tmp/gagent.cfg`` file is created on machine A:

.. code-block:: ini

   master_port=40011
   slave_ip=192.168.1.10
   control_port=40015
   base_port=50000

---

Step 3 - Starting the slave platform (machine B)
------------------------------------------------

On **machine B**, open a dedicated terminal:

.. code-block:: bash

   ./dist/bin/agentplatform --slave 192.168.1.10:40011

Expected output:

.. code-block:: text

   [AMS] socket Unix prêt : /tmp/gagent_ams.sock
   [DF] socket Unix prêt : /tmp/gagent_df.sock
   [Platform] esclave démarré - IP=192.168.1.20 master=192.168.1.10:40011
   [platform] configuration écrite dans /tmp/gagent.cfg
   [Platform] en attente (Ctrl+C pour arrêter)...

At the same time, on machine A, you will see:

.. code-block:: text

   [SlaveRegistry] esclave enregistré : 192.168.1.20 (control_port=40015)

The ``/tmp/gagent.cfg`` file is created on machine B:

.. code-block:: ini

   master_ip=192.168.1.10
   master_port=40011
   slave_ip=192.168.1.20
   control_port=40015
   base_port=50000

---

Step 4 - Checking the cluster (machine A or B)
----------------------------------------------

From **any machine**:

.. code-block:: bash

   ./dist/bin/agentmanager watch 500

You will see the cluster, empty but working. Agents will appear as soon
as they are started.

---

Step 5 - Writing the agents
---------------------------

Create a ``ping_pong.cpp`` file (the same binary will be used on both
machines):

.. code-block:: cpp

   #include <gagent/core/AgentCore.hpp>
   #include <gagent/core/Agent.hpp>
   #include <gagent/core/Behaviour.hpp>
   #include <gagent/messaging/ACLMessage.hpp>

   #include <iostream>
   #include <string>

   using namespace gagent;
   using namespace gagent::messaging;

   // -- PONG agent - waits for a PING, answers PONG --------------------------

   class PongBehaviour : public Behaviour {
       int count_ = 0;
   public:
       explicit PongBehaviour(Agent* ag) : Behaviour(ag) { listen("pong"); }

       void onStart() override { claim(MessageTemplate::any()); }

       void action() override {
           auto msg = receive();
           if (!msg) { block(); return; }        // wait for the next PING

           std::cout << "[Pong] received from " << msg->getSender().name
                     << ": " << msg->getContent() << std::endl;

           ACLMessage rep = msg->createReply(ACLMessage::Performative::INFORM);
           rep.setSender(AgentIdentifier{"pong"});
           rep.setContent("PONG " + std::to_string(++count_));
           send(rep);
       }

       bool done() override { return count_ >= 5; }
   };

   class AgentPong : public Agent {
   public:
       void setup() override { addBehaviour(new PongBehaviour(this)); }
   };

   // -- PING agent - sends 5 PINGs and waits for the PONGs -------------------

   class PingBehaviour : public Behaviour {
       int  sent_ = 0;
       bool waiting_ = false;
       time::TimePoint deadline_;
   public:
       explicit PingBehaviour(Agent* ag) : Behaviour(ag) { listen("ping"); }

       void onStart() override { claim(MessageTemplate::any()); }

       void action() override {
           if (waiting_) {
               auto rep = receive();
               if (!rep && now() < deadline_) {     // no PONG yet
                   blockUntil(deadline_);
                   return;
               }
               if (rep)
                   std::cout << "[Ping] received <- pong: " << rep->getContent() << std::endl;
               else
                   std::cout << "[Ping] timeout!" << std::endl;
               waiting_ = false;
           }
           if (sent_ >= 5) return;

           ++sent_;
           ACLMessage msg(ACLMessage::Performative::REQUEST);
           msg.setSender(AgentIdentifier{"ping"});
           msg.addReceiver(AgentIdentifier{"pong"});
           msg.setContent("PING " + std::to_string(sent_));

           std::cout << "[Ping] sending -> pong: PING " << sent_ << std::endl;
           send(msg);
           waiting_ = true;
           deadline_  = now() + std::chrono::seconds(5);
           blockUntil(deadline_);
       }

       bool done() override { return sent_ >= 5 && !waiting_; }
   };

   class AgentPing : public Agent {
   public:
       void setup() override { addBehaviour(new PingBehaviour(this)); }
   };

   // -- main -----------------------------------------------------------------

   int main(int argc, char* argv[])
   {
       AgentCore::initAgentSystem();

       std::string role = (argc > 1) ? argv[1] : "";

       if (role == "pong") {
           AgentPong pong;
           pong.init();
       } else if (role == "ping") {
           AgentPing ping;
           ping.init();
       } else {
           std::cerr << "Usage: " << argv[0] << " ping|pong\n";
           return 1;
       }

       AgentCore::syncAgentSystem();
       return 0;
   }

And the matching ``CMakeLists.txt``:

.. code-block:: cmake

   cmake_minimum_required(VERSION 3.15)
   project(ping_pong)

   find_package(gAgent REQUIRED)

   add_executable(ping_pong ping_pong.cpp)
   target_link_libraries(ping_pong PRIVATE gAgent::gAgent)

---

Step 6 - Building and deploying
-------------------------------

On **both machines** (or build once and copy the binary):

.. code-block:: bash

   mkdir build && cd build
   cmake .. -DCMAKE_PREFIX_PATH=~/dist
   cmake --build .

---

Step 7 - Starting the agents
----------------------------

The platforms (steps 2 and 3) must be running.

On **machine B** - start the pong agent first:

.. code-block:: bash

   LD_LIBRARY_PATH=~/dist/lib ./build/ping_pong pong

On **machine A** - start the ping agent:

.. code-block:: bash

   LD_LIBRARY_PATH=~/dist/lib ./build/ping_pong ping

---

Expected output
---------------

**Machine B (pong):**

.. code-block:: text

   [Pong] received from ping: PING 1
   [Pong] received from ping: PING 2
   [Pong] received from ping: PING 3
   [Pong] received from ping: PING 4
   [Pong] received from ping: PING 5

**Machine A (ping):**

.. code-block:: text

   [Ping] sending -> pong: PING 1
   [Ping] received <- pong: PONG 1
   [Ping] sending -> pong: PING 2
   [Ping] received <- pong: PONG 2
   [Ping] sending -> pong: PING 3
   [Ping] received <- pong: PONG 3
   [Ping] sending -> pong: PING 4
   [Ping] received <- pong: PONG 4
   [Ping] sending -> pong: PING 5
   [Ping] received <- pong: PONG 5

**agentmanager watch (from any machine):**

.. code-block:: text

   gAgent - 14:35:12  (Ctrl+C pour quitter)

   Agents (2)
   NOM                 PID     ENDPOINT ZMQ                   SLAVE        ÉTAT
   --------------------------------------------------------------------------
   ping                10101   tcp://192.168.1.10:52341        192.168.1.10 active
   pong                20202   tcp://192.168.1.20:58763        192.168.1.20 active

---

Behind the scenes
-----------------

.. figure:: /figures/seq-pingpong.svg
   :align: center

1. Each behaviour calls ``listen("name")``, then ``claim()`` in
   ``onStart()``: gAgent then binds a ZMQ ``tcp://*:<port>`` socket and
   publishes the endpoint in the master AMS.
2. ``send(msg)``, addressed to ``pong``, queries the master AMS only once to get the
   TCP endpoint of ``pong``, then connects directly.
3. The master is **never** on the path of the messages - it only serves
   as a directory.

---

Troubleshooting
---------------

.. list-table::
   :widths: 40 60
   :header-rows: 1

   * - Symptom
     - Probable cause / solution
   * - ``[AMSClient] plateforme non disponible``
     - ``agentplatform`` not started, or ``/tmp/gagent.cfg`` missing.
       Check that the platform runs before the agents.
   * - ``[Ping] timeout !`` (``timeout!``)
     - ZMQ port blocked by the firewall, or ``agentplatform --slave``
       was not started on machine B. Check with
       ``nc -zv 192.168.1.20 <port>``.
   * - Slave not visible in ``agentmanager``
     - Heartbeat not received. Check connectivity with
       ``nc -zv 192.168.1.10 40011`` from machine B.
   * - Agents on the same machine but network expected
     - In pure local mode (without ``--master``), agents use IPC. Do
       start ``agentplatform --master`` even if everything is on A.
