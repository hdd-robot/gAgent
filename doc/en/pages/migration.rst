Migrating from gAgent 1.x to 2.0
================================

gAgent 2.0 changes the **execution model** inside the process of an
agent; it does not change how agents are started, the protocols, or the
format of messages and logs. Most programs compile and run as they are.
This page lists what changes and what to do.

What does not change
--------------------

- One process per agent: ``ag.init()`` still calls ``fork()``;
  ``AgentCore::initAgentSystem()`` / ``syncAgentSystem()`` are unchanged.
- ``agentmanager``, the ``SIG_AGENT_*`` signals, the AMS, the DF,
  migration (``doMove``).
- The public API of the Request, Contract Net and Subscribe-Notify
  protocols (constructors, ``handleInform``, ``prepareProposal``...
  callbacks).
- The FIPA ACL format of messages and the format of JSON lines (new
  events are added).

What changes
------------

One agent thread instead of one thread per behaviour
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

In 1.x, each behaviour had its own thread. In 2.0, **a single thread**
runs the agent's behaviours one at a time: ``action()`` must no longer
block.

.. list-table::
   :widths: 45 55
   :header-rows: 1

   * - 1.x
     - 2.0
   * - ``auto m = acl_receive("bob", 5000);`` in ``action()``
     - ``listen("bob");`` + ``claim(...)`` once, then
       ``if (auto m = receive()) {...} else block();``
   * - ``std::this_thread::sleep_for(d);``
     - ``block(d);`` (woken up at the deadline) or ``WakerBehaviour``
   * - busy-wait loop on a condition
     - ``block();`` then ``restart()`` from the behaviour that changes the
       condition
   * - long computation in ``action()``
     - ``runAsync(f)`` then ``block()``; the result arrives on the agent
       thread

**Without rewriting**: wrap the blocking behaviour.

.. code-block:: cpp

   // 1.x
   addBehaviour(new MyOldBehaviour(this));
   // 2.0: same behaviour as before, in its own thread
   addThreadedBehaviour(new MyOldBehaviour(this));

An old behaviour that is **not** wrapped still works - ``acl_receive()``
and ``transport().receive()`` read the default queue of the agent's
mailbox - but it blocks the agent's other behaviours while it waits. This
makes no difference for an agent with a single behaviour.
``PythonBehaviour`` is wrapped automatically.

Reception: no more messages lost between behaviours
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

In 1.x, an agent hosting several protocols under the same name lost
messages; the workaround was one name per protocol (``bob-req``,
``bob-cnp``). In 2.0, a mailbox routes each message to the behaviour that
claims it (conversation-id, then protocol, then performative). The
workaround is no longer needed; it remains valid.

Provided behaviours
^^^^^^^^^^^^^^^^^^^

.. list-table::
   :widths: 30 70
   :header-rows: 1

   * - Class
     - Change
   * - ``WakerBehaviour(ag, n)``
     - ``n`` is a delay in milliseconds (in 1.x, ``n`` calls of about
       1 ms of busy waiting each: same order of magnitude, without using
       CPU).
   * - ``TickerBehaviour(ag, p)``
     - absolute schedule (start + k x p), without drift; a tick late by
       one period or more is skipped and traced (``tick_overrun``).
   * - ``CyclicBehaviour``
     - unchanged; if it has nothing to do, call ``block()`` so as not to
       use CPU.

Protocols
^^^^^^^^^

- ``tick_ms`` (``RequestParticipant``) and ``poll_ms``
  (``SubscribeParticipant``) are now the **maximum wait** between two
  calls to ``action()`` without a message (before: socket read timeout).
  A subclass that overrides ``action()`` and counts its calls keeps
  working.
- Conversation ids get a counter: ``req-<name>-<pid>-<n>`` (before:
  ``req-<name>-<pid>``). Adapt any regular expression that relied on the
  old form.
- New: ``SubscribeInitiator::cancel()``, and the FIPA Propose protocol
  (``ProposeInitiator`` / ``ProposeResponder``).

End of an agent
^^^^^^^^^^^^^^^

- ``doDelete()`` called from a behaviour finishes the current action,
  then calls ``takeDown()`` before exiting (in 1.x: immediate exit,
  without ``takeDown()``).
- The last messages sent before exiting are delivered (in 1.x, they could
  be lost). The trade-off: an agent that ends with a message addressed to
  an absent receiver waits for up to 2 s.

PythonBehaviour
^^^^^^^^^^^^^^^

- It is cooperative: the agent no longer waits for the script (in 1.x,
  ``action()`` blocked for up to 5 s, and a slower reply was attributed
  to the next event).
- Protocol v2: one identifier per event, list of actions, spontaneous
  actions, per-request timeout. ``gagent_py`` speaks it on its own; a
  script that writes the v1 protocol itself is still accepted, with a
  warning.
- The default interpreter is ``python3`` from the ``PATH`` (before:
  ``/usr/bin/python3``). For a venv or conda: ``PythonConfig::python``.
- Default timeout: 30 s per event (before: 5 s).

Custom transports
^^^^^^^^^^^^^^^^^

A transport that implements ``ITransport`` works unchanged: the mailbox
calls ``receive()`` from a thread of its own. To remove that thread,
implement ``bindPush(name, deliver)`` (push delivery), as
``ZmqTransport`` and ``MockTransport`` do.

Unit tests with ``MockTransport``
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

``MockTransport`` now delivers messages **synchronously** into the
receiver's mailbox. Tests that drive behaviours by hand (``onStart()``,
``action()``) work as before. For a test in virtual time, add the agents
to a ``SimExecutor`` (see the :doc:`../tutorials/simulation` tutorial).

ABI
^^^

The ``Agent`` and ``Behaviour`` classes have changed: recompile programs
linked to ``libgagent.so``.

New features
------------

- **Reproducible simulation**: ``SimExecutor`` and ``SimTransport``
  (virtual time, delays, losses, seed; same seed -> same trace) -
  :doc:`../tutorials/simulation` tutorial.
- ``runAsync`` for long computations, ``ThreadedBehaviour`` for blocking
  code.
- Clocks (``gagent::time``), reproducible generator and distributions
  (``gagent::random``, ``gagent::laws``).
- Log events: ``acl_unclaimed``, ``acl_drop``, ``async_start``,
  ``async_end``, ``tick_overrun``, ``sim_livelock``.
- Build: ``-DGAGENT_SANITIZE=thread|address|undefined``.
- **LLM agents**: ``LlmAgent`` (LLM agent by inheritance), tools
  (``tools::ToolRegistry``) and guard (``IActionValidator``),
  ``gagent_py.llm`` providers (Anthropic, OpenAI, Ollama), recording and
  replay of exchanges - :doc:`python_agent`, :doc:`../tutorials/llm_outils`
  tutorial. Log events: ``tool_call``, ``tool_result``,
  ``action_validated``, ``action_rejected``; in ``llm_request``,
  ``llm_timeout`` and ``llm_replay_miss``, the request type is in
  ``kind``.

Detailed list: ``CHANGELOG.md``.
