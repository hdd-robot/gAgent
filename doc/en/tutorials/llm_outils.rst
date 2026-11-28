17 bis - Tools and guard: the LLM proposes, the agent checks
============================================================

An LLM reasons well in natural language, but it can be confidently
wrong: invent an impossible action, forget a step, exceed a limit. In a
multi-agent system, such a mistake spreads: a message once sent cannot
be taken back.

gAgent therefore separates three roles:

.. figure:: /figures/guard-loop.svg
   :align: center

This tutorial builds, step by step, a **coordinator** driven by an LLM,
which assigns tasks to workers. It has an ``assign`` tool; a validator
refuses to give more than two tasks to the same worker.

Step 1 - An LLM agent
---------------------

An LLM agent is a gAgent agent: you inherit from ``python::LlmAgent``
and give the Python script that talks to the LLM.

.. code-block:: cpp

   #include <gagent/python/LlmAgent.hpp>
   #include <nlohmann/json.hpp>      // or any other JSON library
   using namespace gagent;

   class Coordinator : public python::LlmAgent {
   public:
       Coordinator() { setAgentName("coordinator"); }

   protected:
       void configure(python::PythonConfig& cfg) override {
           cfg.script        = "coordinator.py";
           cfg.system_prompt = "You distribute tasks between workers A and B. "
                               "Use the assign tool.";
       }
       // steps 2 and 3 below
   };

Step 2 - A tool
---------------

A tool is a C++ function that the LLM can ask to run. You describe it
(name, description, JSON schema of the arguments, in the MCP tool
format) and mark it ``world_effect``: it acts on the world, so it will
go through the guard.

.. code-block:: cpp

       std::map<std::string, int> load_;   // tasks assigned, per worker

       void declareTools(tools::ToolRegistry& tools) override {
           tools::ToolSpec assign;
           assign.name         = "assign";
           assign.description  = "Assigns a task to a worker (A or B)";
           assign.world_effect = true;
           assign.input_schema = R"({"type":"object",
               "properties":{"task":{"type":"string"},"worker":{"type":"string"}},
               "required":["task","worker"]})";

           tools.add(assign, [this](const std::string& args) {
               auto a = nlohmann::json::parse(args);
               ++load_[a["worker"]];
               // ... send the task to the worker (ACL message, Propose protocol...)
               return tools::ToolResult::success(R"({"ok":true})");
           });
       }

Before calling the function, gAgent checks that the arguments form a
JSON object, that ``task`` and ``worker`` are present and that they are
strings. Otherwise, the LLM receives the error ("argument manquant :
worker", i.e. missing argument) and can correct its call.

Step 3 - The guard
------------------

A validator is an application rule. It sees the proposed action (agent,
tool, arguments) and answers "accept" or "refuse, because...".

.. code-block:: cpp

       void declareValidators(tools::ToolRegistry& tools) override {
           tools.addValidator(std::make_shared<tools::FunctionValidator>(
               "capacity", [this](const tools::ProposedAction& a) {
                   if (a.tool != "assign") return tools::Verdict::accept();
                   const std::string who = nlohmann::json::parse(a.args_json)["worker"];
                   if (load_[who] >= 2)
                       return tools::Verdict::reject(who + " already has two tasks");
                   return tools::Verdict::accept();
               }));
       }

A refusal prevents execution: the tool function is not called. Several
validators can be added; they are consulted in order, the first refusal
wins, and a validator that throws an exception refuses.

Step 4 - The script: plugging in an LLM
---------------------------------------

On the Python side, ``gagent_py.llm`` does the translation with the
chosen LLM: it passes it the list of tools, turns its requests into tool
calls, sends the results back and answers the received message.

.. code-block:: python

   # coordinator.py
   from gagent_py.llm import connect, Assistant

   Assistant(connect("anthropic")).run()        # or "openai", "ollama", "echo"

Start-up:

.. code-block:: cpp

   AgentCore::initAgentSystem();
   Coordinator c;
   c.init();
   AgentCore::syncAgentSystem();

What happens
------------

An agent sends the coordinator "assign task t3 to A", while A already
has two:

.. code-block:: json

   {"action":"call","tool":"assign","args":{"task":"t3","worker":"A"},"call_id":"c3"}
   {"event":"tool_result","id":9,"call_id":"c3","tool":"assign","ok":false,
    "rejected_by":"capacity","error":"refusé par capacity : A already has two tasks"}

The LLM receives the refusal as a tool error, with its reason; it can
then propose B, or answer that no worker is free.

The JSON trace keeps every decision:

.. code-block:: bash

   jq -c 'select(.event == "action_rejected")' gagent.jsonl    # refusals and reasons
   jq -c 'select(.event == "action_validated")' gagent.jsonl   # accepted actions

Testing without an LLM
----------------------

- ``connect("echo")``: the script answers without an LLM (no key).
- ``connect(..., client=fake_client)``: a hand-written fake client
  replays LLM answers, to test tools and guard without a network.
- **Record, then replay** (``record_path`` / ``replay_path``, see
  :doc:`../pages/python_agent`): once recorded with a real LLM, the
  exchanges are replayed in simulation, without Python or an LLM. Tools
  and validators really run: the replay checks that they return the same
  results.

Checking a plan with S-Planner
------------------------------

When the LLM proposes a **sequence of actions** (a plan), a ready-made
validator, ``planning::PddlPlanValidator``, has it checked by the
S-Planner planner before anything is executed; an impossible plan is
refused with the failing step and the reason. Full tutorial:
:doc:`llm_planification`.

Going further
-------------

- Also check the ACL messages sent by the LLM:
  ``cfg.validate_send = true`` in ``configure()``.
- Long tool (planner, computation): ``spec.long_running = true``; it
  runs without blocking the agent, and in simulation its result arrives
  after ``spec.sim_duration``.
- Full reference: :doc:`../pages/python_agent` ("Tools", "Guard" and
  "Providers" sections).
