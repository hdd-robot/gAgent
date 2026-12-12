11 - The environment in gAgent
==============================

gAgent provides two classes to model the situated environment:
``Environnement`` and ``VisualAgent``.

The ``Environnement`` class
---------------------------

``Environnement`` is the base class to override. It automatically
handles the collection of agent states, the shared memory, and the
communication with ``agentview``.

.. code-block:: cpp

   #include <gagent/env/Environnement.hpp>
   using namespace gagent;

   class MyEnvironment : public Environnement {
   public:
       void init_env()      override { /* initialization */ }
       void link_attribut() override { /* declare the watched attributes */ }
       void event_loop()    override { /* main loop */ }
   };

The three methods to override
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

**``init_env()``** - called once at start-up. Set the map dimensions
and any initialization of your environment here.

.. code-block:: cpp

   void init_env() override {
       map_width  = 800;   // width of the map in pixels
       map_height = 400;   // height of the map
   }

**``link_attribut()``** - declares how the attribute names of your
agents map to the internal fields of the environment. This is where you
say "in my agents, the X position is called ``x``, the colour is called
``color``".

.. code-block:: cpp

   void link_attribut() override {
       link_id    ("id");     // unique identifier of the agent
       link_name  ("name");   // displayed name
       link_pos_x ("x");      // horizontal position
       link_pos_y ("y");      // vertical position
       link_shape ("shape");  // shape: circle, square, triangle, diamond, star
       link_color ("color");  // CSS colour: "red", "#4fc3f7", etc.
       link_size_x("size_x"); // width in pixels
       link_size_y("size_y"); // height in pixels
       link_val   ("val");    // displayed text value
   }

**``event_loop()``** - the main loop of the environment. It runs
continuously while the simulation is running. This is where you update
the state of the environment, call ``make_agent()`` to refresh the
view, etc.

.. code-block:: cpp

   void event_loop() override {
       while (true) {
           make_agent();  // refresh the list of visual agents
           std::this_thread::sleep_for(std::chrono::milliseconds(100));
       }
   }

The ``make_agent()`` method
~~~~~~~~~~~~~~~~~~~~~~~~~~~

``make_agent()`` rebuilds the internal ``list_visual_agents`` list from
the latest attributes received from all agents. This is the list that
``agentview`` reads to draw the map.

Call it regularly in ``event_loop()`` to keep the visualization up to
date.

The ``VisualAgent`` class
-------------------------

A ``VisualAgent`` is the visual representation of an agent in the
environment. It holds the display attributes:

.. list-table::
   :widths: 20 20 60
   :header-rows: 1

   * - Attribute
     - Type
     - Description
   * - ``id``
     - string
     - Unique identifier (must be unique in the environment)
   * - ``name``
     - string
     - Name displayed in agentview
   * - ``pos_x``, ``pos_y``
     - float
     - Position on the map (in pixels)
   * - ``shape``
     - string
     - Shape: ``circle``, ``square``, ``triangle``, ``diamond``, ``star``
   * - ``color``
     - string
     - CSS colour: ``"red"``, ``"#4fc3f7"``, ``"rgba(255,100,0,0.8)"``
   * - ``size``
     - float
     - Uniform size (in pixels)
   * - ``size_x``, ``size_y``
     - float
     - Independent dimensions (width x height)
   * - ``val``
     - string
     - Text value displayed on or under the agent

How agents publish their state
------------------------------

A situated agent declares its visual attributes in ``setup()``, then
updates them over time by calling ``attributUpdated()``.

.. code-block:: cpp

   class MyAgent : public Agent {
   public:
       void setup() override {
           // 1. Declare the attributes
           addAttribut("id");     addAttribut("name");
           addAttribut("x");      addAttribut("y");
           addAttribut("shape");  addAttribut("color");
           addAttribut("size_x"); addAttribut("size_y");

           // 2. Initialize the values
           setAttribut("id",     "agent-1");
           setAttribut("name",   "Agent 1");
           setAttribut("shape",  "circle");
           setAttribut("color",  "#4fc3f7");
           setAttribut("size_x", "20");
           setAttribut("size_y", "20");
           setAttribut("x",      "100");
           setAttribut("y",      "150");

           // 3. Publish the initial state
           attributUpdated();
       }
   };

At each call to ``attributUpdated()``, the agent sends its current
attributes to the environment (ZeroMQ, without blocking: if the
environment is absent, the write is lost and the agent goes on). The
environment then updates the agent's entry, which is deleted when the
agent stops.

An agent may also write other entries (objects), merge keys, give a
lifetime, read by query or subscribe to changes: see ``EnvClient`` and
``EnvSubscription`` in :doc:`../api/env`.

Starting the environment
------------------------

The environment is started with ``AgentCore::initEnvironnementSystem()``
**before** initializing the agents:

.. code-block:: cpp

   int main() {
       AgentCore::initAgentSystem();

       MyEnvironment env;
       AgentCore::initEnvironnementSystem(env);  // starts the environment

       MyAgent a;
       a.init();

       AgentCore::syncAgentSystem();
       return 0;
   }

``initEnvironnementSystem()`` starts the environment in a separate
process (like the agents). The ``start()`` method is called
automatically - it runs ``init_env()``, ``link_attribut()``, then
``event_loop()``, blocking.

Summary of the flow
-------------------

.. figure:: /figures/seq-env-flow.svg
   :align: center
