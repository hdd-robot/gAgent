2 - Structuring your main
=========================

Every gAgent program follows the same skeleton in ``main()``. This
tutorial explains the role of each building block, without going into
technical details.

The basic skeleton
------------------

.. code-block:: cpp

   #include <gagent/core/Agent.hpp>
   #include <gagent/core/Behaviour.hpp>
   #include <gagent/core/AgentCore.hpp>

   using namespace gagent;

   class MyBehaviour : public Behaviour { /* ... */ };

   class MyAgent : public Agent {
   public:
       void setup() override {
           addBehaviour(new MyBehaviour(this));
       }
   };

   int main() {
       AgentCore::initAgentSystem();   // 1. prepare the environment
       MyAgent agent;
       agent.init();                   // 2. start the agent
       AgentCore::syncAgentSystem();   // 3. wait for the end
       return 0;
   }

``initAgentSystem()`` - preparing the environment
-------------------------------------------------

This is the first thing to call, **before anything else**. It prepares
the environment in which your agents will live:

- It makes sure that if you press **Ctrl+C**, all agents stop cleanly,
  without leaving orphan processes in the background.

- It reads the ``config.cfg`` file if you have one, to know where to
  find the FIPA platform. Without this file, agents still work in
  standalone mode.

Think of ``initAgentSystem()`` as switching on the dashboard before
starting the engine - you do it once, first.

``agent.init()`` - starting an agent
------------------------------------

This is where the agent comes to life. As soon as ``init()`` is called,
the agent starts and begins working **independently**: you do not have
to wait for it to finish before starting other agents.

.. code-block:: cpp

   AgentA a;  a.init();   // A starts
   AgentB b;  b.init();   // B starts right after
   // A and B now run in parallel

You can start as many agents as you want, one after the other.

``syncAgentSystem()`` - waiting for the end
-------------------------------------------

``syncAgentSystem()`` makes the main program wait until **all** agents
have finished. A single call is enough, however many agents were
started.

.. code-block:: cpp

   AgentA a;  a.init();
   AgentB b;  b.init();
   AgentC c;  c.init();

   AgentCore::syncAgentSystem();  // waits until A, B and C have all finished

Stopping the simulation
-----------------------

The simulation stops in two ways:

- **Naturally** - when an agent has finished all its work (all its
  behaviours are done), it shuts down by itself. When all agents are
  shut down, the program ends.

- **Ctrl+C** - at any time, Ctrl+C stops all agents cleanly. This is
  what ``initAgentSystem()`` set up. Each agent goes through ``takeDown()``
  and deregisters from the platform; an agent still running after 3
  seconds is killed. A second Ctrl+C stops stuck agents at once.
  ``kill <program pid>`` does the same.

- **A single agent** - ``kill <agent pid>`` (SIGTERM) stops only that
  agent, cleanly; the others keep running.

.. note::

   To shut down a specific agent from the code without stopping
   everything, use ``agent.doDelete()``.

``setup()`` - giving the agent its tasks
----------------------------------------

``setup()`` is the method you implement in your agent to give it its
tasks at start-up. This is where, and only where, you add behaviours
with ``addBehaviour()``.

.. code-block:: cpp

   class MyAgent : public Agent {
   public:
       void setup() override {
           addBehaviour(new TaskA(this));
           addBehaviour(new TaskB(this));
           // TaskA and TaskB take turns on the agent thread
       }
   };

If you add several behaviours, they all run **one after the other, in
turn**, each independently of the others (see :doc:`behaviours`).

``action()`` and ``done()`` - the cycle of a behaviour
------------------------------------------------------

A behaviour is a task that the agent repeats in a loop. The engine calls
``action()`` again and again, until ``done()`` says it is finished.

.. figure:: /figures/behaviour-cycle.svg
   :align: center

You also have two optional methods to prepare and clean up:

.. code-block:: cpp

   class MyBehaviour : public Behaviour {
       int count_ = 0;
   public:
       MyBehaviour(Agent* ag) : Behaviour(ag) {}

       void onStart() override {
           // called only once, at start-up
           std::cout << "Starting!" << std::endl;
       }

       void action() override {
           std::cout << "tick " << ++count_ << std::endl;
           block(std::chrono::seconds(1));
       }

       bool done() override {
           return count_ >= 5;  // stop after 5 runs
       }

       void onEnd() override {
           // called only once, at the end
           std::cout << "Finished." << std::endl;
       }
   };

.. tip::

   If you want a behaviour that runs forever without a stop condition,
   make your class inherit from ``CyclicBehaviour`` instead of
   ``Behaviour`` - you then do not need to implement ``done()``. For a
   task that runs only once, use ``OneShotBehaviour``.
