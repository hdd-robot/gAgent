19 - agentmanager and agentmonitor
==================================

gAgent provides two command-line tools to supervise a running system of
agents.

Prerequisite: ``agentplatform`` must be running (see the `Recommended
start-up order`_ section below for local mode and cluster mode).

.. code-block:: bash

   ./bin/agentplatform                              # local mode
   ./bin/agentplatform --master --ip 192.168.1.10  # master mode (cluster)

agentmanager
------------

``agentmanager`` is the command-line dashboard. It lists the agents,
watches their state in real time, and acts on them remotely.

**Listing the agents:**

.. code-block:: bash

   ./bin/agentmanager list

The column headers are printed in French (``NOM`` = name, ``ÉTAT`` =
state):

.. code-block:: text

   [AMS] 4 agent(s)
   NOM                 PID     ENDPOINT ZMQ                   SLAVE        ÉTAT
   --------------------------------------------------------------------------
   planner             12345   ipc:///tmp/acl_planner         local        active
   carrier-a           12346   ipc:///tmp/acl_carrier-a       local        active
   carrier-b           12347   ipc:///tmp/acl_carrier-b       local        active
   coordinator         12348   ipc:///tmp/acl_coordinator     local        waiting

In cluster mode, the ``ENDPOINT ZMQ`` column shows TCP addresses and
the ``SLAVE`` column gives the IP of the machine hosting the agent:

.. code-block:: text

   [AMS] 3 agent(s)
   NOM                 PID     ENDPOINT ZMQ                   SLAVE        ÉTAT
   --------------------------------------------------------------------------
   alice               10101   ipc:///tmp/acl_alice           local        active
   bob                 20202   tcp://192.168.1.20:52345        192.168.1.20 active
   charlie             30303   tcp://192.168.1.21:57891        192.168.1.21 active

The state of an agent can be:

.. list-table::
   :widths: 20 80
   :header-rows: 1

   * - State
     - Meaning
   * - ``active``
     - The agent runs and executes its behaviours
   * - ``waiting``
     - The agent waits for a message (blocked on ``acl_receive``)
   * - ``suspended``
     - The agent was suspended by hand
   * - ``deleted``
     - The agent has ended (cleanup in progress)

**Real-time monitoring:**

.. code-block:: bash

   ./bin/agentmanager watch        # refreshed every second
   ./bin/agentmanager watch 500    # refreshed every 500 ms

The screen updates continuously. You see agents appear at start-up and
disappear when they stop. The registered DF services are shown below.

.. code-block:: text

   gAgent - 14:32:05  (Ctrl+C pour quitter)

   Agents (3)
   NOM                 PID     ENDPOINT ZMQ                   SLAVE        ÉTAT
   --------------------------------------------------------------------------
   sensor              12345   ipc:///tmp/acl_sensor          local        active
   monitor             12346   ipc:///tmp/acl_monitor         local        waiting
   coordinator         12347   ipc:///tmp/acl_coordinator     local        active

   Services DF (2)
   AGENT               TYPE            SERVICE              LANGAGE
   ------------------------------------------------------------------------------
   sensor              sensor          temperature-reader   fipa-sl
   coordinator         planning        task-allocator       fipa-sl

**Controlling an agent remotely:**

.. code-block:: bash

   # Suspend an agent (it stops its behaviours but stays in memory)
   ./bin/agentmanager suspend sensor

   # Wake up a suspended agent
   ./bin/agentmanager wake sensor

   # Delete an agent (sends a deletion signal)
   ./bin/agentmanager kill sensor

**Searching the DF from the terminal:**

.. code-block:: bash

   # All agents of type "transport"
   ./bin/agentmanager df search transport

   # Filter by type and ontology
   ./bin/agentmanager df search transport logistics

.. code-block:: text

   [DF] 2 service(s) pour type="transport"
   AGENT               TYPE            SERVICE              LANGAGE     ONTOLOGIE
   ------------------------------------------------------------------------------
   carrier-a           transport       road-carrier         fipa-sl     logistics
   carrier-b           transport       road-carrier         fipa-sl     logistics

agentmonitor
------------

``agentmonitor`` prints the log messages sent by agents through
``sendMsgMonitor()``. It is a real-time UDP stream - each message
arrives in the terminal with its sequence number.

.. code-block:: bash

   ./bin/agentmonitor

.. code-block:: text

   [Monitor] écoute sur 127.0.0.1:40013
   00000001 : Environnement -> map initialized 600x300
   00000002 : Environnement -> sensor agent connected
   00000003 : Environnement -> temperature published: 22°C

To send a message from your environment:

.. code-block:: cpp

   // In a class inheriting from Environnement
   sendMsgMonitor("temperature published: " + std::to_string(temp_) + "°C");

.. note::

   ``agentmonitor`` is meant for the environment (``Environnement``
   class). To log from an agent, use gAgent's ``Logger`` instead, which
   writes structured log files (JSON Lines).

Recommended start-up order
--------------------------

**Local mode (a single machine):**

.. code-block:: bash

   # Terminal 1 - platform (AMS + DF through Unix sockets)
   ./bin/agentplatform

   # Terminal 2 - web visualization (if you use the environment)
   ./bin/agentview

   # Terminal 3 - live monitoring
   ./bin/agentmanager watch 500

   # Terminal 4 - environment logs
   ./bin/agentmonitor

   # Terminal 5 - your simulation
   ./build/my_simulation

**Cluster mode (several machines):**

On the **master machine** (e.g. 192.168.1.10) - start it first:

.. code-block:: bash

   # Terminal 1 - master platform (AMS TCP:40011, DF TCP:40012)
   ./bin/agentplatform --master --ip 192.168.1.10

   # Terminal 2 - supervision of the whole cluster
   ./bin/agentmanager watch 500

On each **slave machine** (e.g. 192.168.1.20):

.. code-block:: bash

   # Terminal 1 - slave platform (connects to the master)
   ./bin/agentplatform --slave 192.168.1.10:40011

   # Terminal 2 - your simulation (the agents read /tmp/gagent.cfg)
   ./build/my_simulation

.. note::

   ``agentmanager`` can be started from any machine of the cluster - it
   queries the master AMS and shows all agents, local and remote, with
   the machine they belong to (``SLAVE`` column).

   For advanced options (``--port``, ``--ip``, ``--control-port``,
   ``--base-port``), see :doc:`platform_multihost`.

Command reference
-----------------

.. list-table::
   :widths: 45 55
   :header-rows: 1

   * - Command
     - Description
   * - ``agentmanager list``
     - Lists all agents in the AMS
   * - ``agentmanager watch [ms]``
     - Real-time monitoring (default: 1000 ms)
   * - ``agentmanager kill <name>``
     - Deletes the agent
   * - ``agentmanager suspend <name>``
     - Suspends the agent
   * - ``agentmanager wake <name>``
     - Wakes up the suspended agent
   * - ``agentmanager df search <type>``
     - Searches the DF for services by type
   * - ``agentmanager df search <type> <ontology>``
     - Searches with an ontology filter
   * - ``agentmonitor``
     - Prints the environment logs in real time
