10 - The situated MAS: what is an environment?
==============================================

In a multi-agent system, agents do not live in a vacuum. They act
*somewhere*. The space in which agents exist, perceive and act is
called the **environment**.

A MAS is said to be **situated** when its agents have a physical or
symbolic presence in a shared space - they have a position, sensors,
effectors, and their actions have an effect on the world around them.

The scientific debate
---------------------

The notion of environment in MAS has long divided the community. Two
schools of thought disagree.

**The minimalist school**

For researchers such as Russell & Norvig or Wooldridge, a MAS can be
reduced to a set of agents that exchange messages. The state of the
world is *represented* in the messages themselves: an agent
communicates its position, its state, its observations to its
neighbours. There is no need for a separate shared space - messaging
*is* the environment.

This view is attractive for its simplicity. It suits distributed
information processing systems, service orchestrators, or purely
cognitive agents very well.

**The situated school**

For other researchers - Rodney Brooks, Jacques Ferber (author of
*Multi-Agent Systems*, 1999), or Danny Weyns - the environment is a
first-class entity of the MAS, not an implementation detail.

Their arguments:

- An agent without an environment *perceives* nothing - it only reacts
  to messages, with no grounding in reality.
- The environment provides **indirect coupling** between agents: two
  agents can interact without knowing each other, simply by changing
  the shared space (like ants with pheromones).
- It makes it possible to model **emergent** phenomena: complex
  behaviours that arise from local interaction between agents and the
  environment, without central coordination.
- In robotics, simulation or game applications, an explicit environment
  is unavoidable.

**And in practice?**

Both positions have their merits, depending on the type of system. A
MAS of conversational or planning agents does not need a 2D space. A
MAS simulating ants, robots, or agents moving on a map absolutely does.

gAgent's position
-----------------

gAgent takes a pragmatic position: **the environment is optional**. You
can build a purely message-based multi-agent system, without an
environment. But if your application needs a shared space - positions,
sensors, real-time visualization - the environment is available
natively.

.. figure:: /figures/env-situated.svg
   :align: center

In the situated MAS, agents have a **position** in space. They can
move, interact with their neighbourhood, and their state is visible in
the real-time visualization.

What gAgent calls an environment
--------------------------------

In gAgent, the environment plays three roles:

1. **State receiver** - it collects the attributes of each agent
   (position, colour, value...), and the objects agents describe in it.

2. **Shared memory** - it holds these entries, dated and numbered,
   deletes them when their lifetime ends, and notifies subscribers of
   every change.

3. **Visualization gateway** - it exposes this state through a Unix
   socket that ``agentview`` queries in real time to draw the map.

The rest of this chapter explains how to code all this in practice.
