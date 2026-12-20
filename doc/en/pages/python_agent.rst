Python and LLM agents
=====================

``PythonBehaviour`` delegates the logic of a C++ agent to a Python
script. The script can call any LLM (OpenAI, Anthropic, Ollama...) to
take decisions based on FIPA ACL messages.

Architecture
------------

.. figure:: /figures/llm-architecture.svg
   :align: center

The Python process is started with ``fork + exec`` when the behaviour
starts. The agent **does not wait** for the script: a thread reads its
output and hands each reply to the agent thread. During an LLM call of
several seconds, the agent's other behaviours keep running.

LlmAgent: an LLM agent by inheritance
-------------------------------------

An LLM agent is a gAgent agent like any other. The simplest way is to
inherit from ``python::LlmAgent``, which puts together the LLM
behaviour, its tools and its guard; only ``configure()`` is required.

.. code-block:: cpp

   #include <gagent/python/LlmAgent.hpp>

   class Coordinator : public python::LlmAgent {
   public:
       Coordinator() { setAgentName("coordinator"); }
   protected:
       void configure(python::PythonConfig& cfg) override {
           cfg.script        = "coordinator.py";
           cfg.system_prompt = "You distribute tasks among workers.";
       }
       void declareTools(tools::ToolRegistry& tools) override {
           tools.add(specAssign(), [this](const std::string& args) { return assign(args); });
       }
       void declareValidators(tools::ToolRegistry& tools) override {
           tools.addValidator(std::make_shared<tools::FunctionValidator>("capacity", rule));
       }
       void setupBehaviours() override {
           addBehaviour(new MyProtocol(this));   // optional: other behaviours
       }
   };

.. list-table::
   :header-rows: 1
   :widths: 30 70

   * - Method
     - Role
   * - ``configure(cfg)``
     - Required. Script, interpreter, prompt, model, timeouts, cassette
       (fields of ``PythonConfig``, below).
   * - ``declareTools(tools)``
     - Tools offered to the LLM ("Tools" section).
   * - ``declareValidators(tools)``
     - Guard for the tools that act on the world.
   * - ``setupBehaviours()``
     - Other behaviours of the agent, added after the LLM one.

``LlmAgent`` replaces ``setup()`` (declared ``final``). Messages claimed
by no other behaviour of the agent go to the LLM: a protocol added in
``setupBehaviours()`` keeps its conversations, and the LLM receives the
rest. ``tools()`` and ``llm()`` give access to the tools and the
behaviour. The same agent runs in real mode (``init()``) and in
simulation, in replay (``replay_path``). Example:
``examples/llm_agent.cpp``.

To add an LLM to any agent, next to other behaviours, use
``PythonBehaviour`` (next section) directly.

JSON protocol (v2)
------------------

**C++ -> Python**: one JSON line per event on stdin, each with an ``id``.

.. code-block:: json

   {"event":"start","id":0,"protocol":2,"system_prompt":"You are...","model":"gpt-4o-mini","max_tokens":200,"max_history":20}
   {"event":"message","id":7,"msg":{"performative":"request","sender":"alice","content":"...","conversation_id":"..."}}
   {"event":"tick","id":8}
   {"event":"timeout","id":7}
   {"event":"stop","id":9}

**Python -> C++**: the reply repeats the ``id`` (``re``) and carries a
**list** of actions; without ``re``, the actions are spontaneous.

.. code-block:: json

   {"re":7,"actions":[{"action":"send","to":"bob","msg":{"performative":"inform","content":"..."}}]}
   {"actions":[{"action":"send","to":"bob","msg":{"performative":"inform","content":"..."}}]}

Actions: ``noop``, ``send``, ``delete``, ``suspend``, ``wake``, ``call``
(tool call, next section).

**Reply too slow.** Each event has a timeout
(``PythonConfig::request_timeout_ms``, 30 s by default). When it expires,
the script receives ``{"event":"timeout","id":...}`` and a reply that
arrives later for that ``id`` is **ignored** (traced as
``llm_late_response``): a reply is never attributed to the wrong event.

**Protocol v1** (gAgent 1.x: one action per event, without ``id``):
still accepted, with a warning (``python_protocol_v1``). Only one event
is then in flight at a time, and after a timeout the next late reply is
discarded. ``gagent_py`` picks the format on its own.

JSON traces: ``python_start``, ``python_exit``, ``llm_request``,
``llm_response``, ``llm_timeout``, ``llm_late_response``,
``llm_spontaneous``, ``llm_bad_json``, ``llm_bad_action``, ``tool_call``,
``tool_result``, ``action_validated``, ``action_rejected``.

Tools
-----

The C++ agent can offer **tools** to the LLM: named functions that the
script asks to run, and whose result it receives. Tools are declared in
a ``tools::ToolRegistry``, independent of Python, and described in the
MCP tool format (``name``, ``description``, ``inputSchema``).

.. code-block:: cpp

   #include <gagent/tools/ToolRegistry.hpp>

   auto tools = std::make_shared<tools::ToolRegistry>();
   tools::ToolSpec add;
   add.name         = "add";
   add.description  = "Adds two numbers";
   add.input_schema = R"({"type":"object",
       "properties":{"a":{"type":"number"},"b":{"type":"number"}},
       "required":["a","b"]})";
   tools->add(add, [](const std::string& args) {      // args: JSON text
       return tools::ToolResult::success(sum(args));    // result: JSON text
   });

   PythonConfig cfg;
   cfg.script = "my_agent.py";
   cfg.tools  = tools;          // with LlmAgent: declareTools(), without PythonConfig::tools

The script receives the list in the ``start`` event (``self.tools`` in
``gagent_py``), calls a tool through an action, and receives the result
in a ``tool_result`` event, which it answers like any other:

.. code-block:: json

   {"action":"call","tool":"add","args":{"a":2,"b":3},"call_id":"c1"}
   {"event":"tool_result","id":12,"call_id":"c1","tool":"add","ok":true,"content":5}
   {"event":"tool_result","id":13,"call_id":"c2","tool":"add","ok":false,"error":"argument manquant : b"}

.. code-block:: python

   class Calculator(gagent_py.Agent):
       def on_message(self, msg):
           self.question = msg
           return self.call_tool("add", {"a": 2, "b": 3})

       def on_tool_result(self, r):
           text = str(r.content) if r.ok else "error: " + r.error
           return self.reply(self.question, "inform", text)

What gAgent checks before calling the function: the tool exists, the
arguments form a JSON object, the fields in ``required`` are present,
and the fields described in ``properties`` have the right simple type
(``string``, ``number``, ``integer``, ``boolean``, ``object``, ``array``,
``null``). The rest of the schema is passed to the LLM without being
checked. Every error - unknown tool, invalid arguments, exception thrown
by the function, result that is not JSON - goes back to the script with
``ok: false`` and the reason: the LLM can correct its call. (Error
messages produced by gAgent are in French.)

**Long tool.** With ``spec.long_running = true``, the function runs on a
worker (``runAsync``): the agent keeps processing its messages during
the computation. The function must then be able to run outside the agent
thread. In simulation, the result arrives after ``spec.sim_duration``
(virtual time).

**Replay.** In replay, tools really run; only the LLM replies come from
the cassette. Tool results are questions like any other: if a tool
returns a different result from the recording, the replay reports it
(``llm_replay_miss``).

Guard: the LLM proposes, the validators check, the agent executes
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

An LLM may propose an impossible or forbidden action. A tool marked
``world_effect`` (it acts on the world: assign a task, accept a contract,
move an object...) only runs if **all the validators** of the registry
accept it. Otherwise the tool function is not called, and the LLM
receives the reason for the refusal so that it can propose something
else.

.. code-block:: cpp

   tools::ToolSpec assign;
   assign.name         = "assign";
   assign.description  = "Assigns a task to a worker";
   assign.world_effect = true;                     // subject to the validators
   tools->add(assign, do_assign);

   // A validator: an application rule, written in C++.
   tools->addValidator(std::make_shared<tools::FunctionValidator>(
       "capacity", [&](const tools::ProposedAction& a) {
           const std::string who = worker(a.args_json);
           return load[who] < 2 ? tools::Verdict::accept()
                                : tools::Verdict::reject(who + " is full");
       }));

The script then receives:

.. code-block:: json

   {"event":"tool_result","id":6,"call_id":"c3","tool":"assign","ok":false,
    "rejected_by":"capacity","error":"refusé par capacity : A is full"}

Rules:

- validators are consulted in the order they were added; the first
  refusal wins and the following ones are not consulted;
- a validator that throws an exception **refuses**;
- arguments are checked (schema) before the validators;
- a tool without ``world_effect`` is not checked; a ``world_effect``
  tool without a validator runs;
- validators run on the agent thread, before any ``runAsync``: a refusal
  costs no simulated time.

A validator is an implementation of ``tools::IActionValidator``
(``name()``, ``validate(action)``); ``FunctionValidator`` builds one from
a plain function. It sees the agent, the tool and the arguments
(``ProposedAction``).

**ACL messages.** By default, messages sent by the script (``send``
action) are not checked. With ``PythonConfig::validate_send = true``,
they also go through the validators, as a ``send`` action (arguments
``{"to": ..., "msg": {...}}``). A refused message is not sent; the
script receives ``{"event":"action_rejected","action":"send",...}``
(``on_action_rejected()`` in ``gagent_py``).

Traces: ``action_validated`` (action accepted by the validators),
``action_rejected`` (validator and reason).

PythonBehaviour (C++)
---------------------

Include:

.. code-block:: cpp

   #include <gagent/python/PythonBehaviour.hpp>
   using namespace gagent::python;

Constructor:

.. code-block:: cpp

   PythonBehaviour(Agent*             ag,
                   const std::string& my_name,
                   const std::string& script_path,
                   const std::string& system_prompt = "",
                   const std::string& model         = "gpt-4o-mini",
                   int                max_tokens     = 200,
                   int                max_history    = 20,
                   int                tick_ms        = 200);

.. list-table::
   :header-rows: 1
   :widths: 25 75

   * - Parameter
     - Description
   * - ``my_name``
     - Name of the ACL queue (``/acl_<my_name>``) - to receive messages
   * - ``script_path``
     - Path of the Python script to run
   * - ``system_prompt``
     - System prompt sent to the LLM - defines the role / personality of the agent
   * - ``model``
     - LLM model (passed to the Python script in the ``start`` event)
   * - ``max_tokens``
     - Maximum length of the LLM reply
   * - ``max_history``
     - Number of conversation turns kept in memory
   * - ``tick_ms``
     - Interval in ms between two ticks when no message arrives

Full configuration (gAgent 2.0) - choose your Python (venv, conda), pass
environment variables, set the timeout:

.. code-block:: cpp

   PythonConfig cfg;
   cfg.script             = "agents/planner.py";
   cfg.python             = "/home/me/venvs/llm/bin/python";   // or "python3" (PATH)
   cfg.args               = {"--verbose"};
   cfg.env["OPENAI_API_KEY"] = key;
   cfg.cwd                = "agents";
   cfg.request_timeout_ms = 60000;   // long LLM calls
   cfg.tick_ms            = 0;       // no tick
   cfg.system_prompt      = "You are a planner.";
   addBehaviour(new PythonBehaviour(this, "planner", cfg));

The script receives the agent's environment, completed by ``cfg.env``
(``cfg.clear_env = true``: only ``cfg.env`` and ``PATH``). The value of a
variable of ``cfg.env`` whose name contains ``KEY``, ``TOKEN``, ``SECRET``
or ``PASSWORD`` is replaced by ``***`` in the logs (see "Secrets",
:doc:`logging`).
``PythonBehaviour`` with a real script is refused in simulation (not
deterministic); it is accepted there in **replay** (next section).

Recording and replaying (cassette)
----------------------------------

To put an LLM agent in a reproducible experiment: record its exchanges
once, in real mode, then replay them in simulation, without Python or
an LLM.

.. code-block:: cpp

   // 1. Real mode: record
   PythonConfig cfg;
   cfg.script      = "agents/negotiator.py";
   cfg.record_path = "negotiator.cassette.jsonl";
   addBehaviour(new PythonBehaviour(this, "negotiator", cfg));

   // 2. Simulation: replay (no script started)
   PythonConfig replay;
   replay.replay_path = "negotiator.cassette.jsonl";
   replay.tick_ms     = 0;
   addBehaviour(new PythonBehaviour(this, "negotiator", replay));

The cassette holds one JSON line per exchange:

.. code-block:: json

   {"request":{"event":"message","msg":{"content":"hello","performative":"request","sender":"client"}},
    "conversation_id":"conv-rec-0","reply_with":"rw-rec-0",
    "response":[{"action":"send","to":"client","msg":{"performative":"inform","content":"...","conversation_id":"conv-rec-0","in_reply_to":"rw-rec-0"}}],
    "latency_us":50213}

- **The question** is recorded without what varies from one run to the
  next (id, ``conversation_id``, ``reply_with``, ``in_reply_to``). In
  replay, a question is recognized by this content; if it comes back
  several times, its replies are replayed in order.
- **The conversation identifiers** of the recording are replaced, in the
  reply, by those of the current conversation.
- **The recorded response time** is respected in virtual time: the reply
  is delivered at t + latency. ``replay_latency`` draws it from a
  distribution instead (for example ``laws::exponential(800ms)``).
- **A request that timed out** during the recording (``"response":
  null``) also times out in replay.
- **A question missing** from the cassette is traced as
  ``llm_replay_miss`` and treated as a missing reply. A missing ``tick``
  is ignored (their number depends on the run): set ``tick_ms = 0`` in
  replay.
- **Limitation**: spontaneous actions (``emit``) are not recorded.

The same cassette and the same seed give the same trace, byte for byte.

Example of a C++ agent:

.. code-block:: cpp

   class MyAgent : public Agent {
       std::string script_;
   public:
       explicit MyAgent(std::string script) : script_(std::move(script)) {}

       void setup() override {
           addBehaviour(new PythonBehaviour(
               this, "my-agent", script_,
               "You are an agent specialized in logistics planning.",
               "gpt-4o-mini", 300, 20
           ));
       }

       void takeDown() override {
           messaging::acl_unlink("my-agent");
       }
   };

Python library - gagent_py
--------------------------

The ``python/gagent_py/`` package provides the ``Agent`` base class to
use in Python scripts. Install it with ``pip install ./python`` (from
the root of the repository), or add the directory to the path:

.. code-block:: python

   import sys, os
   sys.path.insert(0, "/path/to/gAgent/python")
   import gagent_py

Agent class
~~~~~~~~~~~

.. code-block:: python

   class MyAgent(gagent_py.Agent):

       def on_start(self):
           # self.system_prompt, self.model, self.max_tokens,
           # self.max_history are available here
           pass

       def on_message(self, msg: gagent_py.ACLMessage):
           if msg.performative == "request":
               return self.reply(msg, "inform", "answer")
           if msg.performative == "cancel":
               return self.delete()
           return self.noop()

       def on_tick(self):
           return self.noop()

   MyAgent().run()

Methods to override:

.. list-table::
   :header-rows: 1
   :widths: 30 70

   * - Method
     - Description
   * - ``on_start()``
     - Called once at start-up. ``self.config`` is available.
   * - ``on_message(msg)``
     - Called for each ACL message received.
   * - ``on_tick()``
     - Called periodically when no message arrives.
   * - ``on_tool_result(result)``
     - A tool called with ``call_tool()`` has answered: ``result.call_id``,
       ``tool``, ``ok``, ``content`` (if ``ok``) or ``error`` (and
       ``rejected_by`` if a validator refused).
   * - ``on_action_rejected(rejection)``
     - A message (``send``) was refused by a validator and was not sent:
       ``rejection.action``, ``args``, ``rejected_by``, ``error``.
   * - ``on_timeout(event_id)``
     - The C++ side gave up waiting for the reply to this event (too slow).
   * - ``on_stop()``
     - Called before a clean stop.

Each method returns ``None`` (no action), an action or a **list** of
actions. ``self.emit(actions)`` acts spontaneously, at any time and from
any thread of the script.

Action helpers:

.. list-table::
   :header-rows: 1
   :widths: 40 60

   * - Method
     - Description
   * - ``send(to, performative, content, **kwargs)``
     - Sends an ACL message to an agent.
   * - ``reply(original, performative, content, **kwargs)``
     - Replies, keeping the ``conversation_id``.
   * - ``noop()``
     - Does nothing (default action).
   * - ``delete()``
     - Deletes the agent.
   * - ``suspend()`` / ``wake()``
     - Suspends / wakes up the agent.
   * - ``call_tool(tool, args, call_id=None)``
     - Calls a tool of the C++ agent (default ``call_id``: ``c1``,
       ``c2``..., identical from one run to the next).

ACLMessage class
~~~~~~~~~~~~~~~~

.. list-table::
   :header-rows: 1
   :widths: 30 70

   * - Attribute
     - Description
   * - ``performative``
     - Message type (``"request"``, ``"inform"``, ``"cfp"``...)
   * - ``sender``
     - Name of the sending agent
   * - ``content``
     - Message content
   * - ``ontology``
     - Ontology in use
   * - ``language``
     - Content language
   * - ``conversation_id``
     - Conversation identifier
   * - ``reply_with`` / ``in_reply_to``
     - Reply correlation

PDDL plan validator (gagent_splanner)
-------------------------------------

To check the **plans** proposed by the LLM with a symbolic planner
(S-Planner): ``planning::PddlPlanValidator`` (guard) and the
``pddl_plan`` tool, in the optional ``gagent_splanner`` library
(``-DGAGENT_WITH_SPLANNER=ON``). Installation, usage, reference and
examples: :doc:`planning`; tutorial: :doc:`../tutorials/llm_planification`.

LLM integration
---------------

Ready-made providers (gagent_py.llm)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

A provider translates between gAgent and the API of an LLM: it sends the
question and the C++ agent's tools in the service's format, turns the
LLM's tool requests into ``call`` actions, sends the results back to it
(including refusals from the guard, as errors with their reason) and
answers the original ACL message. Changing LLM means changing one word.

.. code-block:: python

   from gagent_py.llm import connect, Assistant

   Assistant(connect("ollama", model="llama3.1")).run()     # ready-made agent

In your own agent:

.. code-block:: python

   llm = connect("anthropic")            # Claude; default model claude-opus-5-5

   class MyAgent(gagent_py.Agent):
       def on_message(self, msg):
           return llm.decide(self, msg)
       def on_tool_result(self, result):
           return llm.on_tool_result(self, result)

.. list-table::
   :header-rows: 1
   :widths: 20 45 35

   * - Provider
     - Service
     - To install / configure
   * - ``anthropic``
     - Claude (Messages API, official SDK). By default, ``claude-opus-5-5``
       and the server-side fallback on refusal (``fallbacks="default"``);
       ``fallbacks=False`` disables it.
     - ``pip install anthropic``; ``ANTHROPIC_API_KEY``
   * - ``openai``
     - Chat Completions API; ``model=`` required.
     - ``pip install openai``; ``OPENAI_API_KEY``
   * - ``ollama``
     - Local LLM, through its OpenAI-compatible API; ``model=`` required.
     - ``pip install openai``; Ollama server (``OLLAMA_BASE_URL``, by
       default ``http://localhost:11434/v1``)
   * - ``echo``
     - No LLM: sends back the received message (for trials).
     - nothing

A provider's SDK is only imported if it is used. Options of
``connect``: ``system`` (prompt; by default the one from
``PythonConfig``), ``max_rounds`` (maximum tool rounds per message, 8;
beyond that, a ``failure`` reply), ``max_tokens``, ``client`` (fake
client for tests), and the arguments of the SDK client (``api_key``,
``base_url``...).

Behaviour:

- each ACL conversation (``conversation_id``, otherwise the sender) has
  its own history, kept in full; ``llm.forget(conversation_id)`` forgets
  it;
- several tools requested at once: the reply waits for all the results;
  a message that arrives during a tool round is processed afterwards;
- LLM failure (network, rejected key, quota) or model refusal: a
  ``failure`` reply with the reason, and the script carries on;
- unreadable tool arguments (invalid JSON): an error is sent back to the
  LLM, without calling the C++ agent.

By hand
~~~~~~~

With OpenAI:

.. code-block:: python

   import os
   from openai import OpenAI

   client = OpenAI(api_key=os.environ["OPENAI_API_KEY"])

   class MyAgent(gagent_py.Agent):

       def on_start(self):
           self._history = []

       def on_message(self, msg):
           if msg.performative != "request":
               return self.noop()

           self._history.append({"role": "user", "content": msg.content})

           # Limit the history
           if len(self._history) > self.max_history * 2:
               self._history = self._history[-(self.max_history * 2):]

           response = client.chat.completions.create(
               model=self.model,
               messages=[
                   {"role": "system", "content": self.system_prompt},
               ] + self._history,
               max_tokens=self.max_tokens,
           )
           reply = response.choices[0].message.content.strip()
           self._history.append({"role": "assistant", "content": reply})

           return self.reply(msg, "inform", reply)

With Anthropic (Claude):

.. code-block:: python

   import anthropic

   client = anthropic.Anthropic()

   class ClaudeAgent(gagent_py.Agent):
       def on_message(self, msg):
           if msg.performative != "request":
               return self.noop()
           response = client.messages.create(
               model="claude-opus-5-5",
               max_tokens=self.max_tokens,
               system=self.system_prompt,
               messages=[{"role": "user", "content": msg.content}],
           )
           return self.reply(msg, "inform", response.content[0].text)

With Ollama (local, no API key):

.. code-block:: python

   import requests

   def ask_ollama(prompt, model="llama3"):
       r = requests.post("http://localhost:11434/api/generate",
           json={"model": model, "prompt": prompt, "stream": False})
       return r.json()["response"]

   class OllamaAgent(gagent_py.Agent):
       def on_message(self, msg):
           if msg.performative != "request":
               return self.noop()
           return self.reply(msg, "inform", ask_ollama(msg.content))

One question, one answer (llm::TextModel)
-----------------------------------------

For a simple call, **with no agent or script** around it: a text goes to the
LLM, a text comes back. This helps when a single agent talks to the LLM.

.. code-block:: cpp

   #include <gagent/llm/TextModel.hpp>
   using namespace gagent;

   llm::PythonModelConfig cfg;
   cfg.provider   = "anthropic";              // anthropic, openai, ollama, echo
   cfg.module_dir = "/chemin/de/dist/python";  // where gagent_py is
   auto live = std::make_shared<llm::PythonModel>(cfg);

   llm::Cassette model("passerelle.cassette", llm::Cassette::Mode::Auto, live);

   llm::TextRequest q;
   q.label  = "plan-1";                        // its key in the cassette
   q.system = "Be concise.";
   q.prompt = "Summarise this plan: ...";
   std::string answer = model.complete(q);    // llm::LlmError on failure

``cfg.env`` adds variables to the environment of the script (an API key,
for instance). The value of those whose name contains ``KEY``, ``TOKEN``,
``SECRET`` or ``PASSWORD`` is replaced by ``***`` in the logs, from the
construction of the ``PythonModel`` (see "Secrets", :doc:`logging`).

The **cassette** records each answer under its label, then replays it exactly,
with no network and no cost:

- ``Record``: everything goes to the LLM, and the cassette is rewritten;
- ``Replay``: nothing goes to the LLM; a missing answer throws ``LlmError``;
- ``Auto``: what is recorded is replayed; the rest goes to the LLM and is
  added.

A label called several times returns its answers in order. If the question
has changed since it was recorded, replay refuses it (``LlmError``): the
answer would no longer match it. This refusal consumes nothing: the answer
stays there for the original question.

Good to know:

- in ``Record`` and ``Auto``, a file that cannot be written is refused as soon
  as the cassette is built (``LlmError``), before any call to the LLM; in
  ``Auto``, a missing file is created, empty;
- the question and the answer are UTF-8, whatever the locale; a text that is
  not UTF-8 is refused (``LlmError``), never altered;
- ``cfg.python`` without a ``/`` is looked up in the ``PATH`` given to the
  interpreter: the one of the process, or the one of ``cfg.env`` if it sets
  one;
- ``cfg.timeout_ms`` covers the whole call, sending the question included.

``complete()`` waits for the answer: in a behaviour, call it through
``runAsync()``. In simulation, a cassette in ``Replay`` answers with no thread
and no network, and the trace stays reproducible. In Python, the same call is
``gagent_py.complete.complete("anthropic", "Summarise this plan.")``.

Examples: ``tests/test_text_model.cpp``.

Complete example
----------------

See ``examples/llm_agent.cpp`` and ``examples/llm_agent.py`` for a
working example: a ``TesterAgent`` sends questions as ACL REQUESTs, the
``LLMAgent`` processes them through OpenAI and answers with INFORM.

.. code-block:: bash

   export OPENAI_API_KEY=sk-...
   ./build/examples/llm_agent

   # Without an LLM (echo mode)
   ./build/examples/llm_agent

Robustness
----------

``PythonBehaviour`` handles error cases:

- **SIGPIPE ignored** - if Python dies during a ``write()``, ``EPIPE`` is
  detected and ``done_`` is set to true (no crash of the C++ process).
- **EOF on stdout** - if Python closes its stdout, ``read()`` returns 0
  and the behaviour ends cleanly.
- **Unexpected exit** - ``waitpid(WNOHANG)`` checks at each tick that the
  Python process is still alive.
- **LLM timeout** - OpenAI/network exceptions are caught in the Python
  script and return an error message without breaking the protocol.
