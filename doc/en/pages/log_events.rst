JSON log events
===============

This page lists every event gAgent writes to the JSON log
(:doc:`logging`), with its fields. Every line starts with the same
envelope (``schema``, ``ts``, ``vt_us`` or ``mono_us``, ``seq``, ``agent``,
``pid``, ``level``, ``event``), then the context fields (``run`` when
``GAGENT_RUN`` is set, then those of ``setContext()``); the fields
described here follow, in the order given. Unless stated otherwise, a value is a text. The
``agent`` field of an event is written in the envelope.

A test (``test_log_events_doc``) checks that every event emitted by the
code, and each of its fields, is on this page.

ACL messages
------------

acl_send
~~~~~~~~

A message left: ``acl_send()`` after a successful ZeroMQ send, or ``SimTransport`` at the time of the simulated send.

Level: ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``from``
     - sender of the message
   * - ``to``
     - receiver of the message
   * - ``perf``
     - act of the message (``request``, ``inform``...)
   * - ``conv``
     - conversation identifier (``:conversation-id``), empty when there is none
   * - ``msg``
     - unique identifier of the message (``:X-gagent-msg-id``)
   * - ``reply_with``
     - ``:reply-with`` of the message, when it has one
   * - ``in_reply_to``
     - ``:in-reply-to`` of the message, when it has one
   * - ``content``
     - whole content of the message (see :ref:`log-blobs`)

acl_recv
~~~~~~~~

A message arrived: read by the ZeroMQ reader of the process (or ``acl_receive()`` outside an agent), or delivered by ``SimTransport`` at the virtual delivery time. ``msg`` is empty for a message from a platform that sets no identifier.

Level: ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``to``
     - receiver of the message
   * - ``from``
     - sender of the message
   * - ``perf``
     - act of the message (``request``, ``inform``...)
   * - ``conv``
     - conversation identifier (``:conversation-id``), empty when there is none
   * - ``msg``
     - unique identifier of the message (``:X-gagent-msg-id``)
   * - ``reply_with``
     - ``:reply-with`` of the message, when it has one
   * - ``in_reply_to``
     - ``:in-reply-to`` of the message, when it has one
   * - ``content``
     - whole content of the message (see :ref:`log-blobs`)

acl_drop
~~~~~~~~

A message is lost. ``reason`` says why: ``send-queue-full`` (send queue of the receiver full), ``not-sent`` (the send failed for another reason), ``acl_too_large`` (over 16 MiB), ``unclaimed-limit`` (unclaimed queue full, the oldest message is dropped), ``sim_loss`` (simulated loss), ``no_such_agent`` (unknown receiver in simulation).

Level: ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``from``
     - sender of the message
   * - ``to``
     - receiver of the message
   * - ``perf``
     - act of the message (``request``, ``inform``...)
   * - ``conv``
     - conversation identifier (``:conversation-id``), empty when there is none
   * - ``msg``
     - unique identifier of the message (``:X-gagent-msg-id``)
   * - ``reason``
     - reason
   * - ``size``
     - size of the message text, in bytes (``acl_too_large``)
   * - ``dropped``
     - number of messages lost towards this receiver (``send-queue-full``)
   * - ``limit``
     - size of the queue (``unclaimed-limit``)

acl_not_sent
~~~~~~~~~~~~

A protocol reply did not leave (``protocols::sendTraced()``).

Level: ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent that was sending (in the envelope)
   * - ``to``
     - receiver of the message
   * - ``perf``
     - act of the message (``request``, ``inform``...)
   * - ``conv``
     - conversation identifier (``:conversation-id``), empty when there is none
   * - ``in-reply-to``
     - ``:in-reply-to`` of the message, empty when it has none

acl_unclaimed
~~~~~~~~~~~~~

A received message is claimed by no behaviour: it waits in the unclaimed queue.

Level: ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``to``
     - mailbox that received it
   * - ``from``
     - sender of the message
   * - ``perf``
     - act of the message (``request``, ``inform``...)
   * - ``conv``
     - conversation identifier (``:conversation-id``), empty when there is none
   * - ``msg``
     - unique identifier of the message (``:X-gagent-msg-id``)
   * - ``protocol``
     - ``:protocol`` of the message

acl_parse_error
~~~~~~~~~~~~~~~

A received text is not a readable ACL message: it is lost.

Level: ``error``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``to``
     - queue that received it
   * - ``size``
     - size of the text, in bytes
   * - ``error``
     - why it was refused

acl_error
~~~~~~~~~

A ZeroMQ operation failed, or a queue is already read by another process.

Level: ``error``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``op``
     - operation (``zmq_send``, ``zmq_bind/IPC``...)
   * - ``reason``
     - error message
   * - ``detail``
     - name or address involved

acl_not_understood
~~~~~~~~~~~~~~~~~~

A participant answers ``NOT_UNDERSTOOD``: unknown content language, or unreadable content.

Level: ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``from``
     - sender of the message
   * - ``conv``
     - conversation identifier (``:conversation-id``), empty when there is none
   * - ``reason``
     - reason

expired_on_arrival
~~~~~~~~~~~~~~~~~~

A ``CFP``, ``PROPOSE`` or ``SUBSCRIBE`` is ignored because it arrived after its ``:reply-by``.

Level: ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``from``
     - sender of the message
   * - ``conv``
     - conversation identifier (``:conversation-id``), empty when there is none
   * - ``perf``
     - act of the message (``request``, ``inform``...)
   * - ``reply_by``
     - deadline of the message (``:reply-by``)

Protocols, DF and AMS
---------------------

request_expired
~~~~~~~~~~~~~~~

An accepted request is given up at its deadline (Request, Request-When, Propose, Contract Net).

Level: ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``from``
     - sender of the message
   * - ``conv``
     - conversation identifier (``:conversation-id``), empty when there is none

request_duplicate
~~~~~~~~~~~~~~~~~

A request already in progress is received a second time: it is not done again.

Level: ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``conv``
     - conversation identifier (``:conversation-id``), empty when there is none

cnp_ignored
~~~~~~~~~~~

The initiator of a Contract Net ignores a message that is unexpected at this stage.

Level: ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``from``
     - sender of the message
   * - ``conv``
     - conversation identifier (``:conversation-id``), empty when there is none
   * - ``perf``
     - act of the message (``request``, ``inform``...)

proxy_error
~~~~~~~~~~~

A broker or recruiter refuses or fails (Brokering, Recruiting).

Level: ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``from``
     - sender of the message
   * - ``conv``
     - conversation identifier (``:conversation-id``), empty when there is none
   * - ``reason``
     - the error returned to the requester

proxy_duplicate
~~~~~~~~~~~~~~~

A ``PROXY`` already in progress is received a second time.

Level: ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``conv``
     - conversation identifier (``:conversation-id``), empty when there is none

fipa_df
~~~~~~~

The message-based DF handled a function (``register``, ``deregister``, ``modify``), or removed vanished subscribers (``unsubscribe-dead``).

Level: ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``function``
     - function handled
   * - ``about``
     - agent the request describes
   * - ``from``
     - sender of the message
   * - ``ok``
     - true when the directory accepted the write (boolean)
   * - ``count``
     - number of subscribers removed (``unsubscribe-dead``)

fipa_ams
~~~~~~~~

The message-based AMS handled a function (``register``, ``deregister``, ``modify``).

Level: ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``function``
     - function handled
   * - ``about``
     - agent the request describes
   * - ``from``
     - sender of the message
   * - ``ok``
     - true when the registry accepted the write (boolean)

fipa_error
~~~~~~~~~~

The message-based DF or AMS answers with an error.

Level: ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``from``
     - sender of the message
   * - ``reason``
     - the error returned

Agents and execution
--------------------

agent_start
~~~~~~~~~~~

An agent starts in its process, after it registered with the AMS.

Level: ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``status``
     - ``active``, ``degraded_no_ams`` (no AMS) or ``refused_duplicate_name`` (name already taken: the agent does not start)
   * - ``reason``
     - why the name is refused

agent_stop
~~~~~~~~~~

An agent stops (``doDelete()``), before it leaves the AMS and the DF.

Level: ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)

agent_lifecycle
~~~~~~~~~~~~~~~

An agent changes state.

Level: ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``state``
     - ``active``, ``suspended``, ``waiting``, ``waking``, ``transit``, ``stopping`` or ``killed`` (simulation)
   * - ``signal``
     - number of the stop signal received (``stopping``; number)

agent_migrate
~~~~~~~~~~~~~

An agent leaves for another machine.

Level: ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``to``
     - address of the destination machine
   * - ``type``
     - type of the agent, known to the factory

agent_arrived
~~~~~~~~~~~~~

A migrated agent is created again on the destination machine.

Level: ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``type``
     - type of the agent

behaviour_exception
~~~~~~~~~~~~~~~~~~~

A behaviour threw an exception: the agent stops and leaves the AMS and the DF.

Level: ``error``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``error``
     - text of the exception

signal_withheld
~~~~~~~~~~~~~~~

A state or stop signal is not sent, because ``/proc`` does not confirm the process of the agent; the agent is removed from the AMS and the DF.

Level: ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - target agent (in the envelope)
   * - ``target_pid``
     - pid registered for this agent (number); ``pid``, in the envelope, is the writing process
   * - ``state``
     - requested state: ``deleted``, ``suspended``, ``waiting`` or ``active``
   * - ``reason``
     - ``pid-reused`` or ``pid-unverified``

mailbox_limit_invalid
~~~~~~~~~~~~~~~~~~~~~

A zero size is refused for the unclaimed queue.

Level: ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``mailbox``
     - mailbox involved
   * - ``value``
     - refused value (number)
   * - ``kept``
     - size kept (number)

config_invalid
~~~~~~~~~~~~~~

A value of the configuration file is refused.

Level: ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``file``
     - file read
   * - ``key``
     - key
   * - ``value``
     - refused value
   * - ``kept``
     - value kept (number)

tick_overrun
~~~~~~~~~~~~

A ``TickerBehaviour`` missed deadlines.

Level: ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``missed``
     - number of missed deadlines (number)

async_start
~~~~~~~~~~~

A job given to ``runAsync()`` starts.

Level: ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``label``
     - label given by the application

async_end
~~~~~~~~~

The job is over; its result is handed to the behaviour.

Level: ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``label``
     - label given by the application

sim_livelock
~~~~~~~~~~~~

The simulation stops: too many steps at the same virtual instant.

Level: ``error``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``steps``
     - number of steps done at this instant (number)

log
~~~

A line of the text log (``LOG_WARNING``, ``LOG_ERROR``, ``LOG_CRITICAL``), copied to the JSON log.

Level: ``warning``, ``error``, ``critical``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``source``
     - function that wrote the line
   * - ``message``
     - text of the line

Plans
-----

plan_start
~~~~~~~~~~

A plan behaviour starts.

Level: ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``label``
     - label given by the application
   * - ``mode``
     - ``online`` or ``offline``

plan_ready
~~~~~~~~~~

A plan is found and adopted.

Level: ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``label``
     - label given by the application
   * - ``steps``
     - number of steps (number)
   * - ``seconds``
     - planning time, in seconds (number)

plan_replan
~~~~~~~~~~~

The plan is computed again.

Level: ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``label``
     - label given by the application
   * - ``replan``
     - number of this replanning (number)
   * - ``executed``
     - steps already done (number)

plan_deviation
~~~~~~~~~~~~~~

The world differs from the state expected after a step.

Level: ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``label``
     - label given by the application
   * - ``executed``
     - steps already done (number)

plan_end
~~~~~~~~

The plan is over.

Level: ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``label``
     - label given by the application
   * - ``outcome``
     - ``succeeded``, ``failed`` or ``cancelled``
   * - ``reason``
     - cause of a failure
   * - ``executed``
     - steps done (number)
   * - ``replans``
     - number of replannings (number)

step_start
~~~~~~~~~~

A step of the plan starts.

Level: ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``label``
     - label given by the application
   * - ``index``
     - rank of the step (number)
   * - ``action``
     - action of the step

step_end
~~~~~~~~

A step of the plan is over.

Level: ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``label``
     - label given by the application
   * - ``index``
     - rank of the step (number)
   * - ``ok``
     - true when it succeeded (boolean)

pddl_unpruned_load
~~~~~~~~~~~~~~~~~~

The PDDL plan validator loads the task without pruning static actions.

Level: ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``domain``
     - name of the domain
   * - ``problem``
     - name of the problem

LLM agents and Python scripts
-----------------------------

python_start
~~~~~~~~~~~~

The Python script of a ``PythonBehaviour`` is started.

Level: ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``python``
     - interpreter
   * - ``script``
     - script started

python_exit
~~~~~~~~~~~

The Python script ended.

Level: ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``status``
     - exit status (number)
   * - ``expected``
     - true when the behaviour had asked for the stop (boolean)

python_protocol_v1
~~~~~~~~~~~~~~~~~~

The script speaks the old protocol (no identifier): accepted, to be migrated.

Level: ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``script``
     - script involved

llm_request
~~~~~~~~~~~

A question is sent to the script.

Level: ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``id``
     - number of the question asked to the script (number)
   * - ``kind``
     - kind of question (``message``, ``tick``, ``tool_result``...)

llm_response
~~~~~~~~~~~~

The script answered a question.

Level: ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``id``
     - number of the question asked to the script (number)
   * - ``actions``
     - number of actions asked (number)

llm_spontaneous
~~~~~~~~~~~~~~~

The script asks for actions without answering a question.

Level: ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``actions``
     - number of actions asked (number)

llm_timeout
~~~~~~~~~~~

A question got no answer before its timeout.

Level: ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``id``
     - number of the question asked to the script (number)
   * - ``kind``
     - kind of question

llm_late_response
~~~~~~~~~~~~~~~~~

An answer arrives after the timeout of its question: it is ignored.

Level: ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``id``
     - number of the question (number), or the text ``v1`` for a script of the old protocol

llm_unknown_re
~~~~~~~~~~~~~~

An answer carries the number of an unknown question.

Level: ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``id``
     - number of the question asked to the script (number)

llm_bad_json
~~~~~~~~~~~~

A line of the script is not the expected JSON.

Level: ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``line``
     - the whole line

llm_bad_action
~~~~~~~~~~~~~~

An action asked by the script is malformed.

Level: ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``action``
     - the whole action, as JSON

llm_replay_open
~~~~~~~~~~~~~~~

A recording is opened to replay the answers of the script.

Level: ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``path``
     - file of the recording
   * - ``entries``
     - answers read (number)
   * - ``ignored``
     - unreadable lines ignored (number)

llm_replay
~~~~~~~~~~

``TextModel`` returns a recorded answer instead of calling the LLM.

Level: ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``label``
     - label given by the application

llm_replay_miss
~~~~~~~~~~~~~~~

No recorded answer for this question.

Level: ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``id``
     - number of the question asked to the script (number)
   * - ``kind``
     - kind of question
   * - ``request``
     - the whole question
   * - ``label``
     - label of the call (``TextModel``)

llm_call_timeout
~~~~~~~~~~~~~~~~

A ``TextModel`` call to the LLM did not answer in time.

Level: ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``label``
     - label given by the application
   * - ``provider``
     - LLM provider

tool_call
~~~~~~~~~

The script asks for a tool call.

Level: ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``tool``
     - name of the tool
   * - ``call_id``
     - identifier of the tool call

tool_result
~~~~~~~~~~~

The result of a tool is returned to the script.

Level: ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``tool``
     - name of the tool
   * - ``call_id``
     - identifier of the tool call
   * - ``ok``
     - true when the tool succeeded (boolean)

action_validated
~~~~~~~~~~~~~~~~

An action asked by the script passed every validator.

Level: ``info``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``action``
     - ``send`` or the name of the tool
   * - ``to``
     - receiver (``send``)
   * - ``call_id``
     - identifier of the tool call
   * - ``validators``
     - number of validators passed (number)

action_rejected
~~~~~~~~~~~~~~~

A validator refused an action asked by the script: it is not done.

Level: ``warning``.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Field
     - Meaning
   * - ``agent``
     - agent the line is about (in the envelope)
   * - ``action``
     - ``send`` or the name of the tool
   * - ``to``
     - receiver (``send``)
   * - ``call_id``
     - identifier of the tool call
   * - ``validator``
     - validator that refused
   * - ``reason``
     - reason of the refusal
