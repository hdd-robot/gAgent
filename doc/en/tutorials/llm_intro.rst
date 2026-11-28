15 - LLM agents: neuro-symbolic coupling
========================================

So far, the agents you have seen make their decisions **symbolically**:
explicit rules, coded behaviours, deterministic logic. This is powerful
for structured tasks, but limited when faced with open problems,
natural language, or unforeseen situations.

**Large language models** (LLMs) bring the ability to reason in natural
language, to understand ambiguous instructions, and to generate answers
suited to the context. But an LLM alone has no persistent memory, no
identity, and cannot interact with other agents.

gAgent combines the two: the **FIPA structure** gives the agent its life
cycle, its messaging, its registration with the AMS - and the **LLM**
drives its decision making.

The basic idea
--------------

Instead of writing the logic of the agent in C++, you delegate this
logic to a **Python script** that calls an LLM. The Python script
receives the agent's events (ACL messages received, periodic ticks) and
returns the actions to perform (send a message, delete itself, do
nothing).

.. figure:: /figures/llm-architecture.svg
   :align: center

Why this architecture?
----------------------

- **Separation of concerns** - C++ handles the FIPA protocol, Python
  handles the intelligence. You can change LLM (OpenAI, Claude,
  Ollama...) without touching the C++ code.

- **Conversation memory** - the Python script keeps a history of the
  exchanges, which the LLM does not do natively.

- **Multi-model** - in the same MAS, you can have one agent driven by
  GPT-4o, another by Claude, a third by a local Ollama model.

- **Degraded mode** - if no API key is available, the script can run in
  echo mode or with a local model.

What gAgent provides
--------------------

- **``PythonBehaviour``** (C++) - starts the Python script as a
  subprocess and orchestrates the communication through JSON on
  ``stdin``/``stdout``.

- **``gagent_py``** (Python) - a lightweight library that handles the
  JSON protocol on the Python side. You only override ``on_message()``
  and ``on_tick()``.

- **``LlmAgent``** (C++) - the simplest way to create an LLM agent: you
  inherit from it and describe the script, the tools and the guard.

- **Tools and guard** - the C++ agent offers functions (tools) to the
  LLM; those that act on the world only run if the agent's validators
  accept them. **The LLM proposes, the agent checks, then executes.**

- **``gagent_py.llm``** (Python) - ready-made providers for Claude,
  OpenAI and Ollama: they translate the tools and the answers into the
  format of each service.

Supported LLMs
--------------

Any LLM reachable from Python is compatible:

.. list-table::
   :widths: 30 70
   :header-rows: 1

   * - LLM
     - Access
   * - **OpenAI** (GPT-4o, GPT-4o-mini...)
     - ``pip install openai`` + ``OPENAI_API_KEY``
   * - **Anthropic** (Claude Opus, Sonnet, Haiku...)
     - ``pip install anthropic`` + ``ANTHROPIC_API_KEY``
   * - **Ollama** (Llama 3, Mistral...)
     - ``ollama run llama3`` - local API, no key
   * - **Any other LLM**
     - Any Python library or HTTP API

The rest of this chapter explains how to write the Python script (next
page), how to plug it into a C++ agent (the page after), then how to
give tools to the LLM under the control of a guard
(:doc:`llm_outils`).
