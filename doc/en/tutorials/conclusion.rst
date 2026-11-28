Going further
=============

You have covered the essentials of gAgent: the basics, FIPA ACL
communication, interaction protocols, the situated environment, LLM
agents, the platform and its tools. You have what you need to build a
complete multi-agent system.

What you can do
---------------

.. list-table::
   :widths: 30 70
   :header-rows: 0

   * - **Create agents**
     - ``Agent``, ``setup()``, ``takeDown()``, ``AgentCore``
   * - **Structure the logic**
     - ``Behaviour``, ``OneShotBehaviour``, ``CyclicBehaviour``,
       ``TickerBehaviour``, ``WakerBehaviour``
   * - **Communicate**
     - ``acl_send``, ``acl_receive``, ``ACLMessage``, FIPA performatives
   * - **Use protocols**
     - ``RequestInitiator``, ``ContractNetInitiator``,
       ``SubscribeInitiator`` and their participants
   * - **Situate agents**
     - ``Environnement``, ``VisualAgent``, ``agentview``
   * - **Integrate an LLM**
     - ``LlmAgent``, tools and guard, ``gagent_py.llm`` (Claude / OpenAI / Ollama)
   * - **Supervise**
     - ``agentmanager``, ``agentmonitor``, JSON Lines logs
   * - **Deploy**
     - ``GAGENT_ENDPOINT_<NAME>`` for multi-machine setups

Going further
-------------

**The API reference** documents all classes, methods and parameters in
detail. Use it when you need an exact signature or the options of a
constructor.

**The user guide** covers more advanced topics:

- The internal architecture of gAgent
- The AMS/DF platform in detail
- Complete FIPA ACL messaging (all performatives)
- Advanced behaviour patterns
- Structured logging and ELK/Grafana integration

**The examples** in ``examples/`` are working programs that you can
build and run directly:

.. code-block:: bash

   # Visualization - 5 agents with distinct movements
   ./build/examples/demo_visualization

   # LLM agent - questions/answers through OpenAI or Ollama
   OPENAI_API_KEY=sk-... ./build/examples/llm_agent

A few project ideas
-------------------

- **Ant simulation** - 2D environment, pheromones as shared state,
  emergent food-seeking behaviour.

- **Smart sensor network** - sensor agents publish measurements through
  Subscribe-Notify, an aggregator agent computes statistics, an alarm
  agent raises alerts through Request.

- **Multi-robot planner** - Contract Net for task allocation, AMS/DF for
  dynamic discovery of available robots.

- **Collaborative LLM assistant** - several LLM agents with different
  specializations (domain expert, moderator, synthesizer) that work
  together to answer a complex question.

Contributing
------------

The source code is available in the gAgent repository. To report a bug,
suggest an improvement or contribute code, see the
:doc:`contributing <../pages/contributing>` page.
