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
     - ``GAGENT_LOG`` variable
     - one JSON object per line

The JSON Lines mode is designed to be ingested by tools such as
**ELK** (Elasticsearch/Kibana) or **Grafana/Loki**.

Enabling it
-----------

Set the ``GAGENT_LOG`` environment variable to the path of the output
file before starting the application:

.. code-block:: bash

   GAGENT_LOG=gagent.jsonl ./build/tests/test_subscribe_notify

   # or for a demo
   GAGENT_LOG=/var/log/gagent/events.jsonl ./build/examples/demo_visualization

If ``GAGENT_LOG`` is not set, ``logJson()`` calls are no-ops
(no overhead in production).

Line format
-----------

Each line is a self-contained JSON object (JSON Lines / NDJSON):

.. code-block:: json

   {"ts":"2026-03-24T10:00:00.123Z","event":"acl_send","from":"alice","to":"bob","perf":"request","conv":"cnp-alice-75727","content":"compute-plan"}

Fields common to all lines:

.. list-table::
   :header-rows: 1
   :widths: 15 85

   * - Field
     - Description
   * - ``ts``
     - ISO 8601 UTC timestamp with milliseconds (``YYYY-MM-DDTHH:MM:SS.mmmZ``)
   * - ``event``
     - Event type (see below)

Emitted events
--------------

agent_start
~~~~~~~~~~~

Emitted in ``Agent::_init()`` after AMS registration, once per agent
when its child process starts.

.. code-block:: json

   {"ts":"...","event":"agent_start","agent":"alice","pid":"12345"}

.. list-table::
   :header-rows: 1
   :widths: 15 85

   * - Field
     - Description
   * - ``agent``
     - Agent name (``AgentID::getAgentName()``)
   * - ``pid``
     - PID of the child process

agent_stop
~~~~~~~~~~

Emitted in ``Agent::doDelete()`` before AMS/DF deregistration.

.. code-block:: json

   {"ts":"...","event":"agent_stop","agent":"alice","pid":"12345"}

agent_lifecycle
~~~~~~~~~~~~~~~

Emitted at each state transition, on the agent thread (command posted
by ``doSuspend()``, ``doWake()``... or by the matching signal).

.. code-block:: json

   {"ts":"...","event":"agent_lifecycle","agent":"alice","state":"suspended"}

Possible states: ``active``, ``suspended``, ``waiting``, ``waking``,
``transit``.

acl_send
~~~~~~~~

Emitted in ``AclMQ::acl_send()`` after each successful send.

.. code-block:: json

   {"ts":"...","event":"acl_send","from":"monitor","to":"sensor","perf":"subscribe","conv":"snp-monitor-75727","content":"temperature"}

.. list-table::
   :header-rows: 1
   :widths: 15 85

   * - Field
     - Description
   * - ``from``
     - Sender (``sender`` field of the ACL message)
   * - ``to``
     - Receiver (name of the target queue)
   * - ``perf``
     - FIPA performative (``request``, ``inform``, ``agree``, etc.)
   * - ``conv``
     - Conversation identifier (``conversation-id``)
   * - ``content``
     - Message content, truncated to 120 characters

acl_recv
~~~~~~~~

Emitted at each reception: by the ZeroMQ reader of the process
(``ZmqReader``, or ``acl_receive()`` outside an agent), or by ``SimTransport``
at the virtual delivery time. In simulation, each line also carries
``vt_us`` (virtual time in µs).

Events added in 2.0: ``acl_drop`` (simulated loss or unknown
receiver), ``acl_unclaimed`` (message claimed by no behaviour),
``async_start`` / ``async_end`` (``runAsync``), ``tick_overrun``,
``sim_livelock``.

Events added later: ``expired_on_arrival`` (message ignored by a participant
because it arrived after its ``:reply-by``; fields ``agent``, ``from``,
``conv``, ``perf``, ``reply_by``), ``request_expired`` (request accepted,
then dropped at its deadline), ``signal_withheld`` (state or stop signal
not sent, by the AMS, ``agentmanager`` or the control server of a slave,
because ``/proc`` does not confirm the agent's process; fields ``agent``,
``pid``, ``state``, ``reason``).

.. code-block:: json

   {"ts":"...","event":"acl_recv","to":"sensor","from":"monitor","perf":"subscribe","conv":"snp-monitor-75727","content":"temperature"}

Same fields as ``acl_send`` (``from``/``to`` roles swapped).

Use from C++ code
-----------------

The ``LOG_JSON`` macro is available by including ``Logger.hpp``:

.. code-block:: cpp

   #include <gagent/utils/Logger.hpp>

   // In a Behaviour or an Agent
   LOG_JSON("my_event", {
       {"agent", "alice"},
       {"detail", some_string},
       {"count",  std::to_string(n)},
   });

All values are strings. To emit numeric fields, use
``std::to_string()``.

Direct call on the singleton:

.. code-block:: cpp

   gagent::Logger::getInstance().logJson("my_event", {
       {"key", "value"},
   });

Analysis with jq
--------------------

.. code-block:: bash

   # Follow messages in real time
   tail -f gagent.jsonl | jq .

   # Filter the sends of one conversation
   jq 'select(.event=="acl_send" and .conv=="cnp-alice-75727")' gagent.jsonl

   # Count messages by performative
   jq -r '.perf' gagent.jsonl | sort | uniq -c | sort -rn

   # Timeline of one agent
   jq 'select(.agent=="alice")' gagent.jsonl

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
