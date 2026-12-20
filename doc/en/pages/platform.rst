gAgent platform
===============

The gAgent platform is a **FIPA daemon** made of three services grouped
in a single binary (``gAgentPlatform``), started under three different
names through symlinks.

.. figure:: /figures/platform-binaries.svg
   :align: center


Starting
--------

Start the platform **before** the agents:

.. code-block:: bash

   # Dedicated terminal (or in the background with &)
   ./agentplatform

   # Output:
   # [Platform] AMS + DF démarrés
   # [AMS] socket Unix prêt : /tmp/gagent_ams.sock
   # [DF]  socket Unix prêt : /tmp/gagent_df.sock
   # [Platform] en attente (Ctrl+C pour arrêter)...

Stop it cleanly with ``Ctrl+C`` or ``kill <pid>``.

``./agentplatform --fipa`` also starts the reception agents ``df`` and
``ams``: the DF and the AMS then also answer ACL messages, as FIPA requires.
See :doc:`fipa_management`.

Network configuration
~~~~~~~~~~~~~~~~~~~~~

The ``config.cfg`` file (in the current directory) overrides the
default values:

.. code-block:: text

   plt_address = "127.0.0.1";   # AMS + DF
   plt_port    = "40011";
   mng_address = "127.0.0.1";   # agentmanager (reserved, Phase 2)
   mng_port    = "40012";
   mon_address = "127.0.0.1";   # agentmonitor UDP
   mon_port    = "40013";
   unclaimed_limit = 1000;      # queue of the messages nobody claims

``unclaimed_limit`` is the maximum size of the unclaimed-message queue of
each mailbox (see :doc:`messaging`). The platform writes it to the file it
generates for the agents (``/tmp/gagent.cfg``, or
``/tmp/gagent_<instance>.cfg``), as ``unclaimed_limit=1000``;
``PlatformConfig::unclaimedLimit()`` returns it, 1000 if the key is absent. A
zero, negative or unreadable value leaves 1000, with the ``config_invalid``
trace. ``Agent::setUnclaimedLimit()`` takes precedence over the file.

Cluster: listening address
~~~~~~~~~~~~~~~~~~~~~~~~~~

.. code-block:: bash

   ./agentplatform --master --ip 192.168.1.10 --port 40011
   ./agentplatform --slave 192.168.1.10:40011 --ip 192.168.1.20

With ``--ip``, the TCP servers only listen on that address: the AMS and the
DF of the master, and the control server of the slave. The slaves, and the
agents on the other machines, therefore reach the master through that
address (the one given to ``--slave``). The slave's connections to the
master leave from its ``--ip``: the master sees it under the address it
listens on. Without ``--ip``, the machine's address is detected and the
servers listen on all interfaces, as before. The local Unix sockets do not
change.

If the ``--ip`` address is not an address of the machine (public address
behind a NAT, host address seen from a container), the servers listen on all
interfaces and a warning is written on standard error; the address remains
the one announced to the other machines.

Several platforms on one machine
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

``GAGENT_INSTANCE`` separates two platforms (two experiments, a session
and its tests) on one machine. The name is added to the Unix sockets, the
configuration file, the agents' ACL queues and the environment:

.. code-block:: bash

   export GAGENT_INSTANCE=trial1
   ./agentplatform      # /tmp/gagent_trial1_ams.sock, /tmp/gagent_trial1_df.sock,
                        # /tmp/gagent_trial1.cfg
   ./my_simulation      # queues ipc:///tmp/acl.trial1.<agent>,
                        # environment /tmp/gagent_trial1_env.sock

Agents, the environment and ``agentview`` started with the same value
find each other; with another value, they do not see each other. Without
the variable, the names stay the defaults (``/tmp/gagent_ams.sock``...).
TCP ports (master/slave mode) are set with the ``agentplatform`` options.
On shutdown (Ctrl+C, ``quit``), the platform removes its sockets.

Interactive commands
~~~~~~~~~~~~~~~~~~~~

In the terminal where ``agentplatform`` runs, you can type:

.. list-table::
   :header-rows: 1
   :widths: 15 85

   * - Command
     - Effect
   * - ``dump``
     - Prints the content of the AMS and the DF
   * - ``quit``
     - Stops the platform cleanly


AMS - Agent Management System
-----------------------------

The AMS is the **central registry** of the platform. Each agent must
register with it before it can communicate. Registration is automatic
in ``Agent::_init()``.

Protocol (Unix socket ``/tmp/gagent_ams.sock``)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. code-block:: text

   -> REGISTER <name> <pid> <mq_address>
   <- OK  |  ERROR already_registered

   -> DEREGISTER <name>
   <- OK  |  ERROR not_found

   -> DEREGISTER <name> failed <reason...>    (stop on an error: dead event)
   <- OK  |  ERROR not_found

   -> LOOKUP <name>
   <- OK <name> <pid> <mq_address> <state> <slave|-> <start>  |  ERROR not_found

   -> SETSTATE <name> <state>
   <- OK  |  ERROR not_found

   -> LIST
   <- OK <n>
   <- <name> <pid> <mq_address> <state> <slave|-> <start>
   <- ...

   -> SUBSCRIBE <name>|*
   <- OK
   <- EVENT <kind> <name> <pid> <mq_address> <state> <slave_ip>|-
   <- PING            # every 5 s without an event

A dead local agent (its process no longer exists, or its pid was taken by
another process) is removed by ``LOOKUP`` and ``LIST``, and its name can be
taken again by ``REGISTER``: an agent killed and restarted under the same
name is accepted. An unknown pid (``-1``) is never declared dead.

``<start>`` is the start time of the process (field 22 of
``/proc/<pid>/stat``), recorded at registration; ``0`` when unknown. With
the pid, it recognises the registered process even if its pid is reused
(``AgentInfo::start``, see :doc:`fipa_management`). An agent on a slave
gives it itself, after its IP address: ``REGISTER <name> <pid> <mq_address>
<slave_ip> <start>``.

Compatibility with version 3.7.0: its AMS only reads the name after
``DEREGISTER``, so it handles ``DEREGISTER <name> failed <reason>`` as
``DEREGISTER <name>`` (the agent is removed, the reason is lost); likewise
it ignores ``<start>`` in ``REGISTER``. A 3.7.0 client ignores the
``<start>`` field of the answers. An unknown word after the name changes
nothing for the current AMS either.

``REGISTER_ENDPOINT`` does not replace the address of a live local agent held
by another process (``ERROR name_taken``); the agent itself, or the
replacement of a dead agent, is accepted. The AMS and DF servers wait for a
client's command five seconds at most, and refuse a line longer than 256 KiB.

Valid states: ``active`` | ``suspended`` | ``waiting`` | ``deleted``

Python example (test/script)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. code-block:: python

   import socket

   def ams(cmd):
       s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
       s.connect('/tmp/gagent_ams.sock')
       s.sendall((cmd + '\n').encode())
       data = b''
       s.settimeout(0.5)
       try:
           while True:
               chunk = s.recv(256)
               if not chunk: break
               data += chunk
       except: pass
       s.close()
       return data.decode().strip()

   print(ams('LIST'))
   print(ams('LOOKUP alice'))
   print(ams('SETSTATE alice suspended'))


DF - Directory Facilitator
--------------------------

The DF is the **service directory**. An agent publishes the services it
offers there; other agents can discover them by type or ontology.

Protocol (Unix socket ``/tmp/gagent_df.sock``)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. code-block:: text

   -> REGISTER <agent> <type> <svc_name> <language> <ontology> <protocol> <ownership>
   <- OK

   -> DEREGISTER <agent>
   <- OK

   -> SEARCH <type>
   <- OK <n>
   <- <agent> <type> <svc_name> <language> <ontology> <protocol> <ownership>
   <- ...

   -> SEARCH_ONT <type> <ontology>
   <- OK <n>
   <- ...

   -> SEARCH *
   <- OK <n>          # wildcard: returns every registered service
   <- ...

   -> SEARCH_PROP <type>|* <properties>
   <- OK <n>
   <- ...

   -> DEREGISTER_SERVICE <agent> <type> <svc_name>
   <- OK  |  ERROR not_found

   -> SUBSCRIBE <type>|*
   <- OK
   <- EVENT <kind> <service>
   <- PING            # every 5 s without an event

Use ``-`` for empty optional fields (ownership, protocol...).

``REGISTER`` then accepts three optional fields: ``<slave_ip>``,
``<properties>`` (``key=value&key=value``, special bytes as ``%XX``) and
``<lifetime_ms>``. Every service returned ends with its properties.

C++ integration (agent side)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. code-block:: cpp

   #include <gagent/platform/DFClient.hpp>

   // In setup():
   gagent::platform::DFClient df;
   df.registerService(
       agentId.getAgentName(),   // agent name
       "planning",               // service type
       "my-planner",             // service name
       "fipa-sl",                // language
       "logistics"               // ontology
   );

   // From any agent, look for a planner:
   auto services = df.search("planning");
   auto services = df.search("planning", "logistics");  // + ontology filter

Properties and lifetime
~~~~~~~~~~~~~~~~~~~~~~~

.. code-block:: cpp

   gagent::platform::ServiceInfo s;
   s.agentName = "r2d2"; s.type = "skill"; s.serviceName = "go-near";
   s.properties = {{"effect", "(near ?r ?obj)"}, {"room", "kitchen"}};
   df.registerService(s);            // until withdrawn or agent death
   df.registerService(s, 5000);      // expires after 5 s unless renewed

   auto r = df.searchByProperties("skill", {{"room", "kitchen"}});
   df.deregisterService("r2d2", "skill", "go-near");

Keys and values can be anything, spaces included. A filter requires exactly the
same value; ``"*"`` searches every type. Registering the same service again
(same fields, properties aside) replaces its properties and restarts its
lifetime.

For a freer criterion, ``searchIf()`` applies your own test to each service
(``unifies()`` here is yours):

.. code-block:: cpp

   auto r = df.searchIf("skill", [&](const gagent::platform::ServiceInfo& s) {
       auto e = s.properties.find("effect");
       return e != s.properties.end() && unifies(e->second, "(near ?r apple-1)");
   });


Being notified: AMSWatchBehaviour and DFWatchBehaviour
------------------------------------------------------

Two behaviours avoid polling the platform. The callback runs on the agent's
thread, in the order of the events.

.. code-block:: cpp

   #include <gagent/platform/PlatformWatch.hpp>
   using namespace gagent::platform;

   class Guard : public AMSWatchBehaviour {
   public:
       using AMSWatchBehaviour::AMSWatchBehaviour;
       void onAgentEvent(const AgentEvent& ev) override {
           if (ev.kind == "dead") std::cout << ev.agent.name << "\n";
       }
   };

   class Skills : public DFWatchBehaviour {
   public:
       explicit Skills(gagent::Agent* a) : DFWatchBehaviour(a, "skill") {}
       void onServiceEvent(const ServiceEvent& ev) override {
           std::cout << ev.kind << " " << ev.service.serviceName << "\n";
       }
   };

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Event
     - Meaning
   * - ``present``
     - Already registered when the subscription starts
   * - ``born`` / ``added``
     - Agent / service registered
   * - ``state`` / ``updated``
     - Agent suspended, waiting or woken / properties changed
   * - ``gone``
     - Agent deregistered, normal end
   * - ``dead``
     - Process died without deregistering, slave machine lost, or agent
       stopped by an exception (``ev.reason`` then gives its text)
   * - ``removed``
     - Service withdrawn, expired, or whose agent died
   * - ``reset``
     - Connection lost: forget what is known, the present state will follow

The platform checks processes four times a second: a death is announced in less
than a second, and the agent's services leave the DF. In a cluster, the platform
of each machine watches its own agents (twice a second) and tells the master; the
loss of a whole machine is detected when its heartbeats stop (15 s).

These behaviours need a platform and a thread: they are refused under
``SimExecutor`` (``std::logic_error``).


agentmanager - management CLI
-----------------------------

``agentmanager`` connects to the AMS and the DF to list and control
agents in real time.

Command reference
~~~~~~~~~~~~~~~~~

.. code-block:: bash

   agentmanager help                          # this help

   # Inspection
   agentmanager list                          # lists the agents (AMS)
   agentmanager watch                         # live, refreshed every 1 s
   agentmanager watch 500                     # refreshed every 500 ms
   agentmanager df search <type>              # looks for a service by type
   agentmanager df search <type> <ontology>   # + ontology filter

   # Control
   agentmanager kill    <name>                # deletes the agent
   agentmanager suspend <name>                # suspends (behaviours frozen)
   agentmanager wake    <name>                # wakes up

Output of ``agentmanager list``
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. code-block:: text

   [AMS] 3 agent(s)
   NOM                 PID     ADRESSE MQ        ÉTAT
   ----------------------------------------------------------
   alice               4521    /acl_alice        active       <- green
   bob                 4522    /acl_bob          active       <- green
   carol               4523    /acl_carol        suspended    <- yellow

States are coloured: green (active), yellow (suspended), cyan
(waiting), red (deleted). The column headers are printed in French
(``NOM`` = name, ``ADRESSE`` = address, ``ÉTAT`` = state).

``watch`` mode
~~~~~~~~~~~~~~

``agentmanager watch`` refreshes the screen continuously; it is handy in
a corner of tmux during a simulation:

.. code-block:: text

   gAgent - 14:32:07  (Ctrl+C pour quitter)

   Agents (3)
   NOM                 PID     ADRESSE MQ        ÉTAT
   ----------------------------------------------------------
   alice               4521    /acl_alice        active
   bob                 4522    /acl_bob          suspended
   carol               4523    /acl_carol        waiting

   Services DF (2)
   AGENT               TYPE            SERVICE             LANGAGE     ONTOLOGIE
   ------------------------------------------------------------------------------
   alice               planning        my-planner          fipa-sl     logistics
   bob                 translation     translator          fipa-sl     nlp

Controlling agents
~~~~~~~~~~~~~~~~~~

``kill``, ``suspend`` and ``wake`` get the agent PID from the AMS, then
send the matching POSIX RT signal:

.. list-table::
   :header-rows: 1
   :widths: 20 25 55

   * - Command
     - Signal
     - Effect
   * - ``kill``
     - ``SIG_AGENT_DELETE`` (SIGRTMIN+2)
     - AMS/DF deregistration + ``_exit(0)``
   * - ``suspend``
     - ``SIG_AGENT_SUSPEND`` (SIGRTMIN+4)
     - All behaviours freeze
   * - ``wake``
     - ``SIG_AGENT_WAKE`` (SIGRTMIN+5)
     - Behaviours resume

The signal is sent only if ``/proc`` confirms that the pid still belongs to
the registered process: same start time as at registration
(``fipa::sendAgentSignal()``, the rule of :doc:`fipa_management`). A pid
alone proves nothing: after the agent dies, it can be reused by an unrelated
process, which ``kill`` would stop in its place.

.. list-table::
   :header-rows: 1
   :widths: 34 66

   * - What ``/proc`` says
     - What ``agentmanager`` does
   * - same process, it expects the signal
     - the signal is sent; exit code 0
   * - same process, it does not expect this signal (it is not a gAgent
       agent)
     - ``suspend``, ``wake``: refused, the registration stays. ``kill``: the
       signal is sent, this is the registered process
   * - another start time (pid reused)
     - no signal; ``signal_withheld`` trace, reason ``pid-reused``; the agent
       is removed from the AMS (``dead`` event) and from the DF
   * - ``/proc`` unreadable, or start time unknown at registration
     - no signal; ``signal_withheld`` trace, reason ``pid-unverified``; the
       agent is removed from the AMS and from the DF

When the signal was not sent, ``agentmanager`` says why on its error output
(in French) and returns a non-zero exit code:

.. code-block:: text

   $ agentmanager kill alice
   [manager] alice (pid 4521) : ce pid est maintenant celui d'un autre processus ; aucun signal envoyé, agent retiré de l'AMS et du DF

For an agent on a slave, ``agentmanager`` writes ``KILL <pid>``,
``SUSPEND <pid>`` or ``WAKE <pid>`` to the control server of that slave. The
server applies the same rule: it looks for the pid among the agents the AMS
of the master registered from its machine, compares the start time, and
answers ``OK`` or ``ERROR <reason>``:

.. list-table::
   :header-rows: 1
   :widths: 30 70

   * - Answer
     - Meaning
   * - ``ERROR pid-reused``
     - the pid is held by another process; agent removed from the AMS and
       the DF of the master
   * - ``ERROR pid-unverified``
     - ``/proc`` unreadable or start time unknown; agent removed
   * - ``ERROR not-listening``
     - the registered process does not expect this signal (``SUSPEND``,
       ``WAKE``)
   * - ``ERROR not-registered``
     - no agent registered from this machine has this pid: the server never
       signals a process that is not an agent
   * - ``ERROR ams-unreachable``
     - the AMS of the master does not answer: nothing can be verified
   * - ``ERROR signal-failed``
     - sending the signal failed

In the first five cases, no signal is sent.


agentmonitor - UDP logs
-----------------------

``agentmonitor`` listens on UDP port 40013 and prints the messages sent
by ``sendMsgMonitor()`` from each agent.

.. code-block:: bash

   ./agentmonitor [--ip 127.0.0.1] [--port 40013]

.. code-block:: text

   [Monitor] écoute sur 127.0.0.1:40013
   00000001 : alice -> Start agent PID : 4521
   00000002 : bob -> Start agent PID : 4522
   00000003 : alice -> my log message
   00000004 : alice -> Stop agent PID : 4521

From agent code:

.. code-block:: cpp

   sendMsgMonitor("computation finished in 42ms");
   // -> "00000005 : alice -> computation finished in 42ms"


Environment socket
------------------

In addition to the AMS and the DF, the ``Environnement`` exposes its
visual agents through a separate Unix socket (``/tmp/gagent_env.sock``).

This socket is started automatically by
``AgentCore::initEnvironnementSystem()`` in the child process.

Protocol (Unix socket ``/tmp/gagent_env.sock``)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. code-block:: text

   -> GET_AGENTS
   <- {"width":600,"height":300,"agents":[{"id":"...","name":"...","x":0.0,...}]}

   -> GET_NSAP
   <- {"count":1,"snaps":[{"seq":0,"timestamp":"2026-03-23T14:00:00.000"}]}

C++ integration
~~~~~~~~~~~~~~~

.. code-block:: cpp

   #include <gagent/platform/EnvClient.hpp>

   gagent::platform::EnvClient env;
   std::string json_agents = env.getAgents();
   std::string json_nsap   = env.getNsap();

The path follows ``GAGENT_INSTANCE`` (``/tmp/gagent_<instance>_env.sock``).
Writes, queries, subscriptions: see :doc:`../api/env`.

Web visualization
~~~~~~~~~~~~~~~~~

``agentview`` queries this socket to build the SVG page.
See :doc:`visualization` for the full documentation.


Degraded mode
-------------

If ``agentplatform`` is not running, agents still work:

- Behaviours run normally
- ``agentStatus`` stays ``AGENT_INITED`` (no move to ``AGENT_ACTIVE``)
- ``AMSClient`` and ``DFClient`` return silently, without a fatal error
- A warning is printed on ``stderr``:

.. code-block:: text

   [AMSClient] plateforme non disponible, agent alice non enregistré

Discovery functions (``lookup``, ``df.search``) return empty results.

Likewise, if the Environnement is not running, ``EnvClient::getAgents()``
returns an empty string and ``agentview`` shows the empty canvas with
the ``env offline`` status.
