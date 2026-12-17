VI - Reproducible simulation
============================

A multi-agent experiment must be replayable identically: same delays,
same losses, same deadlines, same trace. Real time and the network do
not allow this. gAgent's **simulation mode** runs the same agents, the
same behaviours and the same protocols in a single process, in
**virtual time**, on a simulated network whose delays and losses you
set.

Guarantee: **same seed and same parameters -> same JSON Lines trace,
byte for byte**, from one run to the next and from one process to
another (same binary, same platform).

Principle
---------

.. code-block:: text

   Real mode                              Simulation mode
   ------------------------------         ------------------------------
   one process per agent (fork)           all agents, one process
   one agent thread                       a single thread
   ZeroMQ                                 SimTransport (delay, loss)
   real clock                             virtual clock
   ag.init()                              sim.add(ag)

``SimExecutor`` keeps a queue of timed events (message deliveries, ends
of computations, deadlines). It runs the ready behaviours, then **jumps**
straight to the next event: one hour of protocol is simulated in a few
milliseconds. An ``action()`` takes zero virtual time.

The agents' code does not change: ``block()``, ``receive()``, ``now()``
and the protocols' deadlines go through the executor's clock.

A complete example
------------------

``examples/sim_delegation.cpp``: a coordinator assigns 20 tasks to a
worker (capacity 15) with the FIPA Propose protocol, on a network that
loses 10% of the messages.

.. code-block:: cpp

   #include <gagent/core/Executor.hpp>
   #include <gagent/protocols/Propose.hpp>
   using namespace std::chrono_literals;

   // The worker accepts as long as it has capacity left.
   class Worker : public ProposeResponder {
   public:
       explicit Worker(Agent* ag) : ProposeResponder(ag, "worker") {}
       Decision evaluateProposal(const ACLMessage& proposal) override {
           if (accepted_ >= 15) return Decision::Reject;
           ++accepted_;
           return Decision::Accept;
       }
   private:
       int accepted_ = 0;
   };

   int main() {
       SimExecutor::Options o;
       o.seed               = 42;                         // seed
       o.default_link.delay = laws::uniform(5ms, 50ms);   // delay per trip
       o.default_link.loss  = 0.10;                       // 10% losses
       SimExecutor sim(o);

       sim.add(worker);         // no init(): no fork
       sim.add(coordinator);
       sim.runUntil(time::fromMicros(60'000'000));        // 60 virtual seconds
   }

Simplified excerpt: the full example also handles retries and makes the
worker idempotent (a retried proposal gets the same answer). Output
(seed 42; the example prints in French):

.. code-block:: text

   $ ./build/examples/sim_delegation --trace delegation.jsonl
   Délégation simulée (graine 42, perte 10 %)
     tâches acceptées       : 15
     refusées (capacité)    : 5
     abandonnées (3 échecs) : 0
     tentatives             : 26
     messages : 48 envoyés, 42 livrés, 6 perdus
     fin des délégations à 2358 ms virtuelles

That is: 15 tasks accepted, 5 refused (capacity), 0 abandoned after 3
failures, 26 attempts; 48 messages sent, 42 delivered, 6 lost;
delegations finished at 2358 virtual ms.

Six lost messages cost six retries: each proposal concerned expired
after 200 ms (virtual time), then the coordinator sent it again. With
``--seed 43`` the losses fall elsewhere; with ``--seed 42`` they fall
again at exactly the same place.

Setting up the network
----------------------

Each "sender -> receiver" link follows a ``LinkModel``:

.. list-table::
   :widths: 25 75
   :header-rows: 1

   * - Field
     - Role
   * - ``delay``
     - distribution of the per-message delay: ``laws::constant``,
       ``uniform``, ``exponential``, ``lognormal``, ``empirical``
       (rounded to the µs)
   * - ``loss``
     - loss probability, independent for each message
   * - ``fifo``
     - true (default): messages on a link do not overtake each other, as
       with ZeroMQ over TCP

.. code-block:: cpp

   // A particular link: slow and unreliable
   messaging::LinkModel satellite;
   satellite.delay = laws::lognormal(std::log(300'000.0), 0.3);   // ~300 ms
   satellite.loss  = 0.25;
   sim.simTransport().setLink("rover", "base", satellite);

   auto st = sim.simTransport().stats();   // sent, delivered, lost

Each link draws its values from **its own** random stream, derived from
the seed and the name of the link: adding an agent does not change the
draws of the others. At each send, the loss then the delay are always
drawn, so changing the loss probability does not shift the delays.

Modelling a computation time
----------------------------

An ``action()`` takes no virtual time. A deliberation time (planner,
LLM) is declared with ``runAsync``:

.. code-block:: cpp

   void action() override {
       if (!plan_) {
           AsyncOptions opt;
           opt.sim_duration = laws::exponential(40ms);   // simulated deliberation time
           plan_ = runAsync([p = problem_] { return planner.solve(p); }, opt);
           block();
           return;
       }
       if (!plan_->ready()) { block(); return; }          // not before t + delta
       execute(plan_->get());
   }

In simulation, the computation runs in place, but its result only
becomes visible at **t + delta**: the agent keeps answering messages in
the meantime. In real time, the same code hands the computation to a
worker pool.

Scheduling a failure
--------------------

``kill()``, ``suspend()`` and ``resume()`` hit an agent at a virtual instant. The
same scenario gives the same trace on every run.

.. code-block:: cpp

   using namespace std::chrono_literals;
   const auto t0 = sim.now();
   sim.suspend(client, t0 + 150ms);
   sim.resume(client, t0 + 320ms);
   sim.kill(server, t0 + 400ms);
   sim.schedule(t0 + 700ms, [&] { sim.add(server2); });   // restart

- ``kill()`` mimics a killed process: no ``takeDown()``, no ``onEnd()``, and the
  messages that reach it afterwards are lost (``acl_drop``, ``no_such_agent``).
  An agent with the same name can be added later.
- ``suspend()`` keeps messages and deadlines; they are handled on ``resume()``.

The trace records ``agent_lifecycle`` with the state ``killed``, ``suspended`` or
``waking``.

The trace
---------

``--trace`` (or ``Logger::setJsonSink``) records one JSON line per
event, timestamped in virtual time:

.. code-block:: text

   {"ts":"1970-01-01T00:00:00.000Z","vt_us":0,"event":"acl_drop","from":"coordinateur","to":"executant","perf":"propose","conv":"prp-coordinateur-1","reason":"sim_loss"}
   {"ts":"1970-01-01T00:00:00.210Z","vt_us":210176,"event":"acl_recv","to":"executant","from":"coordinateur","perf":"propose","conv":"prp-coordinateur-2","content":"tache-0"}

- ``vt_us``: virtual time in microseconds;
- ``acl_send`` / ``acl_recv``: send and delivery;
- ``acl_drop``: lost message (``sim_loss``) or unknown receiver
  (``no_such_agent``);
- ``acl_unclaimed``: message that arrived but was claimed by no
  behaviour (for example an answer that arrived after the deadline);
- ``async_start`` / ``async_end``: ``runAsync`` computations.

It can be analysed with ``jq``:

.. code-block:: bash

   jq -c 'select(.event == "acl_drop")' delegation.jsonl     # losses
   jq -s 'map(select(.event == "acl_recv")) | length' delegation.jsonl

Reproducibility: what you need to know
--------------------------------------

- The guarantee holds for the same binary on the same platform. The
  ``uniform``, ``constant`` and ``empirical`` distributions are computed
  with integers and give the same values everywhere; ``exponential`` and
  ``lognormal`` go through the system's math library, which can differ
  from one platform to another.
- Agents must have a name (``setAgentName``); otherwise ``SimExecutor``
  names them ``agent-0``, ``agent-1``... in the order they were added.
  The order of addition is part of the parameters.
- No ``ThreadedBehaviour`` in simulation (refused at run time): a thread
  would make the order of events unpredictable. ``PythonBehaviour`` with
  a real script is excluded too; for an LLM agent, record its exchanges
  in real mode, then **replay** them (``PythonConfig::record_path``, then
  ``replay_path``, see :doc:`../pages/python_agent`).
- A behaviour that never blocks would keep the simulation at a constant
  time; ``SimExecutor`` then stops and traces ``sim_livelock``.
- ``run()`` stops when nothing more is scheduled; with behaviours that
  wake up periodically (``TickerBehaviour``, participants with
  ``tick_ms``), use ``runUntil(t)`` or ``Options::horizon``.

The ``sim_delegation`` example is also a test: CTest replays it with
seed 42 and compares its trace, byte for byte, with the versioned
reference ``tests/data/sim_delegation_seed42.jsonl``.
