API - Environment
=================

Module ``gagent/env``: shared environment and NSAP snapshot stack.

Environnement
-------------

.. doxygenclass:: gagent::Environnement
   :members:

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
     - Pushes the current state. Returns the size of the stack.
   * - ``pull_nsap()``
     - ``int``
     - Restores the most recent snapshot (LIFO). Returns the remaining size, ``-1`` if empty.
   * - ``clear_nsap()``
     - ``void``
     - Empties the whole stack without changing the current state.
   * - ``get_nsaps()``
     - ``map<int,string>*``
     - Returns the index ``{ sequence -> ISO timestamp }``.

See :doc:`../pages/nsap` for complete examples.

Visualization socket
~~~~~~~~~~~~~~~~~~~~

``serve(socket_path)`` starts a Unix socket server (in a separate
thread) that exposes ``list_attr`` as JSON. It is called automatically by
``AgentCore::initEnvironnementSystem()``.

.. list-table::
   :widths: 30 70
   :header-rows: 1

   * - Socket command
     - Response
   * - ``GET_AGENTS``
     - JSON ``{width, height, agents:[...]}``
   * - ``GET_NSAP``
     - JSON ``{count, snaps:[{seq, timestamp},...]}``

See :doc:`../pages/visualization` for full usage.

VisualAgent
-----------

.. doxygenclass:: gagent::VisualAgent
   :members:

EnvClient
---------

``gagent::platform::EnvClient`` (``include/gagent/platform/EnvClient.hpp``)
is the C++ client of the Environnement socket.

.. list-table::
   :widths: 35 65
   :header-rows: 1

   * - Method
     - Description
   * - ``getAgents() -> string``
     - Returns the ``GET_AGENTS`` JSON (empty string if no environment)
   * - ``getNsap() -> string``
     - Returns the ``GET_NSAP`` JSON (empty string if no environment)

.. code-block:: cpp

   #include <gagent/platform/EnvClient.hpp>

   gagent::platform::EnvClient env;
   std::string json = env.getAgents();
   if (json.empty())
       std::cerr << "Environment not available\n";
