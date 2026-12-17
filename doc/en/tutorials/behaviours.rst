3 - Behaviours
==============

A behaviour is a **task** that you give to an agent. The agent can have
several, which all run independently of one another.

This tutorial presents the available types of behaviours and when to
use them.

What is a behaviour?
--------------------

Think of an agent as an employee. This employee can have several
responsibilities at the same time: answering emails, watching a
dashboard, sending reports every hour. Each of these responsibilities
is a behaviour.

A behaviour answers two questions:

- **What to do?** -> defined in ``action()``
- **Is it finished?** -> defined in ``done()``

The gAgent engine calls ``action()`` again and again, until ``done()``
answers "yes".

----

Overview of the types
---------------------

.. list-table::
   :widths: 25 75
   :header-rows: 1

   * - Type
     - When to use it
   * - ``Behaviour``
     - When you want to control the stop condition yourself
   * - ``OneShotBehaviour``
     - A task that runs only once, then stops
   * - ``CyclicBehaviour``
     - A task that runs forever
   * - ``WakerBehaviour``
     - Wait for a given delay, then do something once
   * - ``TickerBehaviour``
     - Repeat something at a regular interval
   * - ``SequentialBehaviour``
     - Chain several sub-behaviours in order
   * - ``ParallelBehaviour``
     - Advance several sub-behaviours at each turn
   * - ``FSMBehaviour``
     - Finite state machine - one state = one behaviour

----

``Behaviour`` - the basic behaviour
-----------------------------------

This is the most flexible type. You implement ``action()`` to describe
what the agent does, and ``done()`` to say when it must stop.

**Example - an agent that counts to 10:**

.. code-block:: cpp

   class CounterBehaviour : public Behaviour {
       int count_ = 0;
   public:
       CounterBehaviour(Agent* ag) : Behaviour(ag) {}

       void action() override {
           std::cout << "Counter: " << ++count_ << std::endl;
           block(std::chrono::seconds(1));
       }

       bool done() override {
           return count_ >= 10;
       }
   };

.. note::

   ``block(d)`` gives control back to the agent thread: the next
   ``action()`` happens at most ``d`` later (earlier if a message arrives
   for this behaviour). Never call ``sleep()`` in ``action()``: the
   behaviours of an agent take turns on a single thread, and a wait would
   block them all.

You can also use ``onStart()`` and ``onEnd()`` to run code only once,
at the beginning and at the end:

.. code-block:: cpp

   class WithInitBehaviour : public Behaviour {
       int count_ = 0;
   public:
       WithInitBehaviour(Agent* ag) : Behaviour(ag) {}

       void onStart() override {
           std::cout << "Task starting." << std::endl;
       }

       void action() override {
           std::cout << "Working... (" << ++count_ << ")" << std::endl;
           block(std::chrono::seconds(1));
       }

       bool done() override {
           return count_ >= 5;
       }

       void onEnd() override {
           std::cout << "Task finished." << std::endl;
       }
   };

----

``OneShotBehaviour`` - doing something only once
------------------------------------------------

The behaviour runs exactly once, then stops automatically. You do not
have to implement ``done()``.

Useful for: an initialization, sending a start-up message, writing a
log file, an action triggered by an event.

**Example - sending a notification at start-up:**

.. code-block:: cpp

   class StartupNotification : public OneShotBehaviour {
   public:
       StartupNotification(Agent* ag) : OneShotBehaviour(ag) {}

       void action() override {
           std::cout << "Agent started, notification sent." << std::endl;
           // send a message, write to a file, etc.
       }
   };

----

``CyclicBehaviour`` - running forever
-------------------------------------

The behaviour never stops by itself. You do not have to implement
``done()``. The agent keeps going until it is told to stop (Ctrl+C or
``doDelete()``).

Useful for: watching a data source continuously, listening for incoming
messages, keeping a state active at all times.

**Example - watching a value continuously:**

.. code-block:: cpp

   class MonitoringBehaviour : public CyclicBehaviour {
   public:
       MonitoringBehaviour(Agent* ag) : CyclicBehaviour(ag) {}

       void action() override {
           float temperature = readTemperature();  // your function
           if (temperature > 80.0f) {
               std::cout << "ALERT: critical temperature!" << std::endl;
           }
           block(std::chrono::seconds(5));  // checks again in 5 seconds
       }
   };

----

``WakerBehaviour`` - waiting, then acting
-----------------------------------------

The behaviour waits for a given delay (in milliseconds), then runs
``onWake()`` once and stops. It is the equivalent of a timer.

Useful for: triggering an action after a delay, simulating a processing
time, scheduling a deferred task.

**Example - sending a report 30 seconds after start-up:**

.. code-block:: cpp

   class DelayedReport : public WakerBehaviour {
   public:
       DelayedReport(Agent* ag) : WakerBehaviour(ag, 30000) {}
       //                                              ^
       //                                         30,000 ms = 30 s

       void onWake() override {
           std::cout << "30 seconds elapsed - sending the report." << std::endl;
           // build and send the report
       }
   };

----

``TickerBehaviour`` - repeating at a regular interval
-----------------------------------------------------

The behaviour calls ``onTick()`` every N milliseconds, forever. It is
the equivalent of a clock or a periodic timer.

Useful for: sending regular updates, collecting metrics, publishing a
state every X seconds.

**Example - publishing the agent's state every 10 seconds:**

.. code-block:: cpp

   class StatePublisher : public TickerBehaviour {
   public:
       StatePublisher(Agent* ag) : TickerBehaviour(ag, 10000) {}
       //                                               ^
       //                                          10,000 ms = 10 s

       void onTick() override {
           std::cout << "State: running." << std::endl;
           // publish the state, update a database, etc.
       }
   };

----

Combining several behaviours
----------------------------

An agent can have as many behaviours as needed. They take turns on the
agent thread, each independently of the others.

**Example - a supervision agent with three tasks:**

.. code-block:: cpp

   class SupervisionAgent : public Agent {
   public:
       void setup() override {
           // Sends a start-up notification (only once)
           addBehaviour(new StartupNotification(this));

           // Watches the temperature continuously
           addBehaviour(new MonitoringBehaviour(this));

           // Publishes a report every 10 seconds
           addBehaviour(new StatePublisher(this));
       }
   };

The three tasks start as soon as the agent starts. The agent stops when
all its behaviours are finished - here, since ``MonitoringBehaviour``
and ``StatePublisher`` are cyclic, the agent runs until Ctrl+C.

----

Composite behaviours
--------------------

Composite behaviours **orchestrate** several sub-tasks inside a single
behaviour. They are added to the agent like any other behaviour, but
delegate their execution to children.

.. note::

   Like all the behaviours of the agent, the sub-behaviours of a
   composite run on the agent thread, one at a time. A composite is
   blocked when its active children are, and woken up when one of them
   wakes up. For a long computation, use ``runAsync()``; for blocking
   code, ``addThreadedBehaviour()``.

``SequentialBehaviour`` - chaining steps in order
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Runs the sub-behaviours **one by one**, in the order they were added. As
soon as a child is finished (``done()`` returns ``true``), the next one
starts.

**Example - a three-step process:**

.. code-block:: cpp

   class InitStep : public OneShotBehaviour {
   public:
       InitStep(Agent* ag) : OneShotBehaviour(ag) {}
       void action() override {
           std::cout << "Step 1: initialization" << std::endl;
       }
   };

   class ProcessingStep : public Behaviour {
       int steps_ = 0;
   public:
       ProcessingStep(Agent* ag) : Behaviour(ag) {}
       void action() override {
           std::cout << "Step 2: processing " << ++steps_ << "/3" << std::endl;
           block(std::chrono::seconds(1));
       }
       bool done() override { return steps_ >= 3; }
   };

   class ConclusionStep : public OneShotBehaviour {
   public:
       ConclusionStep(Agent* ag) : OneShotBehaviour(ag) {}
       void action() override {
           std::cout << "Step 3: final report" << std::endl;
       }
   };

   class MyAgent : public Agent {
   public:
       void setup() override {
           auto* seq = new SequentialBehaviour(this);
           seq->addSubBehaviour(new InitStep(this));
           seq->addSubBehaviour(new ProcessingStep(this));
           seq->addSubBehaviour(new ConclusionStep(this));
           addBehaviour(seq);
       }
   };

``ParallelBehaviour`` - several tasks in a single behaviour
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Calls ``action()`` on all children at each tick. The end condition can
be configured:

- ``WhenDone::ALL`` (default) - waits until **all** children are finished
- ``WhenDone::ANY`` - ends as soon as **one** child is finished

**Example - waiting until two sensors are ready:**

.. code-block:: cpp

   class SensorReading : public Behaviour {
       std::string name_;
       int readings_ = 0;
   public:
       SensorReading(Agent* ag, std::string name)
           : Behaviour(ag), name_(std::move(name)) {}

       void action() override {
           std::cout << name_ << ": reading " << ++readings_ << std::endl;
           block(std::chrono::seconds(1));
       }
       bool done() override { return readings_ >= 5; }
   };

   class MyAgent : public Agent {
   public:
       void setup() override {
           // Ends when BOTH sensors have made 5 readings
           auto* par = new ParallelBehaviour(this, ParallelBehaviour::WhenDone::ALL);
           par->addSubBehaviour(new SensorReading(this, "Sensor-A"));
           par->addSubBehaviour(new SensorReading(this, "Sensor-B"));
           addBehaviour(par);
       }
   };

``FSMBehaviour`` - finite state machine
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Each state is a behaviour. When a state is finished, its
``exitValue()`` method decides the next transition.

**Simple example - traffic light (Red -> Green -> Amber):**

.. code-block:: cpp

   class LightState : public OneShotBehaviour {
       std::string colour_;
       int exit_val_;
   public:
       LightState(Agent* ag, std::string colour, int exit_val)
           : OneShotBehaviour(ag), colour_(std::move(colour))
           , exit_val_(exit_val) {}

       void action() override {
           std::cout << "Light: " << colour_ << std::endl;
           block(std::chrono::seconds(2));
       }
       int exitValue() override { return exit_val_; }
   };

   class TrafficLightAgent : public Agent {
   public:
       void setup() override {
           auto* fsm = new FSMBehaviour(this);

           fsm->registerFirstState(new LightState(this, "RED",   0), "red");
           fsm->registerState     (new LightState(this, "GREEN", 0), "green");
           fsm->registerLastState (new LightState(this, "AMBER", 0), "amber");

           fsm->registerDefaultTransition("red",   "green");
           fsm->registerDefaultTransition("green", "amber");
           // amber is a "last" state: no further transition needed

           addBehaviour(fsm);
       }
   };

For an FSM that loops forever, use normal states (not ``last``) with a
transition back to the start:

.. code-block:: cpp

   fsm->registerState(new LightState(this, "RED",   0), "red");
   fsm->registerState(new LightState(this, "GREEN", 0), "green");
   fsm->registerState(new LightState(this, "AMBER", 0), "amber");

   fsm->registerDefaultTransition("red",   "green");
   fsm->registerDefaultTransition("green", "amber");
   fsm->registerDefaultTransition("amber", "red");   // <- loop

   fsm->registerFirstState(/* same state */ ..., "red");

**Time limit on a state.** If the state has not finished in time, it is stopped
(``onEnd()``) and the machine moves to the given state:

.. code-block:: cpp

   fsm->registerTimeout("waiting", std::chrono::seconds(5), "fallback");

The delay restarts each time the state is entered. A running ``action()`` is
never interrupted: a state that blocks also delays its own time limit.

----

**Example with a graph - vending machine**

The graph below shows the states and the conditional transitions. The
labels on the arrows are the values returned by ``exitValue()``.

.. figure:: /figures/fsm-vending.svg
   :align: center

From the graph to the code:

.. code-block:: cpp

   // -- States ---------------------------------------------------------------

   // Waits for a coin to be inserted (simulated by a delay).
   // exitValue 0 = coin detected
   class WaitingState : public Behaviour {
       int ticks_ = 0;
   public:
       WaitingState(Agent* ag) : Behaviour(ag) {}
       void onStart() override {
           std::cout << "[vending] Waiting for a coin...\n";
           ticks_ = 0;
       }
       void action() override { ticks_++; block(std::chrono::seconds(1)); }
       bool done()   override { return ticks_ >= 2; }    // 2 s = coin inserted
       int  exitValue() override { return 0; }
   };

   // Simulates the choice of a product.
   // exitValue 0 = product selected, 1 = cancelled
   class SelectionState : public Behaviour {
       int choice_ = 0;
   public:
       SelectionState(Agent* ag) : Behaviour(ag) {}
       void onStart() override {
           std::cout << "[vending] Selecting the product...\n";
           choice_ = 0;
       }
       void action() override { choice_++; block(std::chrono::seconds(1)); }
       bool done()   override { return choice_ >= 1; }
       // 0 = product chosen, 1 = cancelled (simulated by parity)
       int  exitValue() override { return (choice_ % 2 == 0) ? 1 : 0; }
   };

   // Checks the stock.
   // exitValue 0 = in stock, 1 = out of stock
   class CheckState : public OneShotBehaviour {
       bool in_stock_;
   public:
       CheckState(Agent* ag, bool in_stock)
           : OneShotBehaviour(ag), in_stock_(in_stock) {}
       void action() override {
           std::cout << "[vending] Stock check: "
                     << (in_stock_ ? "OK" : "out of stock") << "\n";
       }
       int exitValue() override { return in_stock_ ? 0 : 1; }
   };

   class DispenseState : public OneShotBehaviour {
   public:
       DispenseState(Agent* ag) : OneShotBehaviour(ag) {}
       void action() override {
           std::cout << "[vending] Product dispensed!\n";
       }
   };

   class CancelState : public OneShotBehaviour {
   public:
       CancelState(Agent* ag) : OneShotBehaviour(ag) {}
       void action() override {
           std::cout << "[vending] Coins returned, operation cancelled.\n";
       }
       int exitValue() override { return 0; }   // -> back to WAITING
   };

   // -- Agent ----------------------------------------------------------------

   class VendingAgent : public Agent {
   public:
       void setup() override {
           auto* fsm = new FSMBehaviour(this);

           // States
           fsm->registerFirstState(new WaitingState(this),      "waiting");
           fsm->registerState     (new SelectionState(this),    "selection");
           fsm->registerState     (new CheckState(this, true),  "check");
           fsm->registerLastState (new DispenseState(this),     "dispense");
           fsm->registerState     (new CancelState(this),       "cancelled");

           // Transitions from WAITING
           fsm->registerTransition("waiting",   "selection", 0); // coin OK

           // Transitions from SELECTION
           fsm->registerTransition("selection", "check",     0); // product chosen
           fsm->registerTransition("selection", "cancelled", 1); // cancelled

           // Transitions from CHECK
           fsm->registerTransition("check",     "dispense",  0); // in stock
           fsm->registerTransition("check",     "cancelled", 1); // out of stock

           // CANCELLED goes back to WAITING
           fsm->registerDefaultTransition("cancelled", "waiting");

           addBehaviour(fsm);
       }
   };

.. note::

   ``registerLastState`` marks ``dispense`` as a terminal state: the FSM
   stops as soon as this state is finished. ``cancelled`` is an ordinary
   state with a transition back to ``waiting`` - the machine keeps
   serving.

----

Summary
-------

.. list-table::
   :widths: 28 22 50
   :header-rows: 1

   * - Type
     - To implement
     - Behaviour
   * - ``Behaviour``
     - ``action()``, ``done()``
     - Stops when ``done()`` returns ``true``
   * - ``OneShotBehaviour``
     - ``action()``
     - Runs only once, then stops
   * - ``CyclicBehaviour``
     - ``action()``
     - Runs forever
   * - ``WakerBehaviour``
     - ``onWake()``
     - Waits N milliseconds, runs ``onWake()``, stops
   * - ``TickerBehaviour``
     - ``onTick()``
     - Runs ``onTick()`` every N milliseconds, forever
   * - ``SequentialBehaviour``
     - ``addSubBehaviour()``
     - Chains the children in order
   * - ``ParallelBehaviour``
     - ``addSubBehaviour()``
     - Ticks all children at each turn (ALL or ANY)
   * - ``FSMBehaviour``
     - ``registerFirstState()``, ``registerTransition()``
     - State machine, transitions through ``exitValue()``
