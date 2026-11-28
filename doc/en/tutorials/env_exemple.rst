12 - Coding a simple environment
================================

In this tutorial, you will create a 2D environment with three moving
agents: one that circles, one that bounces horizontally, and one that
patrols vertically.

The environment
---------------

Start by defining your environment. The map is 600 x 300 pixels, and
the attributes are called ``x``, ``y``, ``color``, etc.

.. code-block:: cpp

   #include <gagent/core/AgentCore.hpp>
   #include <gagent/core/Agent.hpp>
   #include <gagent/core/Behaviour.hpp>
   #include <gagent/env/Environnement.hpp>
   #include <cmath>
   #include <thread>
   #include <chrono>
   #include <iostream>

   using namespace gagent;

   class Field : public Environnement {
   public:
       void init_env() override {
           map_width  = 600;
           map_height = 300;
           std::cout << "[Env] field " << map_width
                     << "x" << map_height << std::endl;
       }

       void link_attribut() override {
           link_id    ("id");
           link_name  ("name");
           link_pos_x ("x");
           link_pos_y ("y");
           link_shape ("shape");
           link_color ("color");
           link_size_x("size_x");
           link_size_y("size_y");
       }

       void event_loop() override {
           while (true) {
               make_agent();  // refresh the view every 100 ms
               std::this_thread::sleep_for(std::chrono::milliseconds(100));
           }
       }
   };

Helper functions
----------------

These two functions factor out the initialization and the position
update - you will reuse them in each agent.

.. code-block:: cpp

   // Initializes the visual attributes of an agent
   void init_visual(Agent* ag,
                    const std::string& id,
                    const std::string& name,
                    const std::string& shape,
                    const std::string& color,
                    float sx, float sy)
   {
       ag->addAttribut("id");     ag->addAttribut("name");
       ag->addAttribut("x");      ag->addAttribut("y");
       ag->addAttribut("shape");  ag->addAttribut("color");
       ag->addAttribut("size_x"); ag->addAttribut("size_y");

       ag->setAttribut("id",     id);
       ag->setAttribut("name",   name);
       ag->setAttribut("shape",  shape);
       ag->setAttribut("color",  color);

       char buf[16];
       snprintf(buf, sizeof(buf), "%.0f", sx);
       ag->setAttribut("size_x", buf);
       snprintf(buf, sizeof(buf), "%.0f", sy);
       ag->setAttribut("size_y", buf);
   }

   // Updates the position and publishes the state
   void set_pos(Agent* ag, float x, float y)
   {
       char bx[16], by[16];
       snprintf(bx, sizeof(bx), "%.1f", x);
       snprintf(by, sizeof(by), "%.1f", y);
       ag->setAttribut("x", bx);
       ag->setAttribut("y", by);
       ag->attributUpdated();
   }

Movement behaviours
-------------------

Each behaviour inherits from ``TickerBehaviour`` to fire
periodically.

**Circular orbit:**

.. code-block:: cpp

   class OrbitBehaviour : public TickerBehaviour {
       float t_, cx_, cy_, r_;
   public:
       OrbitBehaviour(Agent* ag, float cx, float cy, float r)
           : TickerBehaviour(ag, 60), t_(0), cx_(cx), cy_(cy), r_(r) {}

       void onTick() override {
           t_ += 0.06f;
           set_pos(this_agent,
                   cx_ + r_ * std::cos(t_),
                   cy_ + r_ * std::sin(t_));
       }
   };

**Horizontal bounce:**

.. code-block:: cpp

   class BounceBehaviour : public TickerBehaviour {
       float x_, y_, dx_, xmin_, xmax_;
   public:
       BounceBehaviour(Agent* ag, float x, float y, float dx,
                       float xmin, float xmax)
           : TickerBehaviour(ag, 40),
             x_(x), y_(y), dx_(dx), xmin_(xmin), xmax_(xmax) {}

       void onTick() override {
           x_ += dx_;
           if (x_ < xmin_ || x_ > xmax_) dx_ = -dx_;
           set_pos(this_agent, x_, y_);
       }
   };

**Vertical patrol:**

.. code-block:: cpp

   class PatrolBehaviour : public TickerBehaviour {
       float x_, y_, dy_, ymin_, ymax_;
   public:
       PatrolBehaviour(Agent* ag, float x, float y, float dy,
                       float ymin, float ymax)
           : TickerBehaviour(ag, 50),
             x_(x), y_(y), dy_(dy), ymin_(ymin), ymax_(ymax) {}

       void onTick() override {
           y_ += dy_;
           if (y_ < ymin_ || y_ > ymax_) dy_ = -dy_;
           set_pos(this_agent, x_, y_);
       }
   };

The agents
----------

Each agent initializes its visual attributes in ``setup()``, then adds
its movement behaviour.

.. code-block:: cpp

   class OrbitAgent : public Agent {
   public:
       void setup() override {
           init_visual(this, "orbit", "Orbit",
                       "circle", "#4fc3f7", 24, 24);
           attributUpdated();
           addBehaviour(new OrbitBehaviour(this, 300, 150, 100));
       }
   };

   class BounceAgent : public Agent {
   public:
       void setup() override {
           init_visual(this, "bounce", "Bounce",
                       "square", "#e94560", 22, 22);
           attributUpdated();
           addBehaviour(new BounceBehaviour(this, 50, 80, 5, 20, 580));
       }
   };

   class PatrolAgent : public Agent {
   public:
       void setup() override {
           init_visual(this, "patrol", "Patrol",
                       "triangle", "#4caf50", 24, 24);
           attributUpdated();
           addBehaviour(new PatrolBehaviour(this, 500, 30, 3, 20, 280));
       }
   };

The ``main``
------------

.. code-block:: cpp

   int main() {
       AgentCore::initAgentSystem();

       Field env;
       AgentCore::initEnvironnementSystem(env);

       OrbitAgent  a1; a1.init();
       BounceAgent a2; a2.init();
       PatrolAgent a3; a3.init();

       AgentCore::syncAgentSystem();
       return 0;
   }

Running the simulation
----------------------

.. code-block:: bash

   # Terminal 1 - web visualization
   ./bin/agentview

   # Terminal 2 - start the simulation
   ./build/my_simulation

Open ``http://localhost:8080`` in your browser: the three agents appear
on the map and move in real time.

.. note::

   ``initEnvironnementSystem()`` must be called **before** the agents'
   ``init()``. The environment must be ready to receive the first
   ``attributUpdated()`` calls as soon as the agents start.

Available shapes
----------------

.. list-table::
   :widths: 30 70
   :header-rows: 1

   * - ``shape`` value
     - Rendering in agentview
   * - ``circle``
     - Circle
   * - ``square``
     - Square
   * - ``triangle``
     - Triangle
   * - ``diamond``
     - Diamond
   * - ``star``
     - Star

Colours accept any CSS value: ``"red"``, ``"#4fc3f7"``,
``"rgba(255, 100, 0, 0.8)"``.
