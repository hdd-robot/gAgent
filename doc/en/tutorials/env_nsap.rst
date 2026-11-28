14 - NSAPs: capturing and replaying the state
=============================================

In gAgent, an **NSAP** (*Network Service Access Point*) is a
**snapshot of the full state of the environment** at a given time. It
is a photograph: the position, the colour and all the attributes of
each agent, timestamped and stacked in memory.

What is it for?
---------------

- **Debugging a simulation** - you capture the state just before an
  abnormal event, then restore it to replay the scene.
- **Analysing key moments** - comparing the state at t=0, t=30s, t=60s
  without restarting everything.
- **Implementing an "undo"** - letting an interactive simulation go
  back to a previous state.

The NSAP stack
--------------

Snapshots are organized as a **LIFO stack** (Last In, First Out). The
following operations are available:

.. list-table::
   :widths: 30 70
   :header-rows: 1

   * - Method
     - Role
   * - ``push_nsap()``
     - Pushes the current state. Returns the sequence number of the snapshot.
   * - ``pull_nsap()``
     - Pops and **restores** the most recent snapshot. Returns the
       remaining size of the stack, or ``-1`` if it was empty.
   * - ``clear_nsap()``
     - Empties the whole stack without changing the current state.
   * - ``get_nsaps()``
     - Returns the index of the stack: ``{number -> timestamp}``.

Example - capturing and restoring
---------------------------------

Here is an environment that captures a snapshot every 5 seconds, and
restores the first one at the end of the simulation:

.. code-block:: cpp

   class EnvWithNsap : public Environnement {
       int tick_ = 0;
   public:
       void init_env() override {
           map_width  = 600;
           map_height = 300;
       }

       void link_attribut() override {
           link_id("id");  link_name("name");
           link_pos_x("x"); link_pos_y("y");
           link_shape("shape"); link_color("color");
           link_size_x("size_x"); link_size_y("size_y");
       }

       void event_loop() override {
           while (true) {
               make_agent();

               // Capture a snapshot every 5 seconds
               tick_++;
               if (tick_ % 50 == 0) {  // 50 x 100ms = 5s
                   int n = push_nsap();
                   std::cout << "[Env] snapshot #" << n
                             << " captured" << std::endl;
               }

               std::this_thread::sleep_for(std::chrono::milliseconds(100));
           }
       }
   };

Printing the snapshot index
---------------------------

You can look at the available snapshots at any time:

.. code-block:: cpp

   auto* index = env.get_nsaps();
   for (auto& [seq, timestamp] : *index) {
       std::cout << "Snapshot #" << seq
                 << " @ " << timestamp << std::endl;
   }

Typical output:

.. code-block:: text

   Snapshot #0 @ 2026-03-24T14:32:05.123
   Snapshot #1 @ 2026-03-24T14:32:10.234
   Snapshot #2 @ 2026-03-24T14:32:15.345

Restoring a previous state
--------------------------

``pull_nsap()`` restores the most recent snapshot of the stack (LIFO)
and removes it:

.. code-block:: cpp

   int left = env.pull_nsap();
   if (left >= 0) {
       std::cout << "State restored. "
                 << left << " snapshot(s) left." << std::endl;
   } else {
       std::cout << "No snapshot available." << std::endl;
   }

After ``pull_nsap()``, ``make_agent()`` rebuilds the list of visual
agents from the restored state - ``agentview`` then shows the map as it
was at the time of the snapshot.

Looking at NSAPs from agentview
-------------------------------

``agentview`` can also query the NSAP stack with the ``GET_NSAP``
command on the environment socket. The JSON answer:

.. code-block:: json

   {
     "count": 3,
     "snaps": [
       {"seq": 0, "timestamp": "2026-03-24T14:32:05.123"},
       {"seq": 1, "timestamp": "2026-03-24T14:32:10.234"},
       {"seq": 2, "timestamp": "2026-03-24T14:32:15.345"}
     ]
   }

Summary
-------

.. list-table::
   :widths: 35 65
   :header-rows: 1

   * - Operation
     - Effect
   * - ``push_nsap()``
     - Saves the current state on the stack
   * - ``pull_nsap()``
     - Restores and removes the most recent snapshot
   * - ``clear_nsap()``
     - Empties the whole stack
   * - ``get_nsaps()``
     - Returns the ``{seq -> timestamp}`` index
