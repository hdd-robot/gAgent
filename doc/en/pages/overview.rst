Overview
========

**gAgent** (*generative Agent*) is a C++17 multi-agent platform based on
the **FIPA ACL** standard (Foundation for Intelligent Physical Agents -
Agent Communication Language).

Goal
----

The project targets **neuro-symbolic planning**: combining the rigour of
symbolic planners (HTN, PDDL) with the flexibility of language models
(LLMs), through agents that communicate in FIPA ACL.

.. figure:: /figures/overview-platform.svg
   :align: center

Technical architecture
----------------------

Each agent runs in its **own process** (``fork()``). Agents communicate
through **ZeroMQ PUSH/PULL**: each agent owns a PULL socket bound to
``ipc:///tmp/acl_<name>`` (or ``tcp://...`` across machines).

Modules
-------

.. list-table::
   :widths: 20 80
   :header-rows: 1

   * - Module
     - Role
   * - ``gagent/core``
     - Agent life cycle (``Agent``, ``Behaviour``, ``AgentCore``)
   * - ``gagent/messaging``
     - Flex/Bison FIPA ACL parser, ``ACLMessage`` serialization
   * - ``gagent/env``
     - Environment shared between agents (``Environnement``)
   * - ``gagent/utils``
     - Utilities (``Logger``, ``ErrorHandler``, UDP)

Supported standards
-------------------

- **FIPA ACL**: performatives, agent identifiers, ontologies
- **FIPA AMS**: agent life-cycle management (partial)
- **FIPA DF**: service directory (partial)
