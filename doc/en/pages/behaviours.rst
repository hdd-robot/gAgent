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

Who owns a behaviour
--------------------

``addBehaviour(Behaviour*)`` leaves the behaviour to the caller: the agent
never frees it, whether it comes from ``new``, from a ``std::unique_ptr``
kept elsewhere or from a member of the agent; its state can therefore be read
after it ends. Once finished, it is removed from the run list.

``addBehaviour(std::unique_ptr<Behaviour>)`` hands it to the agent, which
frees it as soon as it is finished (after ``onEnd()``), or at the latest with
the agent: this is the form to use for behaviours created along the way, one
per conversation, that nobody keeps. Do not keep a pointer to such a
behaviour beyond its end. A computation started with ``runAsync()`` may end
after its behaviour was destroyed: the wake-up then has no effect.

.. code-block:: cpp

   addBehaviour(std::make_unique<MyRequest>(this, "alice", "bob"));

Exception in a behaviour
------------------------

An exception that leaves ``action()``, ``done()`` or ``onEnd()`` is traced
(``behaviour_exception``, and a message on standard error), then the agent
stops as after ``doDelete()``: ``takeDown()`` is called and the agent is
removed from the platform. The other agents go on.

The stop does not go unnoticed. The agent tells the AMS with the reason: its
subscribers (``AMSWatchBehaviour``, see :doc:`platform`) receive the ``dead``
event, whose ``reason`` holds the text of the exception. It also removes
itself from the DF, under its name and under the name of each of its queues:
the DF no longer advertises the skills of an agent that no longer answers.
This holds for an agent process as well as for an agent of an executor
connected to the platform (ZeroMQ transport); a simulated agent is not
registered there.

``addBehaviour(nullptr)`` adds nothing.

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
