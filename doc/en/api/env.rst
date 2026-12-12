API - Environment
=================

Module ``gagent/env``: shared environment (the agents' whiteboard) and
NSAP snapshot stack. Clients: ``gagent/platform/EnvClient.hpp``.

Entries
-------

The environment holds **entries**. An entry is not necessarily an agent:
an agent may write objects (``cube-1``, ``table``...).

.. list-table::
   :widths: 25 75
   :header-rows: 1

   * - Field
     - Role
   * - ``id``
     - Entry identifier (free text, at most 1024 bytes)
   * - ``type``
     - ``agent``, ``object`` or a free name (letters, digits, ``_ - .``)
   * - ``author`` / ``created_by``
     - Author of the last write and of the creation: the name of the agent
       that wrote, recorded by the environment (see "Author")
   * - ``created_ms`` / ``modified_ms``
     - Creation and last-write times (ms since 1970)
   * - ``version``
     - Number of the last write. The counter is **global**: it grows by 1
       on every write in the whole environment
   * - ``expires_ms``
     - Deadline, when the entry has a lifetime (``ttl_ms``): it is then
       deleted on its own, with an ``expired`` event. The deadline follows
       a monotonic clock: a clock change (NTP) does not move it
   * - ``attrs``
     - Attributes: a JSON object, every key and value kept (UTF-8,
       numbers, lists...)

Environnement
-------------

.. doxygenclass:: gagent::Environnement
   :members:

``start()`` (called by ``AgentCore::initEnvironnementSystem()``) opens the
environment's three channels, then runs ``event_loop()``. For an
environment without a loop (a test, a tool), ``open()`` and ``close()``
are enough. ``open()`` refuses a space already served by a live
environment, even when two environments open at the same moment (lock
``/tmp/gagent[_<space>]_env.sock.lock``, removed by ``close()``).
``EnvAddress::forSpace(name)`` gives the local address of another space.

NSAP methods
~~~~~~~~~~~~

.. list-table::
   :widths: 30 15 55
   :header-rows: 1

   * - Method
     - Returns
     - Description
   * - ``push_nsap()``
     - ``int``
     - Pushes the current state. Returns the stack size.
   * - ``pull_nsap()``
     - ``int``
     - Restores the most recent snapshot (LIFO). Returns the remaining
       size, ``-1`` if empty. Subscribers receive a ``reset`` event.
   * - ``clear_nsap()``
     - ``void``
     - Empties the stack without changing the current state.
   * - ``get_nsaps()``
     - ``map<int,string>*``
     - Returns the index ``{ sequence -> ISO timestamp }``.
   * - ``peek_nsap(seq)``
     - ``string``
     - A snapshot as JSON, with its time, without restoring or removing
       it (``""`` if it does not exist).

See :doc:`../pages/nsap` for complete examples.

The three channels
------------------

.. list-table::
   :widths: 18 32 50
   :header-rows: 1

   * - Channel
     - Endpoint (local)
     - Role
   * - Writes
     - ``ipc:///tmp/gagent_env.in`` (ZeroMQ PUSH -> PULL)
     - One JSON line per write, at most 64 KiB and 32 levels of nesting.
       Sending never blocks. If the environment is absent, writes wait in
       a queue of 10,000 and are delivered when it arrives; beyond that,
       or if it is overloaded, the write is lost and counted
       (``EnvClient::droppedWrites()``).
   * - Reads
     - ``/tmp/gagent_env.sock`` (Unix socket)
     - One command per connection, one JSON reply on one line. One thread
       per client, 64 clients at a time; the whole command must arrive
       within 5 s, bounded line length.
   * - Events
     - ``ipc:///tmp/gagent_env.pub`` (ZeroMQ PUB -> SUB)
     - One JSON event per change (see ``EnvSubscription``).

With ``GAGENT_INSTANCE=x``, the paths become ``/tmp/gagent_x_env.sock``,
``ipc:///tmp/gagent_x_env.in`` and ``.pub``: two platforms on one machine
each have their own whiteboard.

Remote access: an environment started with ``GAGENT_ENV_PORT=N`` also
listens over TCP on ``GAGENT_ENV_BIND`` (default ``127.0.0.1``): writes on
``N``, events on ``N+1``, reads on ``N+2``. A client with
``GAGENT_ENV_HOST=ip`` and ``GAGENT_ENV_PORT=N`` goes through TCP.

Author
~~~~~~

The author of a write is the name of the agent that sends it. The
platform fills it in itself, like the sender of an ACL message: the agent
has nothing to provide. The environment recognises the writing process by
its pid, given by the kernel (local socket). That process carries its
agent's name: ``Agent`` sets it at startup
(``EnvClient::setDefaultAuthor``). The name is kept from the process's
first write on; no other live process can take it. A program without a
name writes as ``pid:<pid>``. Over TCP, the kernel gives no pid: the
author is ``<name>@<ip>``.

An agent may write an entry that is not itself: agent ``camera`` writes
object ``cube-1``. The author is then ``camera``, the id stays ``cube-1``.
Every event carries the author of the write that caused it (``env`` for an
expiry), and every read the authors of each entry's creation and last
write.

Read commands
~~~~~~~~~~~~~

.. list-table::
   :widths: 30 70
   :header-rows: 1

   * - Command
     - Reply
   * - ``GET_AGENTS``
     - ``{width, height, agents:[...]}``: the display fields (``id``,
       ``name``, ``x``, ``y``, ``shape``...) and, for each entry, ``type``
       and ``attrs`` (every key)
   * - ``GET_NSAP``
     - ``{count, snaps:[{seq, timestamp},...]}``
   * - ``GET <id>``
     - ``{found, version, entry}``. The id may be given as a JSON string
       (``GET "a\nb"``), for an id that contains a newline
   * - ``QUERY <filter>``
     - ``{epoch, version, entries:[...]}``; JSON filter:
       ``{"type":"object", "id_prefix":"cube-", "where":{"color":"red"}}``
   * - ``SINCE <n>``
     - ``{epoch, version, reset:false, events:[...]}``: everything that
       changed after version ``n``, deletions included. If ``n`` is too
       old (journal of 10,000 events) or unknown: ``reset:true`` and
       ``entries`` (all entries)
   * - ``JOURNAL [n]``
     - ``{epoch, version, size, events:[...]}``: the last ``n`` events
       kept (all of them without ``n``), each with its time (``time_ms``),
       author and version. The journal keeps 10,000 events by default
       (``setJournalSize(n)`` or ``GAGENT_ENV_JOURNAL=n``), and 64 MiB at
       most: beyond that, the oldest leave
   * - ``VERSION``
     - ``{epoch, version}``
   * - ``PEEK_NSAP <seq>``
     - ``{seq, timestamp, time_ms, version, entries:[...]}``
   * - ``STATS``
     - Counters (entries, applied and rejected writes...)
   * - ``WRITE <json>``
     - A write with acknowledgement: ``{ok, version}`` or
       ``{ok:false, error}``

Writes
~~~~~~

.. code-block:: text

   {"op":"put",    "id":"cube-1", "type":"object", "author":"robot",
    "attrs":{"color":"red"}, "ttl_ms":5000}
   {"op":"merge",  "id":"cube-1", "attrs":{"color":"blue", "old":null}}
   {"op":"unset",  "id":"cube-1", "keys":["color"]}
   {"op":"delete", "id":"cube-1"}
   {"op":"broadcast", "content":"hello"}

- ``put`` replaces the whole entry; ``merge`` replaces only the given keys
  (a ``null`` value removes the key) and creates the entry if needed;
  ``unset`` removes keys; ``delete`` deletes the entry; ``broadcast``
  sends a message (text or JSON) on the space's channel.
- ``ttl_ms``: lifetime from the write (``0``: no deadline; 100 years at
  most). When absent, ``put`` clears the deadline, ``merge`` and ``unset``
  keep it.
- A ``merge`` that would take the entry past 64 KiB is refused.
- ``delete`` with ``"if_author":true`` only deletes entries created by the
  sender (``created_by``); without ``id``, it deletes all its entries of
  the given ``type`` (``agent`` by default).
- A malformed write (field of the wrong type, invalid or too deeply nested
  JSON) is refused and counted in ``STATS``; the environment keeps
  running.
- ``put`` without ``id``: the environment takes the value of the ``id``
  key (``link_id``) of the attributes, otherwise the author. This is what
  ``Agent::attributUpdated()`` does.

Events
~~~~~~

.. code-block:: text

   {"event":"updated", "epoch":..., "version":42, "time_ms":...,
    "id":"cube-1", "type":"object", "author":"camera",
    "changed":["color"], "old":{"color":"red"}, "new":{"color":"blue"},
    "entry":{...}}

``event`` is ``created``, ``updated``, ``deleted``, ``expired``,
``broadcast`` (with ``content``) or ``reset`` (snapshot restored).
``epoch`` changes when the environment is restarted. All subscribers
receive events in the same order: that of the global version number.

Broadcast: one channel per space. A broadcast message
(``EnvClient::broadcast``) reaches every subscriber, with no specific
subscription; a subscriber leaves it with ``EnvFilter::broadcasts = false``
(or ``EnvWatchBehaviour::setBroadcasts(false)``).

EnvClient
---------

``gagent::platform::EnvClient``: reads and writes.

.. list-table::
   :widths: 40 60
   :header-rows: 1

   * - Method
     - Description
   * - ``getAgents()``, ``getNsap()``
     - JSON of ``GET_AGENTS``, ``GET_NSAP`` (``""`` if env absent)
   * - ``get(id)``, ``query(filter)``, ``since(n)``, ``peekNsap(seq)``, ``stats()``
     - The read commands
   * - ``version()``
     - Current version, ``-1`` if env absent
   * - ``put``, ``merge`` (``map<string,string>``)
     - Write text attributes
   * - ``putJson``, ``mergeJson`` (JSON text)
     - Write any JSON attributes
   * - ``unset(id, keys)``, ``remove(id)``
     - Remove keys, delete an entry
   * - ``broadcast(text)``, ``broadcastJson(json)``
     - Send a message on the space's channel
   * - ``journal(n)``
     - The last ``n`` events of the journal
   * - ``droppedWrites()``, ``flush()``
     - Lost writes; deliver what is pending (before ``_exit``)

Each write takes ``Options``: ``type``, ``ttl_ms`` and ``sync`` (``true``:
through the socket, waits for the acknowledgement). The author is not one
of them: the environment records it itself.

.. code-block:: cpp

   #include <gagent/platform/EnvClient.hpp>
   using gagent::platform::EnvClient;

   EnvClient env;
   EnvClient::Options o;
   o.type   = "object";
   o.ttl_ms = 5000;                       // gone in 5 s without news
   env.putJson("cube-1", R"({"color":"red","confidence":0.8})", o);
   env.merge("cube-1", {{"color", "blue"}});

   std::string cubes = env.query(R"({"type":"object","id_prefix":"cube-"})");

EnvSubscription
---------------

``gagent::platform::EnvSubscription``: be notified instead of re-reading.

.. code-block:: cpp

   gagent::platform::EnvSubscription::Filter f;
   f.type      = "object";
   f.id_prefix = "cube-";       // or f.id = "cube-1"
   f.keys      = {"pos"};       // "updated" only if pos changed
   gagent::platform::EnvSubscription sub(f);

   while (true) {
       std::string ev = sub.next(1000);   // "" if nothing within 1 s
       if (!ev.empty()) handle(ev);
   }

A subscriber never loses anything silently: if a version number jumps, if
the environment is restarted or a snapshot is restored, it catches up on
its own through ``SINCE``. It then receives the missed events, or a
``reset`` event carrying every entry (``entries``). A subscriber may also
start from a past version (``from_version``). Started "now" while the
environment does not answer yet, it never replays the journal: its
starting point is taken at the first answer.

``next(0)`` reads, without waiting, what has already arrived; ``resync()``
drops the pending events and starts again from the full state (a
``reset``).

EnvWatchBehaviour
-----------------

``gagent::EnvWatchBehaviour`` (``gagent/env/EnvWatchBehaviour.hpp``): a
behaviour that sleeps while nothing happens, and whose ``onEvent()``
receives, in the agent's loop, every event that passes its filter. In
``Once`` mode it stops after the first one; in ``Always`` mode it lasts as
long as the agent. It also receives broadcasts (unless
``setBroadcasts(false)``).

.. code-block:: cpp

   class Lookout : public gagent::EnvWatchBehaviour {
   public:
       explicit Lookout(gagent::Agent* ag) : EnvWatchBehaviour(ag, filter()) {}

       static gagent::platform::EnvFilter filter() {
           gagent::platform::EnvFilter f;
           f.type = "object";
           f.keys = {"pos"};
           return f;
       }

       void onEvent(const gagent::EnvEvent& ev) override {
           if (ev.kind == "updated") {
               // Key added or removed: missing on one side.
               auto o = ev.old_values.find("pos");
               auto n = ev.new_values.find("pos");
               std::cout << ev.id << ": "
                         << (o != ev.old_values.end() ? o->second : "(absent)") << " -> "
                         << (n != ev.new_values.end() ? n->second : "(removed)")
                         << " (" << ev.author << ", version " << ev.version << ")\n";
           }
           else if (ev.kind == "broadcast")
               std::cout << ev.author << " broadcasts: " << ev.content << "\n";
       }
   };

   // in setup():
   addBehaviour(new Lookout(this));

``EnvEvent``: ``kind`` (created, updated, deleted, expired, broadcast,
reset), ``id``, ``type``, ``author``, ``version``, ``time_ms``,
``changed``, ``old_values``, ``new_values``, ``content`` and ``json`` (the
full event). In ``old_values`` and ``new_values``, a key that was added or
removed is missing on one side: read them with ``find()``. Locally, the
delay between a write and the call to ``onEvent()`` is about a
millisecond (``test_environment`` measures it: target 10 ms).

- The subscription is taken in ``onStart()``: a write made afterwards (for
  example by the next behaviour) is seen.
- Resumed (``FSMBehaviour`` state, restarted sequence), a ``Once`` watcher
  waits for a new event.
- Its thread stops at ``onEnd()``, at the end of a ``ParallelBehaviour``
  (which ends its children still running) and when the agent stops.
- Beyond 10,000 pending events (suspended agent), the queue is emptied and
  replaced by a ``reset``.
- Refused under ``SimExecutor`` (``std::logic_error``), like
  ``ThreadedBehaviour``: the simulation has no threads.

Agents
------

``Agent::attributUpdated()`` publishes the agent's attributes: an entry of
type ``agent``, replaced as a whole, whose author is the agent. Sending
does not block. When the agent stops (normal end, ``doDelete()``,
``SIGTERM``, Ctrl+C), migrates or is retired by an executor, the entry is
deleted if the agent created it: another agent that only modified it does
not delete it when stopping. After a crash, a lifetime (``ttl_ms``) avoids
keeping the entry forever.

VisualAgent
-----------

Display view of an entry, built by ``make_agent()`` into
``list_visual_agents`` (``id``, ``name``, position, shape...).

.. doxygenclass:: gagent::VisualAgent
   :members:
