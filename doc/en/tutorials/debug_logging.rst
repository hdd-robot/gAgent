21 - Logging and debugging
==========================

Debugging a multi-agent system is harder than debugging a classic
program: several processes run in parallel, messages flow
asynchronously, and a problem can come from timing, a lost message, or
an unexpected state. gAgent provides several tools to understand what is
going on.

The two logging modes
---------------------

gAgent has two independent logging systems:

.. list-table::
   :widths: 20 30 50
   :header-rows: 1

   * - Mode
     - Enabled by
     - Format
   * - **Text**
     - Always on (stdout)
     - ``2026-03-24 14:32:05.123 [INFO ] message``
   * - **JSON Lines**
     - Variable ``GAGENT_LOG=file.jsonl``
     - One JSON object per line (structured, filterable)

JSON Lines mode is the one to use to analyse a problem seriously. Text
mode is enough for logs during development.

Enabling JSON logs
------------------

.. code-block:: bash

   GAGENT_LOG=gagent.jsonl ./build/my_simulation

Every ACL message sent or received, every agent start/stop, every state
transition is recorded automatically. If ``GAGENT_LOG`` is not set, no
file is created (no overhead in production).

What is recorded automatically
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. list-table::
   :widths: 25 75
   :header-rows: 1

   * - Event
     - Content
   * - ``agent_start``
     - Agent name + PID at start-up
   * - ``agent_stop``
     - Agent name + PID when stopping
   * - ``agent_lifecycle``
     - State transitions: ``active``, ``suspended``, ``waiting``...
   * - ``acl_send``
     - Sender, receiver, performative, conversation_id, content (120 characters max)
   * - ``acl_recv``
     - Same, on reception

Example of a JSON log:

.. code-block:: json

   {"ts":"2026-03-24T14:32:05.001Z","event":"agent_start","agent":"coordinator","pid":"12347"}
   {"ts":"2026-03-24T14:32:05.012Z","event":"acl_send","from":"coordinator","to":"carrier-a","perf":"cfp","conv":"cnp-coord-75727","content":"delivery Paris->Lyon"}
   {"ts":"2026-03-24T14:32:05.045Z","event":"acl_recv","to":"carrier-a","from":"coordinator","perf":"cfp","conv":"cnp-coord-75727","content":"delivery Paris->Lyon"}
   {"ts":"2026-03-24T14:32:05.089Z","event":"acl_send","from":"carrier-a","to":"coordinator","perf":"propose","conv":"cnp-coord-75727","content":"95"}

Adding your own events
----------------------

You can emit your own JSON lines from any agent or behaviour:

.. code-block:: cpp

   #include <gagent/utils/Logger.hpp>

   // Macro (recommended)
   LOG_JSON("decision",
       {"agent",  "coordinator"},
       {"winner", best_candidate},
       {"price",  std::to_string(best_price)}
   );

   // Classic text log
   LOG_INFO("decision taken: " + best_candidate);
   LOG_WARNING("no proposal received");

Available levels: ``LOG_DEBUG``, ``LOG_INFO``, ``LOG_WARNING``,
``LOG_ERROR``, ``LOG_CRITICAL``.

Analysing logs with jq
----------------------

``jq`` is the reference tool to query JSON Lines files.

**Following messages in real time:**

.. code-block:: bash

   tail -f gagent.jsonl | jq .

**Seeing all the messages of a conversation:**

.. code-block:: bash

   jq 'select(.conv == "cnp-coord-75727")' gagent.jsonl

**Rebuilding the timeline of an agent:**

.. code-block:: bash

   jq 'select(.agent == "coordinator" or .from == "coordinator" or .to == "coordinator")' gagent.jsonl

**Counting messages by performative:**

.. code-block:: bash

   jq -r '.perf // empty' gagent.jsonl | sort | uniq -c | sort -rn

.. code-block:: text

      8 inform
      4 cfp
      4 propose
      2 accept-proposal
      1 reject-proposal

**Detecting timeouts** (messages sent without an answer):

.. code-block:: bash

   # List the CFPs without a matching PROPOSE
   jq 'select(.event=="acl_send" and .perf=="cfp") | .conv' gagent.jsonl

Then check that there is a ``propose`` for each ``conv``.

Common debugging strategies
---------------------------

**Problem: an agent never receives a message**

1. Check that the agent calls ``acl_bind("name")`` in ``setup()``
   before any ``acl_receive()``.
2. Check in the logs that an ``acl_send`` to this name was emitted.
3. Check that the name in ``acl_send("name", ...)`` is identical to the
   name in ``acl_bind("name")`` and ``acl_receive("name", ...)``.

**Problem: messages arrive in the wrong order**

Agents are parallel processes - the execution order is not guaranteed.
Use ``conversation_id`` values to correlate exchanges, and timeouts to
handle cases where a message is late.

**Problem: an agent hangs**

.. code-block:: bash

   # See the state of all agents
   ./bin/agentmanager watch

If an agent has been in the ``waiting`` state for a long time, it is
probably blocked on an ``acl_receive()`` with no incoming message.
Check:

- That the sender did send its message (``acl_send`` in the logs).
- That the ``acl_receive()`` timeout is long enough.
- That the agent names match on both sides.
- That the message is not waiting in the default queue: a message that
  arrived but was claimed by no behaviour is traced as
  ``acl_unclaimed`` in the JSON log. Then check the ``claim()`` rules
  of the behaviour that was supposed to receive it (conversation-id,
  protocol, performative).

**Problem: messages lost at start-up**

This is the *slow joiner* problem: an agent sends a message before the
receiver has had time to bind its socket. Solution: call
``acl_bind("name")`` at the very beginning of ``setup()``, even before
adding behaviours.

.. code-block:: cpp

   void setup() override {
       acl_bind("my-agent");   // <- first
       addBehaviour(new MyBehaviour(this));
   }

Using agentmanager as well
--------------------------

During execution, ``agentmanager watch`` gives you a real-time view of
the agents and their state. Combine it with the JSON logs for a
complete picture:

.. code-block:: bash

   # Terminal 1 - real-time logs
   tail -f gagent.jsonl | jq 'select(.event | startswith("acl"))'

   # Terminal 2 - state of the agents
   ./bin/agentmanager watch 500

   # Terminal 3 - your simulation
   GAGENT_LOG=gagent.jsonl ./build/my_simulation
