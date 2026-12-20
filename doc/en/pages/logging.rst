Structured logging (JSON Lines)
===============================

gAgent has two independent and complementary logging systems:

.. list-table::
   :header-rows: 1
   :widths: 18 32 50

   * - Mode
     - Enabled by
     - Format
   * - **Text**
     - always on (stdout)
     - ``YYYY-MM-DD HH:MM:SS [LVL] msg``
   * - **JSON Lines**
     - ``GAGENT_LOG_DIR`` or ``GAGENT_LOG`` variable
     - one JSON object per line

The JSON log is meant to follow an error from one agent to another: every
line says which process wrote it and when, every ACL message carries an
identifier found at both the send and the receive, and the ``gagent-trace``
tool merges the logs and looks for what went wrong. The format also suits
**ELK** (Elasticsearch/Kibana) or **Grafana/Loki**. The list of events and
their fields is on the :doc:`log_events` page.

Enabling it
-----------

.. code-block:: bash

   # One file per process: logs/<agent>-<pid>.jsonl
   GAGENT_LOG_DIR=logs ./my_application

   # One file for every process
   GAGENT_LOG=gagent.jsonl ./my_application

.. list-table::
   :header-rows: 1
   :widths: 25 75

   * - Variable
     - Effect
   * - ``GAGENT_LOG_DIR``
     - Directory (created when needed) where each process writes its own
       file: ``<agent>-<pid>.jsonl``, or ``<program>-<pid>.jsonl`` while the
       process has no agent (the program that starts the agents, a
       simulation). This is the recommended mode.
   * - ``GAGENT_LOG``
     - One file, shared by every process. With several processes, a very
       long line may be written in several pieces and get mixed with the
       line of another process: prefer ``GAGENT_LOG_DIR``.
   * - ``GAGENT_RUN``
     - Name of the run: it becomes the ``run`` field of every line (see
       "Context"). No effect when JSON is not active.

When both are set, ``GAGENT_LOG_DIR`` wins. In code,
``Logger::setJsonDir(dir)`` and ``Logger::setJsonFile(file)`` do the same,
and ``setJsonSink(&stream)`` sends the lines to a stream (tests, trace of a
simulation).

Each line is written in one call, with no buffer: if a process stops
abruptly, everything it wrote until then is in its file.

With none of these variables, ``LOG_JSON`` does nothing and does not even
compute its fields. They are read at the first ``LOG_JSON`` of the process:
a ``setenv()`` at the start of ``main()`` is taken into account.

Line format
-----------

Each line is a self-contained JSON object (JSON Lines / NDJSON). It always
starts with the same envelope, in the same order:

.. code-block:: json

   {"schema":1,"ts":"2026-03-24T10:00:00.123Z","mono_us":81234567,"seq":12,"agent":"alice","pid":4242,"level":"info","event":"acl_send","from":"alice","to":"bob","perf":"request","conv":"cnp-alice-75727","msg":"m39u-186jwkq-7","content":"compute-plan"}

.. list-table::
   :header-rows: 1
   :widths: 15 85

   * - Field
     - Description
   * - ``schema``
     - Format number of the line: ``1``. It will change if an envelope
       field changes meaning.
   * - ``ts``
     - UTC ISO 8601 timestamp with milliseconds
       (``YYYY-MM-DDTHH:MM:SS.mmmZ``); in simulation, the virtual time
       counted from 1970.
   * - ``vt_us``
     - Virtual time in microseconds (number). Only in simulation.
   * - ``mono_us``
     - Monotonic clock of the machine, in microseconds (number): it never
       goes back, even when the machine's time is corrected. Use it to
       measure a duration between two lines of one process. Absent in
       simulation.
   * - ``seq``
     - Number of the line within its process (number), from 0: a gap means
       lines are missing.
   * - ``agent``
     - Agent that writes the line: the agent of the process. Absent when
       the process has no agent (the program that starts the agents, a
       simulation). The agent an event is about is in its ``subject``
       field.
   * - ``pid``
     - Process that wrote the line (number). Absent in simulation.
   * - ``level``
     - ``debug``, ``info``, ``warning``, ``error`` or ``critical``.
   * - ``event``
     - Name of the event (see :doc:`log_events`).

Then come the context fields (see below), then those of the event. Numbers
and booleans are written as such (``"size":1024``, ``"ok":true``), the rest
as text. Numbers always have a decimal point, whatever the locale of the
program.

A line is always valid JSON, in UTF-8: a byte that is not UTF-8 (a binary
content, a text in another encoding) is replaced by the U+FFFD character,
and no field name appears twice.

In simulation (``SimExecutor``), the line holds nothing that depends on the
machine or the run: no ``pid``, no ``mono_us``, and ``seq`` restarts at 0 at
each ``setJsonSink()``. The same seed therefore gives the same trace, byte
for byte.

Following a message: the ``msg`` field
--------------------------------------

When it is sent, every ACL message gets a unique identifier, carried by the
``:X-gagent-msg-id`` parameter (see :ref:`acl-user-parameters`): it travels
with the message, over ZeroMQ and in simulation alike. It is short:
``m<pid>-<random>-<number>``, in base 36. The ``acl_send``,
``acl_recv`` and ``acl_drop`` lines give it in the ``msg`` field, with
``conv`` (the conversation) and, when they exist, ``reply_with`` and
``in_reply_to``.

.. code-block:: json

   {"schema":1,"ts":"...","mono_us":81234567,"seq":12,"agent":"alice","pid":4242,"level":"info","event":"acl_send","from":"alice","to":"bob","perf":"request","conv":"req-alice-1","msg":"m39u-186jwkq-7","content":"add(3,4)"}
   {"schema":1,"ts":"...","mono_us":81236011,"seq":5,"agent":"bob","pid":4250,"level":"info","event":"acl_recv","to":"bob","from":"alice","perf":"request","conv":"req-alice-1","msg":"m39u-186jwkq-7","content":"add(3,4)"}

A send whose ``msg`` appears in no ``acl_recv`` never arrived. A message
that already carries an identifier keeps it; a message received without one
(another FIPA platform) is accepted, with an empty ``msg``.
``ACLMessage::getMessageId()`` returns the identifier of a received message;
a reply made by ``createReply()`` gets its own when it is sent.

.. _log-blobs:

Whole contents
--------------

The content of a message is written whole. With ``GAGENT_LOG_DIR``, a value
over 64 KiB is written apart, once, in ``<dir>/blobs/<hash>``, and the line
keeps two fields in its place:

.. code-block:: json

   {"...":"...","event":"acl_send","msg":"m39u-186jwkq-8","content_blob":"a871e3d728329333","content_size":70000}

``content_blob`` is the name of the file, ``content_size`` the size in
bytes. The file is written under a temporary name, then renamed: a file of
``blobs/`` is always whole. With ``GAGENT_LOG`` or a stream, everything
stays in the line.

.. warning::

   With ``GAGENT_LOG`` (a single file) and several processes, a very long
   line, such as a content of several tens of kilobytes, may be written in
   several pieces and get mixed with the line of another process. These
   lines are then unreadable (``gagent-trace`` counts them). With
   ``GAGENT_LOG_DIR``, each process has its own file: this does not happen.
   It is the recommended mode.

Text log in the JSON log
------------------------

When JSON is active, ``LOG_WARNING``, ``LOG_ERROR`` and ``LOG_CRITICAL``
also write a JSON line, event ``log``:

.. code-block:: json

   {"schema":1,"ts":"...","mono_us":81300000,"seq":13,"agent":"alice","pid":4242,"level":"error","event":"log","source":"setup","message":"unreadable configuration file"}

Using it from C++ code
----------------------

The ``LOG_JSON`` macro is available by including ``Logger.hpp``:

.. code-block:: cpp

   #include <gagent/utils/Logger.hpp>

   // In a Behaviour or an Agent
   LOG_JSON("my_event",
       {"subject", "bob"},                // the agent the event is about
       {"detail", some_string},           // text
       {"count",  n},                     // number
       {"ok",     true},                  // boolean
       gagent::LogField::raw("args", json_text),        // JSON already formed
       gagent::LogField::ifSet("note", maybe_empty));   // left out when empty

``LOG_JSON_WARNING`` and ``LOG_JSON_ERROR`` write the same line at level
``warning`` or ``error``. The fields are computed only when JSON is active.
The ``agent`` field of the envelope is always the agent of the process: to
name another agent, use ``subject``. A field named like an envelope or
context field is written with a leading underscore (``_pid``, ``_agent``);
a name already in the line gets a number (``k_2``). ``LogField::raw()``
expects JSON: a text that is not JSON is written as a text.

Existing code compiles unchanged: ``{"count", std::to_string(n)}`` still
writes a text. Direct call on the singleton:

.. code-block:: cpp

   gagent::Logger::getInstance().logJson("my_event", {
       {"key", "value"},
   });
   gagent::Logger::getInstance().logJson(gagent::LogLevel::WARNING, "my_event", {
       {"key", "value"},
   });

Context
~~~~~~~

``Logger::setContext()`` adds fields to every line of the process, right
after the envelope: the name of the experiment, the trial number...

.. code-block:: cpp

   gagent::Logger::setContext({{"run", "2026-12-20-a"}, {"trial", 3}});

Agents started afterwards (``init()``) inherit the context. A new call
replaces it; an empty list removes it.

To link the logs of programs started separately (the platform, the
application, a tool), set the ``GAGENT_RUN`` variable in their environment:
its value becomes the ``run`` field of all their lines, right after the
envelope, with no change to the code.

.. code-block:: bash

   export GAGENT_RUN=trial-2026-12-20-a GAGENT_LOG_DIR=logs
   ./agentplatform &
   ./my_application
   jq 'select(.run=="trial-2026-12-20-a")' logs/*.jsonl

A ``run`` set by ``setContext()`` replaces the one from ``GAGENT_RUN``: what
the program says itself wins over its environment.

Secrets
~~~~~~~

A value that must never be written (API key, token, password) is declared:

.. code-block:: cpp

   gagent::Logger::hideSecret(api_key);

From then on, wherever it appears in a text of the JSON log (a value, or a
text inside a ``LogField::raw()``) or in a line of the text log, it is
replaced by ``***``. Numbers and booleans are never changed: declaring
``8080`` does not touch ``"port":8080``. Declare it before starting the
agents, which inherit the list. Only declared values are hidden: a key
written in another form (encoded, cut) is not.

One case is automatic, that of the variables given to a Python script:
``PythonBehaviour`` (at its start) and ``llm::PythonModel`` (at its
construction) declare the value of every variable of their configuration
(``PythonConfig::env``, ``PythonModelConfig::env``) whose name contains
``KEY``, ``TOKEN``, ``SECRET`` or ``PASSWORD`` (upper or lower case), for
instance ``OPENAI_API_KEY``. The variables of the rest of the environment
are not looked at. To do the same with your own variables:

.. code-block:: cpp

   gagent::Logger::hideSecretVariables(my_variables);   // std::map<std::string, std::string>
   bool secret = gagent::Logger::isSecretName("DB_PASSWORD");   // true

Reading the logs: ``gagent-trace``
----------------------------------

``gagent-trace`` (Python, standard library only) is installed in ``bin/``;
from the sources, ``python/gagent-trace`` or ``python3 -m gagent_py.trace``.
Each command takes one or more directories or ``.jsonl`` files. Its
messages are in French.

.. list-table::
   :header-rows: 1
   :widths: 38 62

   * - Command
     - Effect
   * - ``gagent-trace merge logs/``
     - Every line, from every process, in time order (``-o file`` to write
       them to a file). The order of each process is kept, and a receive
       never comes before the send of the same message, even when two
       machines do not agree on the time. Within the same millisecond,
       ``mono_us`` settles the order of two processes of one machine.
   * - ``gagent-trace conv <id> logs/``
     - One conversation from end to end: its sends, receives and losses,
       one readable line each (``--json``: the lines as they are;
       ``--full``: whole contents).
   * - ``gagent-trace check logs/``
     - What went wrong (see below). Exit status 0 when nothing is reported,
       1 otherwise; ``--json`` for a result a program can read.
   * - ``gagent-trace seq logs/``
     - Sequence diagram of the messages, as text; ``--format mermaid`` for
       Mermaid; ``--conv <id>`` for one conversation.

``check`` reports:

- messages sent and never received (an ``acl_send`` whose ``msg`` is in no
  ``acl_recv`` nor ``acl_drop``);
- requests left unanswered (``request``, ``query-if``, ``query-ref``,
  ``cfp``, ``propose``, ``subscribe``, ``request-when``,
  ``request-whenever``: no message from the receiver of the request in the
  same conversation, nor in reply to its ``reply_with``; the answer of
  another participant does not count);
- dropped messages (``acl_drop``);
- exceptions in a behaviour (``behaviour_exception``);
- signals not sent (``signal_withheld``);
- the other lines of level ``error`` or ``critical``.

A message sent to a process whose log is not in the directory (an agent on
another machine, for instance) is reported as never received: gather the
logs of every machine before running ``check``.

.. code-block:: text

   $ gagent-trace seq logs/ --conv req-alice-1
        alice           bob
          |-- request -->|
          |<-- inform ---|
          |              |

In a diagram, ``x`` marks a dropped message and ``?`` a message never
received.

Analysis with jq
--------------------

.. code-block:: bash

   # Follow messages in real time
   tail -f gagent.jsonl | jq .

   # Filter the sends of one conversation
   jq 'select(.event=="acl_send" and .conv=="cnp-alice-75727")' gagent.jsonl

   # Count messages by performative
   jq -r '.perf' gagent.jsonl | sort | uniq -c | sort -rn

   # What an agent wrote, and what is about it
   jq 'select(.agent=="alice" or .subject=="alice")' gagent.jsonl

   # Warnings and errors, every process together
   cat logs/*.jsonl | jq 'select(.level!="info")'

ELK / Grafana Loki integration
------------------------------

The JSON Lines format is natively supported by **Filebeat**:

.. code-block:: yaml

   # filebeat.yml (excerpt)
   filebeat.inputs:
     - type: log
       paths: ["/var/log/gagent/*.jsonl"]
       json.keys_under_root: true
       json.add_error_key: true

   output.elasticsearch:
     hosts: ["localhost:9200"]

For **Grafana Loki** with Promtail:

.. code-block:: yaml

   # promtail-config.yml (excerpt)
   scrape_configs:
     - job_name: gagent
       static_configs:
         - targets: [localhost]
           labels:
             job: gagent
             __path__: /var/log/gagent/*.jsonl
       pipeline_stages:
         - json:
             expressions:
               event: event
               agent: agent
               perf: perf
