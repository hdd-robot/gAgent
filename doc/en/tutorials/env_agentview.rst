13 - Visualizing with agentview
===============================

``agentview`` is the web visualization server built into gAgent. It
displays in real time the map of the environment and the agents moving
on it, directly in your browser.

Starting agentview
------------------

.. code-block:: bash

   ./bin/agentview

By default, ``agentview`` listens on port **8080**. Open your browser
at:

.. code-block:: text

   http://localhost:8080

You will see an empty map. As soon as you start a simulation with an
environment, the agents appear and move in real time.

Recommended start-up order
--------------------------

.. code-block:: bash

   # Terminal 1 - FIPA platform (optional, for AMS/DF)
   ./bin/agentplatform

   # Terminal 2 - visualization
   ./bin/agentview

   # Terminal 3 - your simulation
   ./build/my_simulation

How it works
------------

``agentview`` queries the environment every 100 ms through a Unix
socket by sending the ``GET_AGENTS`` command. The environment answers
with a JSON document describing all the visual agents:

.. code-block:: json

   {
     "width": 600,
     "height": 300,
     "agents": [
       {
         "id": "orbit",
         "name": "Orbit",
         "shape": "circle",
         "color": "#4fc3f7",
         "x": 342.5,
         "y": 198.3,
         "size_x": 24.0,
         "size_y": 24.0,
         "size": 1.0,
         "val": ""
       }
     ]
   }

``agentview`` then draws each agent on the HTML5 canvas using the
``shape``, ``color``, ``x``, ``y`` and ``size`` attributes.

Customizing the appearance of agents
------------------------------------

Everything happens in the attributes the agent publishes through
``setAttribut()`` and ``attributUpdated()``.

**Changing the shape:**

.. code-block:: cpp

   setAttribut("shape", "star");      // star
   setAttribut("shape", "diamond");   // diamond
   setAttribut("shape", "triangle");  // triangle

**Changing the colour:**

.. code-block:: cpp

   setAttribut("color", "#e94560");             // bright red
   setAttribut("color", "rgba(76,175,80,0.8)"); // semi-transparent green

**Displaying a text value:**

.. code-block:: cpp

   setAttribut("val", "42°C");   // displayed under the agent
   setAttribut("val", "danger"); // state label

**Changing the size during the simulation:**

.. code-block:: cpp

   void onTick() override {
       // The agent grows progressively
       size_ += 0.5f;
       char buf[16];
       snprintf(buf, sizeof(buf), "%.0f", size_);
       this_agent->setAttribut("size_x", buf);
       this_agent->setAttribut("size_y", buf);
       set_pos(this_agent, x_, y_);
   }

Example - an agent that changes colour with its state
-----------------------------------------------------

.. code-block:: cpp

   class AlertAgent : public Agent {
       int energy_ = 100;
   public:
       void setup() override {
           addAttribut("id");    addAttribut("name");
           addAttribut("x");     addAttribut("y");
           addAttribut("shape"); addAttribut("color");
           addAttribut("size_x");addAttribut("size_y");
           addAttribut("val");

           setAttribut("id",     "alert");
           setAttribut("name",   "Alert");
           setAttribut("shape",  "circle");
           setAttribut("size_x", "20");
           setAttribut("size_y", "20");
           setAttribut("x",      "300");
           setAttribut("y",      "150");
           attributUpdated();

           addBehaviour(new AlertBehaviour(this));
       }
   };

   class AlertBehaviour : public TickerBehaviour {
       int& energy_;
   public:
       AlertBehaviour(Agent* ag, int& e)
           : TickerBehaviour(ag, 500), energy_(e) {}

       void onTick() override {
           energy_--;

           // Colour according to the energy level
           if      (energy_ > 66) this_agent->setAttribut("color", "#4caf50"); // green
           else if (energy_ > 33) this_agent->setAttribut("color", "#ff9800"); // orange
           else                   this_agent->setAttribut("color", "#e94560"); // red

           char buf[16];
           snprintf(buf, sizeof(buf), "%d%%", energy_);
           this_agent->setAttribut("val", buf);
           this_agent->attributUpdated();

           if (energy_ <= 0) done_ = true;
       }
   };

In ``agentview``, you will see the agent go from green to orange, then
to red, with the percentage displayed live.

What agentview displays
-----------------------

.. list-table::
   :widths: 30 70
   :header-rows: 1

   * - Displayed item
     - Source
   * - Shape of the agent
     - ``shape`` attribute
   * - Colour
     - ``color`` attribute
   * - Position
     - ``x``, ``y`` attributes
   * - Size
     - ``size_x`` / ``size_y`` attributes (or ``size``)
   * - Text label
     - ``val`` attribute
   * - Name on hover
     - ``name`` attribute
   * - Map dimensions
     - ``map_width`` / ``map_height`` in ``init_env()``
