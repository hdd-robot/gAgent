20 - Multi-machine deployment
=============================

gAgent natively supports deployment on several machines. The principle
is simple: **a master platform** hosts the AMS and the DF for the whole
cluster; the other machines start a **slave platform** that connects to
the master. Agents do not know where the agents they talk to are - they
call ``acl_send`` exactly as they do locally.

Architecture
------------

.. figure:: /figures/multihost.svg
   :align: center

- Agents register with the master AMS with their TCP ZMQ endpoint
  (``tcp://192.168.1.20:5xxxx``).
- ``acl_send("bob", msg)`` resolves Bob's endpoint by querying the AMS,
  then connects **directly** to Bob's machine.
- The master is never on the path of the messages.

Starting
--------

**Master machine**:

.. code-block:: bash

   ./bin/agentplatform --master --ip 192.168.1.10

This:

- Starts the AMS on Unix + TCP:40011 and the DF on Unix + TCP:40012
- Starts the slave watchdog (15 s timeout)
- Writes ``/tmp/gagent.cfg`` for the master's local agents

**Slave machines** (as many as needed):

.. code-block:: bash

   ./bin/agentplatform --slave 192.168.1.10:40011

This:

- Connects to the master and registers with it
- Starts a control server on TCP:40015
- Sends a heartbeat every 5 seconds
- Writes ``/tmp/gagent.cfg`` for the slave's local agents

Additional options
~~~~~~~~~~~~~~~~~~

.. code-block:: bash

   # Force the IP of this machine (useful with several NICs)
   ./bin/agentplatform --slave 192.168.1.10:40011 --ip 192.168.1.20

   # Change the master AMS port
   ./bin/agentplatform --master --ip 192.168.1.10 --port 41000

   # Change the slave control port (default 40015)
   ./bin/agentplatform --slave 192.168.1.10:40011 --control-port 40020

   # Change the ZMQ port range (default 50000-64999)
   ./bin/agentplatform --slave 192.168.1.10:40011 --base-port 55000

The agents' code
----------------

The code is **identical** on all machines. Each agent reads
``/tmp/gagent.cfg`` through ``PlatformConfig`` to know how to reach the
AMS.

.. code-block:: cpp

   #include <gagent/core/AgentCore.hpp>
   #include <gagent/core/Agent.hpp>
   #include <gagent/core/Behaviour.hpp>
   #include <gagent/messaging/ACLMessage.hpp>

   using namespace gagent;
   using namespace gagent::messaging;

   // -- Server (runs on any machine) ----------------------------------------------

   class ServerBehaviour : public CyclicBehaviour {
   public:
       explicit ServerBehaviour(Agent* ag) : CyclicBehaviour(ag) { listen("server"); }

       void onStart() override { claim(MessageTemplate::any()); }

       void action() override {
           auto msg = receive();
           if (!msg) { block(); return; }        // wait for the next message

           std::cout << "[Server] received from " << msg->getSender().name
                     << ": " << msg->getContent() << std::endl;

           ACLMessage rep = msg->createReply(ACLMessage::Performative::INFORM);
           rep.setSender(AgentIdentifier{"server"});
           rep.setContent("answer: " + msg->getContent());
           send(rep);
       }
   };

   class ServerAgent : public Agent {
   public:
       void setup() override {
           addBehaviour(new ServerBehaviour(this));
       }
   };

   // -- Client (runs on any machine) ----------------------------------------------

   class ClientBehaviour : public Behaviour {
       bool finished_ = false;
       time::TimePoint deadline_;
   public:
       explicit ClientBehaviour(Agent* ag) : Behaviour(ag) { listen("client"); }

       void onStart() override {
           claim(MessageTemplate::any());
           ACLMessage req(ACLMessage::Performative::REQUEST);
           req.setSender(AgentIdentifier{"client"});
           req.addReceiver(AgentIdentifier{"server"});
           req.setContent("hello from " + std::string("this machine"));
           send(req);                            // finds "server" through the AMS
           deadline_ = now() + std::chrono::seconds(5);
       }

       void action() override {
           if (auto rep = receive()) {
               std::cout << "[Client] answer: " << rep->getContent() << std::endl;
               finished_ = true;
           } else if (now() >= deadline_) {
               finished_ = true;                     // no answer within 5 s
           } else {
               blockUntil(deadline_);
           }
       }

       bool done() override { return finished_; }
   };

   class ClientAgent : public Agent {
   public:
       void setup() override {
           addBehaviour(new ClientBehaviour(this));
       }
   };

   int main() {
       AgentCore::initAgentSystem();
       ServerAgent server; server.init();
       ClientAgent client; client.init();
       AgentCore::syncAgentSystem();
   }

Run this same binary on the server's machine **and** on the client's
machine - the agents find each other automatically through the AMS.

What happens in detail
----------------------

1. The server behaviour calls ``listen("server")``, then ``claim()`` in
   ``onStart()``. gAgent then opens the "server" queue:
   - in cluster mode: binds a ZMQ socket on ``tcp://*:5xxxx``
   - registers ``tcp://192.168.1.A:5xxxx`` with the master AMS

2. The client calls ``send(req)``, addressed to "server":
   - queries the master AMS: ``LOOKUP server``
   - gets ``tcp://192.168.1.A:5xxxx``
   - connects **directly** (the master is not on the path)
   - sends the message

3. Heartbeat: the slave sends ``HEARTBEAT`` every 5 seconds. If no
   heartbeat arrives within 15 seconds, the master purges all the agents
   of this slave.

Supervision
-----------

``agentmanager`` works from any machine of the cluster:

.. code-block:: bash

   # List all agents (local + remote)
   agentmanager list

   # Kill an agent on a remote machine
   agentmanager kill bob     # the slave control server runs sigqueue

The address column shows the full ZMQ endpoint of each agent.

Firewall
--------

Open the following ports between all machines:

.. list-table::
   :widths: 15 15 70
   :header-rows: 1

   * - Port
     - Protocol
     - Use
   * - 40011
     - TCP
     - Master AMS (from slaves + remote agents)
   * - 40012
     - TCP
     - Master DF (from slaves + remote agents)
   * - 40015
     - TCP
     - Slave control server (from agentmanager)
   * - 40016
     - TCP
     - Agent migration server - only if the program calls
       ``AgentFactory::startMigrationServer()``
   * - 50000-64999
     - TCP
     - Agents' ZMQ endpoints (both ways between all machines)

.. code-block:: bash

   # Check connectivity before starting
   nc -zv 192.168.1.10 40011   # access to the master AMS
   nc -zv 192.168.1.20 40015   # access to the slave control


Threat model
------------

.. warning::

   Cluster mode authenticates nothing. It is designed for a **trusted
   network**: private LAN, VPN (WireGuard, OpenVPN) or a firewall that
   restricts the ports above to the IPs of the nodes only. Do not expose
   it on the Internet or on a network shared with third-party machines.

In local mode (the default), the AMS and the DF go through Unix sockets
in ``/tmp``: access is limited to the users of the machine, as for any
file. ``--master`` mode moves these same services to TCP, listening on
all interfaces, without password or encryption.

What a third party with network access can do, without authentication:

.. list-table::
   :widths: 20 80
   :header-rows: 1

   * - Surface
     - Consequence
   * - AMS TCP (40011)
     - ``REGISTER_ENDPOINT bob 0 tcp://attacker:5555`` redirects **all
       messages addressed to bob** to another machine. The redirection
       is silent: the legitimate agent keeps running, and its messages
       go elsewhere without any error. ``DEREGISTER bob`` cuts the agent
       off from the platform.
   * - DF TCP (40012)
     - Publish fake services, deregister the real ones, distort the
       agents' search results.
   * - Migration (40016)
     - ``ARRIVE <type> <name> <attrs>`` makes the node **instantiate
       agents**, as many times as requested. The types that can be
       created are limited to those registered with
       ``AgentFactory::registerType()``, but no limit on the number is
       enforced.
   * - ZMQ endpoints (50000+)
     - PULL sockets accept any PUSH connection: injection of arbitrary
       ACL messages into any agent, with a freely chosen ``:sender``
       field.

The ``:sender`` field of an ACL message is declarative: nothing
guarantees that a message comes from the agent it names. A behaviour
must therefore not grant privileges on the sole basis of this field in
a multi-machine deployment.

Deployment recommendations
--------------------------

1. **Isolate the cluster.** VPN between the nodes, or a firewall that
   only allows ports 40011, 40012, 40015, 40016 and 50000-64999 from the
   IPs of the other nodes:

   .. code-block:: bash

      # On each node - only allow the cluster peers
      sudo ufw default deny incoming
      sudo ufw allow from 192.168.1.10 to any port 40011:40016 proto tcp
      sudo ufw allow from 192.168.1.10 to any port 50000:64999 proto tcp
      sudo ufw allow from 192.168.1.20 to any port 40011:40016 proto tcp
      sudo ufw allow from 192.168.1.20 to any port 50000:64999 proto tcp

2. **Only start the migration server if migration is used.** It is
   disabled by default: it only opens on an explicit call to
   ``AgentFactory::startMigrationServer()``.

3. **Do not expose** ``agentview`` **on a public interface.** It listens
   on ``0.0.0.0:8080`` and publishes the list of agents and their
   endpoints without authentication. Put it behind an authenticated
   reverse proxy, or restrict it to ``localhost`` (SSH tunnel from the
   supervision workstation).

4. **Do not carry sensitive data** in the ``:content`` field of ACL
   messages: they travel in clear text over the network.

These limitations are deliberate: gAgent is a research platform. If the
deployment requires an untrusted network, an authentication layer must
be added - at least a shared secret on the AMS/DF/migration commands,
ZMQ CURVE for the data plane - or security must be provided by the
network (VPN), which remains the simplest and safest option.
