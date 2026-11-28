Behaviours
==========

A ``Behaviour`` is the unit of behaviour of an agent. The behaviours of an
agent are **cooperative**: a single thread, the agent thread, runs them
one at a time in the agent process. ``action()`` must therefore never
block: to wait, a behaviour calls ``block()``, ``block(d)`` or
``blockUntil(t)`` and returns; it is woken up by a message routed to it,
by the deadline, by ``restart()`` or when a ``runAsync()`` finishes.

Hierarchy
---------

.. figure:: /figures/behaviours-hierarchy.svg
   :align: center

Usage
-----

Creating a behaviour
~~~~~~~~~~~~~~~~~~~~

.. code-block:: cpp

   class MyBehaviour : public Behaviour {
       int count_ = 0;
   public:
       MyBehaviour(Agent* ag) : Behaviour(ag) {}

       void action() override {
           // behaviour logic
           count_++;
       }

       bool done() override {
           return count_ >= 10;  // stop after 10 iterations
       }

       void onStart() override { /* called before the loop */ }
       void onEnd()   override { /* called after the loop */ }
   };

Registering it in setup()
~~~~~~~~~~~~~~~~~~~~~~~~~

.. code-block:: cpp

   void MyAgent::setup() override {
       addBehaviour(new MyBehaviour(this));
   }

.. warning::

   ``TickerBehaviour`` and ``CyclicBehaviour`` declare ``done()`` as
   ``final``. If you need a behaviour that stops on a condition, inherit
   directly from ``Behaviour``.

TickerBehaviour
---------------

.. code-block:: cpp

   class MyTicker : public TickerBehaviour {
   public:
       MyTicker(Agent* ag) : TickerBehaviour(ag, 1000) {}  // 1000 ms

       void onTick() override {
           std::cout << "tick!\n";
       }
       // done() is final -> runs forever
   };

WakerBehaviour
--------------

.. code-block:: cpp

   class MyWaker : public WakerBehaviour {
   public:
       MyWaker(Agent* ag) : WakerBehaviour(ag, 5000) {}  // fires after 5 s

       void onWake() override {
           std::cout << "woken up!\n";
       }
   };

Execution and parallelism
-------------------------

The behaviours of an agent run **one at a time** on the agent thread (one
``action()`` per turn, in the order they were added). They share the
agent state without locks. The agent stops when all its behaviours are
finished, or on ``doDelete()``.

.. figure:: /figures/agent-threads.svg
   :align: center

Parallelism is **on demand**: a long computation goes through
``runAsync(f)`` (worker pool, result delivered on the agent thread);
existing blocking code goes through ``ThreadedBehaviour`` or
``addThreadedBehaviour(b)``. See :doc:`migration`.
