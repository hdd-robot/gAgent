Introduction - Multi-agent systems
==================================

Before you start coding, it helps to understand what a multi-agent
system is, how agents organize themselves, and how the gAgent platform
supports them. This page contains no code - it lays the conceptual
foundations for everything that follows.

What is a multi-agent system?
-----------------------------

A **multi-agent system** (MAS) is a program made of several autonomous
entities - the **agents** - that work together to achieve a goal.

Each agent:

- has its own **responsibilities** (its behaviours)
- **makes its decisions** independently
- can **communicate** with the other agents to cooperate, negotiate or
  coordinate

Think of a beehive: each bee is autonomous and makes its decisions on
its own, but the whole system achieves something far more complex than
a single bee could. A MAS works on the same principle.

**Why several agents rather than a single program?**

- **Decomposition** - a complex problem is split into sub-problems, each
  handled by a specialized agent.
- **Parallelism** - agents work at the same time, which speeds up
  processing.
- **Resilience** - if an agent fails, the others keep working.
- **Distribution** - agents can run on different machines, spread over
  a network.

Agents in gAgent
----------------

In gAgent, each agent is an entity that:

- runs **independently** as soon as it starts
- carries out one or more tasks (**behaviours**)
- communicates with the other agents through **FIPA ACL messages**

Agents can be on the **same machine** (communication through local
channels) or on **different machines** (communication over the
network). From the code's point of view, this changes nothing: you
always use the same ``acl_send()`` and ``acl_receive()`` functions.

.. figure:: /figures/intro-two-machines.svg
   :align: center

The FIPA platform
-----------------

In a multi-agent system, agents need a **shared infrastructure** to find
each other, identify themselves and coordinate. This is the role of the
**FIPA platform**.

The gAgent platform (``agentplatform``) is a service to start before the
agents. It provides two fundamental services: the AMS and the DF.

.. figure:: /figures/intro-platform.svg
   :align: center

The AMS - who are the agents?
-----------------------------

The **AMS** (Agent Management System) is the **official registry of the
agents** active on the platform. It is the equivalent of a phone book:
each agent registers when it starts and deregisters when it ends.

The AMS lets you:

- **Know which agents are active** at a given time
- **Know the state** of each agent (active, suspended, waiting...)
- **Control agents** remotely (suspend, wake up, delete)

When a gAgent agent starts, it registers with the AMS automatically,
without you writing a single line of code for it. When it ends, it
deregisters automatically.

.. code-block:: text

   Agent Alice starts
      -> registers with the AMS: "alice, active"

   Agent Bob starts
      -> registers with the AMS: "bob, active"

   [AMS] registry:
     alice  ->  active
     bob    ->  active

   Agent Alice ends
      -> deregisters from the AMS

   [AMS] registry:
     bob    ->  active

The platform is **not required** to run your agents. Without it, agents
run in standalone mode: they execute normally, but they are not
registered and cannot be supervised from outside.

The DF - what do the agents do?
-------------------------------

The **DF** (Directory Facilitator) is the **directory of the services**
offered by the agents. Where the AMS answers the question *"who is
active?"*, the DF answers the question *"who can do what?"*.

An agent that offers a service - computation, translation, planning,
access to a database - can register with the DF with a description of
that service. Other agents can then query the DF to find an agent able
to help them.

.. code-block:: text

   Agent Alice registers with the DF:
      type = "planning"
      ontology = "logistics"

   Agent Carol registers with the DF:
      type = "translation"
      ontology = "languages"

   Agent Bob queries the DF:
      "who does logistics planning?"
      -> answer: Alice

   Bob contacts Alice directly.

This makes it possible to build **dynamic** systems in which agents do
not know each other in advance: they discover each other when they need
to, through the DF.

Supervision tools
-----------------

The gAgent platform provides two tools to observe and control your
system in real time:

**agentmanager** - the management console

.. code-block:: bash

   agentmanager list      # lists all active agents
   agentmanager watch     # real-time display, refreshed every second
   agentmanager suspend alice   # suspend agent alice
   agentmanager wake alice      # wake it up
   agentmanager kill alice      # stop it

**agentview** - the web visualization

A lightweight web server that displays an SVG map of your agents in
real time, in a browser at ``http://localhost:8080``.

Deployment on several machines
------------------------------

A multi-agent system makes the most sense when its agents are spread
over several machines. gAgent supports this deployment natively.

By default, agents on the same machine find each other by name (local
communication). For an agent on **machine A** to send a message to an
agent on **machine B**, you just set an environment variable giving the
network address of the receiving agent:

.. code-block:: bash

   # On machine B - agent "bob" listens on the network
   GAGENT_ENDPOINT_BOB=tcp://0.0.0.0:5555 ./my_application

   # On machine A - alice knows where to find bob
   GAGENT_ENDPOINT_BOB=tcp://192.168.1.42:5555 ./my_application_alice

In the code, **nothing changes**: you still use
``acl_send("bob", message)`` exactly as if bob were on the same machine.

.. figure:: /figures/intro-tcp.svg
   :align: center

Key points
----------

- An **agent** is an autonomous entity with its own tasks and its own
  logic.
- Agents **communicate** through FIPA ACL messages, locally or over the
  network.
- The **AMS** knows which agents are active and in which state.
- The **DF** knows which services are available and who offers them.
- The **platform** is optional but recommended to supervise your
  system.
- The code is the **same** whether the agents are on one machine or
  several.

The next tutorials show you how to put all this into practice, step by
step.
