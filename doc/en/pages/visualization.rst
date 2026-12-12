Web visualization - agentview
=============================

``agentview`` is a minimal HTTP server (no external dependency) that
serves a real-time SVG visualization page of the gAgent environment.

.. figure:: /figures/visualization-flow.svg
   :align: center


Starting
--------

.. code-block:: bash

   # Start the simulation (creates the /tmp/gagent_env.sock socket)
   ./my_application

   # In another terminal:
   ./agentview            # port 8080 by default
   ./agentview 9090       # custom port

   # Open in the browser:
   #   http://localhost:8080

Environment variables
~~~~~~~~~~~~~~~~~~~~~

.. list-table::
   :header-rows: 1
   :widths: 30 70

   * - Variable
     - Role
   * - ``GAGENT_VIEW_PORT``
     - HTTP port (default: ``8080``)
   * - ``GAGENT_INSTANCE``
     - Platform instance to display (sockets
       ``/tmp/gagent_<instance>_env.sock`` and ``_ams.sock``; without the
       variable: ``/tmp/gagent_env.sock`` and ``/tmp/gagent_ams.sock``)


HTTP API
--------

.. list-table::
   :header-rows: 1
   :widths: 30 70

   * - Route
     - Response
   * - ``GET /``
     - HTML page (SVG visualization + JS)
   * - ``GET /api/agents``
     - JSON - list of visual agents (Environnement)
   * - ``GET /api/ams``
     - JSON - list of registered agents (AMS)
   * - ``GET /api/nsap``
     - JSON - NSAP snapshot stack

All JSON endpoints include ``Access-Control-Allow-Origin: *``.

``/api/agents`` format
~~~~~~~~~~~~~~~~~~~~~~

.. code-block:: json

   {
     "width": 600,
     "height": 300,
     "agents": [
       {
         "id":      "a1",
         "name":    "alice",
         "shape":   "circle",
         "color":   "#e94560",
         "pattern": "",
         "x":       120.0,
         "y":       80.0,
         "size_x":  20.0,
         "size_y":  20.0,
         "size_z":  10.0,
         "size":    10.0,
         "val":     "waiting"
       }
     ]
   }

``/api/ams`` format
~~~~~~~~~~~~~~~~~~~

.. code-block:: json

   {
     "agents": [
       {"name": "alice", "pid": 4521, "address": "/acl_alice", "state": "active"},
       {"name": "bob",   "pid": 4522, "address": "/acl_bob",   "state": "suspended"}
     ]
   }


Supported SVG shapes
--------------------

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - ``shape`` value
     - Rendering
   * - ``circle``
     - Circle centred on ``(x, y)``, radius ``max(size_x, size_y)/2``
   * - ``square``
     - ``size_x x size_y`` rectangle centred on ``(x, y)``
   * - ``triangle``
     - Isosceles triangle pointing up
   * - ``diamond``
     - Diamond (4 cardinal vertices)
   * - ``hexagon``
     - Regular hexagon
   * - ``star``
     - 5-pointed star
   * - ``M...``
     - Arbitrary SVG path (must start with ``M``) - applied with ``translate(x, y)``

If ``shape`` is empty or not recognized, ``circle`` is used.


User interface
--------------

.. figure:: /figures/visualization-ui.svg
   :align: center

- The SVG canvas adapts to the dimensions declared by ``Environnement``
  (``map_width`` x ``map_height``)
- The refresh rate can be set from 100 ms to 5 s with a slider
- In degraded mode (no env socket), the canvas is empty and the status
  shows ``env offline``


Integration in the Environnement
--------------------------------

``Environnement::serve()`` is started automatically by
``AgentCore::initEnvironnementSystem()`` in the child process, just
before ``event_loop()``.

.. code-block:: cpp

   class MyEnv : public gagent::Environnement {
   public:
       void init_env() override {
           // Set the map dimensions
           map_width  = 800;
           map_height = 400;
       }
       void link_attribut() override {
           link_id("id");
           link_name("name");
           link_pos_x("pos_x");
           link_pos_y("pos_y");
           link_shape("shape");
           link_color("color");
           link_size_x("size_x");
           link_size_y("size_y");
       }
       void event_loop() override {
           while (true) {
               make_agent();     // re-reads list_attr -> list_visual_agents
               sleep(1);
           }
       }
   };

   int main() {
       AgentCore::initAgentSystem();
       MyEnv env;
       AgentCore::initEnvironnementSystem(env);  // fork + automatic serve()

       // ...agents...

       AgentCore::syncAgentSystem();
   }

The Environnement socket is created at ``/tmp/gagent_env.sock`` by
default (``/tmp/gagent_<instance>_env.sock`` with ``GAGENT_INSTANCE``).

.. note::

   ``agentview`` and ``agentplatform`` are independent. You can run
   ``agentview`` without ``agentplatform`` (the AMS panel will be empty)
   and the other way round.


Environnement socket protocol
-----------------------------

``EnvClient`` (in ``libgagent``) can be used from any C++ program to
query the Environnement:

.. code-block:: cpp

   #include <gagent/platform/EnvClient.hpp>

   gagent::platform::EnvClient env;
   std::string json = env.getAgents();  // full JSON
   std::string nsap = env.getNsap();    // NSAP stack JSON

Low-level protocol (command line, one connection per request):

.. code-block:: text

   -> GET_AGENTS
   <- {"width":600,"height":300,"agents":[...]}

   -> GET_NSAP
   <- {"count":2,"snaps":[{"seq":0,"timestamp":"2026-03-23T14:00:00.000"},...]}

Python example:

.. code-block:: python

   import socket, json

   def env_request(cmd):
       s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
       s.connect('/tmp/gagent_env.sock')
       s.sendall((cmd + '\n').encode())
       data = b''
       s.settimeout(1.0)
       try:
           while True:
               chunk = s.recv(4096)
               if not chunk: break
               data += chunk
       except: pass
       s.close()
       return json.loads(data.decode().strip())

   agents = env_request('GET_AGENTS')
   print(f"{len(agents['agents'])} agent(s) in the environment")
