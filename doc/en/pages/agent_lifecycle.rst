Agent life cycle
================

Each gAgent agent follows a life cycle compliant with the **FIPA Agent
Management** specification (FIPA SC00023J). The cycle has nine states;
transitions between them are triggered either by the agent itself, or
by an external signal from another process.

States
------

.. list-table::
   :header-rows: 1
   :widths: 15 10 75

   * - Constant
     - Value
     - Description
   * - ``AGENT_UNKNOWN``
     - 0
     - Initial state before construction. The agent does not exist yet.
   * - ``AGENT_CREATED``
     - 1
     - The C++ object is built and the ``AgentID`` (random 8-character identifier) is generated.
   * - ``AGENT_INITED``
     - 2
     - ``init()`` has been called. The child process has been created (``fork()``) and the internal threads start. The agent is not yet registered with the AMS.
   * - ``AGENT_ACTIVE``
     - 3
     - The agent is registered with the AMS. Its ``Behaviour`` objects run (cooperatively, on the agent thread). This is the normal working state.
   * - ``AGENT_SUSPENDED``
     - 4
     - All behaviours are frozen. The agent stays in memory but runs nothing. It can be reactivated with ``doActivate()``.
   * - ``AGENT_WAITING``
     - 6
     - Temporary pause, typically while waiting for a message or a resource. Can be woken up with ``doWake()``.
   * - ``AGENT_WAKING``
     - 8
     - Transient state between WAITING and ACTIVE: behaviours resume, the agent becomes active again.
   * - ``AGENT_TRANSIT``
     - 5
     - The agent migrates to another station (Phase 2). All its behaviours are suspended during the migration.
   * - ``AGENT_DELETED``
     - 7
     - The agent has finished its work, deregistered from the AMS and the DF, and its process has called ``_exit(0)``.

State diagram
-------------

.. figure:: /figures/lifecycle-states.svg
   :align: center

Transitions and methods
-----------------------

.. list-table::
   :header-rows: 1
   :widths: 30 20 50

   * - Method / Signal
     - Transition
     - POSIX RT signal sent (if external)
   * - ``doActivate()``
     - -> ACTIVE
     - ``SIG_AGENT_ACTIVE`` (``SIGRTMIN+3``)
   * - ``doSuspend()``
     - -> SUSPENDED
     - ``SIG_AGENT_SUSPEND`` (``SIGRTMIN+4``)
   * - ``doWait()``
     - -> WAITING
     - ``SIG_AGENT_WAIT`` (``SIGRTMIN+6``)
   * - ``doWake()``
     - -> WAKING -> ACTIVE
     - ``SIG_AGENT_WAKE`` (``SIGRTMIN+5``)
   * - ``doMove()``
     - -> TRANSIT
     - ``SIG_AGENT_TRANSIT`` (``SIGRTMIN+7``)
   * - ``doDelete()``
     - -> DELETED
     - ``SIG_AGENT_DELETE`` (``SIGRTMIN+2``)

Transitions are **local** if the method is called from inside the agent
process, or **by signal** if it is called from outside (parent process
or another agent).

Full execution cycle
--------------------

This is exactly what happens when ``agent.init()`` is called:

.. code-block:: text

   [PARENT]  agent.init()
               +- fork()
               +- returns immediately

   [CHILD]   _init()
               +- agentStatus = INITED
               +- gagent-signals thread: listener_extern_signals_Thread()
               |             +- receives SIG_AGENT_* and forwards them to
               |                the agent thread with post()
               +- AMSClient::registerAgent()      > agentStatus = ACTIVE
               +- acl_bind / acl_receive / acl_unlink redirected
               |  to the agent's mailboxes
               |
               +- setup()                         < to implement: addBehaviour(...)
               |
               +- RealExecutor::run()             < this thread = agent thread
               |     loop: pending commands (post), then one action()
               |     of a ready behaviour; otherwise wait for a wake-up
               |     (message, deadline, restart, end of runAsync)
               |     each behaviour: onStart(), action()., onEnd()
               |
               +- stopMailboxes()                 # no more delivery
               +- takeDown()                      < to implement: cleanup
               |
               +- finalizeAndExit()
                     +- AMSClient::deregisterAgent()
                     +- DFClient::deregisterAgent()
                     +- mq_unlink(/{8-char-id})     # closes the control queue
                     +- acl_flush()                  # delivers pending messages
                     |                               # (zmq_ctx_term, linger 2 s)
                     +- _exit(0)

Suspending and resuming behaviours
----------------------------------

``doSuspend()`` / ``doWait()`` (or the matching signal) post a command
that the agent thread applies between two ``action()`` calls: no
behaviour runs any more, but messages keep arriving in the mailboxes.
``doActivate()`` / ``doWake()`` resume execution. An action in progress
is never interrupted.

RT signals and concurrency
--------------------------

POSIX real-time signals (``SIGRTMIN+2`` to ``SIGRTMIN+7``) are caught
in a dedicated thread (``listener_extern_signals_Thread``) through
``boost::asio::signal_set``. This guarantees that they do not disturb
behaviours while they run.

.. warning::

   ``doDelete()`` called **locally** (from the agent's own process) sends
   no signal: the current action finishes, then the agent calls
   ``takeDown()`` and exits with ``_exit(0)``. This avoids an endless
   loop: sending ``SIGTERM`` to itself would trigger the signal handler,
   which would send ``SIGTERM`` to the whole process group.

FIPA registration
-----------------

Since version 0.9, registration with the platform is automatic if
``agentplatform`` is running. Just start the daemon before the agents:

.. code-block:: bash

   # Terminal 1 - start the platform
   ./agentplatform

   # Terminal 2 - start your application
   ./my_agent_app

If the platform is not available, agents run in **degraded mode**:
behaviours run normally, but ``agentStatus`` stays ``AGENT_INITED`` and
discovery functions (lookup, DF search) are not available.

To check the state of the running platform:

.. code-block:: bash

   # In the agentplatform terminal, type:
   dump

   # Example output (the platform prints in French):
   # [AMS] registre (2 agents) :
   #   alice  pid=4521  addr=ipc:///tmp/acl_alice  état=active
   #   bob    pid=4522  addr=ipc:///tmp/acl_bob    état=active
   # [DF] annuaire (1 service(s)) :
   #   my-planner  type=planning  agent=alice  ontologie=logistics
