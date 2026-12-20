DF and AMS through FIPA messages
================================

The DF (service directory) and the AMS (agent registry) can be reached in two
ways:

- through the platform **text protocol** (``DFClient``, ``AMSClient``, see
  :doc:`platform`): fast, specific to gAgent;
- through **ACL messages**, as FIPA requires (SC00023K): two reception agents,
  ``df`` and ``ams``, receive requests with protocol ``fipa-request``, language
  ``fipa-sl`` and ontology ``fipa-agent-management``.

Both doors open on the same directory: what is registered through one is found
through the other. Nothing changes for existing code.

.. code-block:: cpp

   #include <gagent/fipa/Client.hpp>

   using namespace gagent;

Everything lives in the ``gagent::fipa`` namespace.

In short
--------

An agent declares its skills, then another one finds, in **a single search**,
the agents able to do something, with all their skills and properties:

.. code-block:: cpp

   class Alice : public Agent {
       void setup() override {
           fipa::FipaDF df(this, "alice");
           df.registerAgent(fipa::DfAgentDescription::of("alice")
                                .skill("go-near", {{"effect", "(near ?x)"}, {"speed", "3"}})
                                .skill("grasp")
                                .language("fipa-sl").language("kif")
                                .ontology("logistics"),
                            [](const fipa::DfResult& r) {
                                if (!r.ok()) std::cerr << r.error.toString() << "\n";
                            });
       }
   };

   class Bob : public Agent {
       void setup() override {
           fipa::DfAgentDescription model;
           model.skill("go-near");
           fipa::FipaDF(this, "bob").search(model, [](const fipa::DfResult& r) {
               for (const auto& a : r.agents) {
                   std::cout << fipa::localName(a.name.name) << ":";
                   for (const auto& s : a.services) std::cout << " " << s.name;
                   std::cout << "\n";
               }
           });
       }
   };

Each call adds a Request protocol behaviour to the agent and returns at once.
The given function is called on the agent thread when the answer arrives, or
when the timeout expires (``Error::Kind::Timeout``, ten seconds by default).

Starting the reception agents
-----------------------------

.. code-block:: bash

   agentplatform --fipa

Without ``--fipa`` the platform behaves as before: no ``df`` agent, no ``ams``
agent, and only the text protocol answers. With ``--fipa`` the platform starts
itself again in a second process (``agentfipa``) which launches both agents
like any launcher does: one process per agent, registered with the AMS under
its name. Messages addressed to ``df`` and ``ams`` therefore reach them through
ordinary routing, and ``agentmanager list`` shows them. They stop with the
platform.

In a cluster only the master starts them; they serve every slave.

In simulation they are two agents like any other, with an in-memory directory:

.. code-block:: cpp

   auto directory = std::make_shared<fipa::MemoryDfDirectory>();
   auto registry  = std::make_shared<fipa::MemoryAmsDirectory>();
   fipa::DfAgent  df(directory);
   fipa::AmsAgent ams(registry);
   Alice alice;
   alice.setAgentName("alice");
   registry->add(alice);          // the AMS knows alice, and can suspend her

   SimExecutor sim{SimExecutor::Options()};
   sim.add(df);
   sim.add(ams);
   sim.add(alice);
   sim.run();

Platform name and agent names
-----------------------------

The platform is named after its instance, ``GAGENT_INSTANCE``. Without an
instance it takes the machine name (``gethostname``), or ``localhost`` as a
last resort. ``fipa::platformName()`` returns it, and so does the AMS
``get-description``.

In the contents they write, ``df`` and ``ams`` name agents by their FIPA
**global name**, ``name@platform``: ``arm1@trial1``. On input they accept the
short name (``arm1``) and the global name of their own platform. A name from
another platform is refused: ``REFUSE``,
``(unrecognised-parameter-value df-agent-description name)``.

Everywhere else nothing changes: the ``:sender`` and ``:receiver`` fields of
messages, ``DFClient``, ``AMSClient`` and message queues keep the short name.
To send a message to an agent found by a search, take its short name:

.. code-block:: cpp

   std::string global = fipa::globalName("arm1");             // "arm1@trial1"
   std::string local  = fipa::localName("arm1@trial1");       // "arm1"
   std::string where  = fipa::platformOf("arm1@trial1");      // "trial1"

The ontology
------------

``gagent/fipa/AgentManagement.hpp`` defines the objects of the standard. Each
is written to SL by ``fipa::toSl()`` and read by ``fipa::read()``.

.. list-table::
   :header-rows: 1
   :widths: 30 70

   * - Object
     - Fields
   * - ``DfAgentDescription``
     - ``name``, ``services``, ``protocols``, ``ontologies``, ``languages``,
       ``lease_time``, ``scope``
   * - ``ServiceDescription``
     - ``name``, ``type``, ``protocols``, ``ontologies``, ``languages``,
       ``ownership``, ``properties``
   * - ``Property``
     - ``name``, ``value`` (an SL term)
   * - ``AmsAgentDescription``
     - ``name``, ``ownership``, ``state``
   * - ``SearchConstraints``
     - ``max_depth``, ``max_results``, ``search_id``
   * - ``ApDescription``, ``ApService``
     - ``name``, ``services``; ``name``, ``type``, ``addresses``

An agent description carries **lists** of languages, ontologies and protocols,
for the whole agent and for each of its services. The skills of an agent are
its services; ``skill()`` adds one of type ``skill``.

Searching: the template
~~~~~~~~~~~~~~~~~~~~~~~

A search gives a template. An agent matches when every field set in the
template is found in its description:

- the name is the same;
- every language, ontology and protocol of the template is in its list;
- every service of the template is covered by one of its services (same name,
  same type, same owner, lists contained, every property present with the same
  value).

An empty template returns everyone. Two property values are equal when their
texts are: ``3`` and ``"3"`` are the same value.

A missing ``max-results`` means **a single** result, as the standard says; a
negative one means all. ``FipaDF::search`` and ``FipaAMS::search`` ask for all
results unless a constraint is given.

Each call of ``FipaDF`` or ``FipaAMS`` returns its behaviour, which stays
with the caller. When it is not kept, ``releaseWhenDone()`` hands it to the
agent, which frees it as soon as the reply is received:
``fipa::FipaAMS(this, "alice").releaseWhenDone().search(model, then)``.

Lease time
~~~~~~~~~~

``lease(d)`` gives a registration a lifetime: once it has elapsed, the DF
forgets it. The date is written in SL in relative form
(``+00000000T000010000``, ten seconds) or absolute form
(``20261219T101500000Z``). Sending ``modify`` before the end extends it.

The DF
------

.. list-table::
   :header-rows: 1
   :widths: 25 75

   * - ``FipaDF``
     - Request
   * - ``registerAgent(d)``
     - ``register``; ``already-registered`` if the agent already is
   * - ``modify(d)``
     - ``modify``: replaces the whole registration; ``not-registered`` otherwise
   * - ``deregisterAgent()``
     - ``deregister``; ``not-registered`` otherwise
   * - ``search(model, fn)``
     - ``search``: matching agents, ordered by name
   * - ``subscribe(model, fn)``
     - subscription through ``fipa-subscribe``

A registration made through a message goes away with the agent process: if the
agent dies, the DF removes it, as for a registration made with ``DFClient``.
Likewise, the subscription of a dead agent is removed: the DF does not keep
writing to it. A subscriber known by its global name (``bob@platform``) is
looked up in the registry under its short name; one from another platform,
which the registry does not know, is kept.

Subscribing
~~~~~~~~~~~

.. code-block:: cpp

   class Carol : public Agent {
       void setup() override {
           fipa::DfAgentDescription model;
           model.skill("go-near");
           subscription_ = fipa::FipaDF(this, "carol").subscribe(model,
               [](const std::vector<fipa::DfAgentDescription>& agents) {
                   for (const auto& a : agents)
                       std::cout << a.name.name
                                 << (a.services.empty() ? " left\n" : " is here\n");
               });
       }
       protocols::SubscribeInitiator* subscription_ = nullptr;   // subscription_->cancel()
   };

The subscriber first receives the agents that already match, then one message
per change: an agent that arrives or changes comes with its whole description;
an agent that left, or no longer matches, only has its name.

The ``SUBSCRIBE`` content is
``((iota ?x (result (action df (search template constraints)) ?x)))``, and each
notification is ``((= (iota ...) (sequence ...)))``.

The DF reads the directory again for its subscribers every 250 ms
(``DfAgent::Options::poll_ms``): this is the longest delay before learning of
a change made through the text protocol, an elapsed lease or a dead agent. A
change made through a FIPA message is announced at once.

The AMS
-------

.. list-table::
   :header-rows: 1
   :widths: 30 70

   * - ``FipaAMS``
     - Request
   * - ``search(model, fn)``
     - ``search``: by name, state or owner
   * - ``getDescription(fn)``
     - ``get-description``: the platform name and its addresses
   * - ``setState(name, state)``, ``modify(d)``
     - ``modify``: changes the state or the owner
   * - ``registerAgent(d)``
     - ``register``: the identifier must carry an address
   * - ``deregisterAgent()``
     - ``deregister``

A gAgent agent registers with the AMS by itself when it starts: ``register``
is only useful to an agent coming from elsewhere, and returns
``already-registered`` for the others.

Changing the state of an agent
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

``modify`` with a state **acts on the agent**: it is really suspended, put on
wait or woken up. The ``ams`` agent follows the path of
``agentmanager suspend`` and ``agentmanager wake``: it sends the agent its
signal (to the control server of its machine when it runs on a slave), then
records the state in the registry. In simulation, ``MemoryAmsDirectory`` calls
``Agent::doSuspend()``, ``doWait()`` and ``doWake()``, as
``SimExecutor::suspend`` and ``resume`` do.

.. list-table::
   :header-rows: 1
   :widths: 40 60

   * - Change
     - Effect
   * - ``active`` to ``suspended``
     - the agent is suspended
   * - ``active`` to ``waiting``
     - the agent is put on wait (not for an agent on another machine)
   * - ``suspended`` or ``waiting`` to ``active``
     - the agent is woken up
   * - the current state
     - nothing, the request succeeds
   * - any other change
     - ``REFUSE``, ``(unrecognised-parameter-value ams-agent-description state)``

``initiated`` and ``transit`` cannot be requested: the first is a birth state,
the second needs a destination (``Agent::doMove``). The state of an agent whose
process is unknown (registered through ``register``) cannot change.

Who is allowed
~~~~~~~~~~~~~~

Only the agent itself and the platform (``ams`` and ``df``, or the names in
``AmsAgent::Options::privileged``) may register, modify or remove an entry:
the sender name is compared with the name in the description. Another agent
receives ``REFUSE``, ``unauthorised``. Searching and reading the platform
description are open to all. A name from another platform (``bob@other``) is
not taken for the local agent ``bob``.

The DF applies the same rule to ``deregister`` and ``modify``: only the
registered agent and the platform (``DfAgent::Options::privileged``) remove
or change a registration; another agent receives ``REFUSE``,
``unauthorised``. ``register`` and ``search`` stay open.

A state change through the AMS only sends a signal when ``/proc`` confirms
two things (``fipa::checkSignalTarget()``):

- the pid still belongs to the registered process: its start time
  (``/proc/<pid>/stat``) is the one recorded at registration
  (``AgentInfo::start``). A pid alone proves nothing: after the agent has
  died, an unrelated process may reuse it;
- that process expects the signal (``/proc/<pid>/status``): a program that is
  not a gAgent agent would be killed by a real-time signal.

Without this confirmation, no signal is sent:

.. list-table::
   :header-rows: 1
   :widths: 34 66

   * - What ``/proc`` says
     - What the AMS does
   * - same process, it expects the signal
     - the signal is sent, the state is recorded
   * - same process, it does not expect this signal
     - ``REFUSE``; the registration stays
   * - another start time (pid reused)
     - no signal; ``signal_withheld`` trace, reason ``pid-reused``; the agent
       is removed from the AMS (``dead`` event) and from the DF; ``FAILURE``
       reply
   * - ``/proc`` unreadable, or start time unknown at registration
     - no signal; ``signal_withheld`` trace, reason ``pid-unverified``; the
       agent is removed from the AMS and from the DF; ``FAILURE`` reply

On a system without a readable ``/proc``, an agent can therefore not be
suspended or woken through the AMS: the request removes it from the
directories, its process is left untouched, and it can register again. This
is better than a signal sent to an unknown process.

The process is first held by a descriptor (``pidfd_open``, Linux 5.3), then
checked in ``/proc``, and the signal goes through this descriptor
(``pidfd_send_signal``): if the pid is reused between the check and the
send, the new process receives nothing. On a kernel without pidfd, the
signal goes by the process number.

``agentmanager suspend``, ``wake`` and ``kill``, and the control server of a
slave, apply the same rule through the same function
(``fipa::sendAgentSignal()``): see :doc:`platform`.

Answers and errors
------------------

.. list-table::
   :header-rows: 1
   :widths: 22 78

   * - Answer
     - Content
   * - ``AGREE``
     - ``((action ...) true)``
   * - ``INFORM``
     - ``((done (action ...)))``, or
       ``((result (action ...) (sequence ...)))`` for ``search`` and
       ``get-description``
   * - ``FAILURE``
     - ``((action ...) reason)``: ``already-registered``, ``not-registered``,
       ``(internal-error "...")``
   * - ``REFUSE``
     - ``((action ...) reason)``: ``unauthorised``,
       ``(unsupported-function f)``, ``(missing-argument a)``,
       ``(unexpected-argument a)``, ``unexpected-argument-count``,
       ``(missing-parameter object p)``, ``(unexpected-parameter object p)``,
       ``(unrecognised-parameter-value object p)``
   * - ``NOT_UNDERSTOOD``
     - ``((unsupported-act a))``, ``((unexpected-act a))``,
       ``((unsupported-value p))``, ``((unrecognised-value p))``

``AGREE`` comes before ``INFORM`` and ``FAILURE``. SC00026H makes it optional
when the answer follows at once, which is always the case here: it is sent by
default, and setting ``Options::agree`` to false removes it. ``REFUSE`` and
``NOT_UNDERSTOOD`` come alone.

A reason without argument is written without parentheses, like any FIPA-SL
proposition: ``already-registered``, not ``(already-registered)``.

On the agent side, ``DfResult::error`` and ``AmsResult::error`` carry the kind
of answer (``kind``), the error name (``name``) and its arguments.

A content that is not FIPA-SL, or another language, receives the answer common
to all gAgent participants (see :doc:`fipa_sl`).

Both doors: mapping to the text protocol
----------------------------------------

The DF directory remains the one of the text protocol: service lines. The
``df`` agent has no memory of its own; it reads and writes these lines.

.. list-table::
   :header-rows: 1
   :widths: 40 60

   * - FIPA side
     - Directory lines
   * - a ``service-description``
     - one line: type, name, owner and properties. The language, ontology and
       protocol of the line are the first of each list; the full lists are in
       the properties ``fipa:languages``, ``fipa:ontologies`` and
       ``fipa:protocols``
   * - the agent lists, ``scope``, ``lease-time``
     - one line of type ``fipa-agent-description``, holding them as
       properties. Its presence tells that the agent is registered through FIPA
   * - a language of the agent
     - also: a ``content-language`` line of the text protocol (those of
       ``Agent::languages()``)
   * - a service with at most one language, one ontology and one protocol
     - any other line of the text protocol

Worth knowing:

- ``deregister`` and ``modify`` only touch the lines registered through FIPA.
  An agent that also has text protocol lines therefore stays visible through
  them; ``already-registered`` and ``not-registered`` only look at the FIPA
  registration.
- The ``fipa:...`` properties are visible to ``DFClient``: do not change them.
  A property name does not start with ``fipa:``.
- A property value is kept as text. It comes back as a string, or as a number
  when it looks like one.
- A service name or type containing a space is written on the line with
  ``%20``; the real name is in the ``fipa:name`` or ``fipa:type`` property.

The AMS registry is the one of the text protocol, unchanged. The owner
(``ownership``) has no field there: the ``ams`` agent keeps it in memory, and
forgets it when restarted.

What is covered, and what is not
--------------------------------

Covered, from SC00023K:

- the ``fipa-agent-management`` ontology: all the objects above;
- DF: ``register``, ``deregister``, ``modify``, ``search``, ``lease-time``,
  ``max-results``, template matching;
- AMS: ``register``, ``deregister``, ``modify``, ``search``,
  ``get-description``;
- all the errors of the standard, with their name and arguments;
- subscription to the DF through ``fipa-subscribe``.

Not covered:

- DF federation: ``max-depth`` and ``search-id`` are read and ignored,
  ``scope`` is kept without effect;
- message transport between platforms (HTTP, IIOP): an agent from another
  platform is refused;
- identifier resolvers (``:resolvers``); addresses are not compared in a
  template;
- the lease end granted by the DF is not returned in the answer to
  ``register``: read it with ``search``;
- ``transit`` and ``initiated`` through ``modify``; the AMS neither creates nor
  destroys agents;
- access control on the DF.

Examples file
-------------

``tests/data/fipa-agent-management/examples.txt`` is a scenario of more than
fifty requests to the DF and the AMS, each with the expected answers, byte for
byte: registrations, searches, errors, subscription, states.
``tests/test_fipa_management.cpp`` runs it entirely, in simulation. The file is
read line by line and its format is described at its top (in French): another
program can reuse it to check that it speaks the same language.

.. code-block:: text

   case df-register-twice
   | ((action (agent-identifier :name df) (register (df-agent-description :name (agent-identifier :name alice)))))
   reply agree
   > ((action (agent-identifier :name df) (register (df-agent-description :name (agent-identifier :name alice)))) true)
   reply failure
   > ((action (agent-identifier :name df) (register (df-agent-description :name (agent-identifier :name alice)))) already-registered)
