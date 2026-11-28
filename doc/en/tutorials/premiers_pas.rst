1 - First steps
===============

This tutorial starts from scratch: you have not built gAgent yet and you
want your first agent running in less than ten minutes.

System prerequisites
--------------------

.. code-block:: bash

   sudo apt install cmake g++ libboost-all-dev libconfig++-dev \
                    flex bison libzmq3-dev nlohmann-json3-dev

Step 1 - Build gAgent
---------------------

Clone the repository and run the build:

.. code-block:: bash

   git clone https://codeberg.org/hdd-robot/gAgent.git gAgent
   cd gAgent
   cmake -S . -B build
   cmake --build build -j$(nproc)

Then install into ``dist/`` (the default prefix):

.. code-block:: bash

   cmake --install build/

You get the ``dist/`` directory at the root of the project:

.. code-block:: text

   dist/
   +-- src/               < starter template
   +-- include/gagent/    < public headers
   +-- lib/libgagent.so
   +-- bin/
       +-- agentplatform
       +-- agentmanager
       +-- agentmonitor
       +-- agentview

.. note::

   If you already have a ``dist/`` (archive, release), go straight to
   step 2 - no need to rebuild.

Step 2 - Copy the template into your project
--------------------------------------------

``dist/src/`` contains a ready-to-use project. Copy it to where you want
to work:

.. code-block:: bash

   cp -r dist/src/ ~/my-agents/hello
   cd ~/my-agents/hello

Contents:

.. code-block:: text

   hello/
   +-- CMakeLists.txt   < finds gAgent automatically
   +-- main.cpp         < an agent that says Hello every second
   +-- README.md

Step 3 - Build your agent
-------------------------

.. code-block:: bash

   mkdir build && cd build
   cmake .. -DCMAKE_BUILD_TYPE=Release
   cmake --build .

CMake looks for gAgent in ``../`` (the adjacent ``dist/``). If you moved
``dist/`` elsewhere, give its path:

.. code-block:: bash

   cmake .. -DCMAKE_PREFIX_PATH=/path/to/dist

Step 4 - Run
------------

The ``libgagent.so`` library is in ``dist/lib/``. Give this path to the
dynamic linker when you run the program:

.. code-block:: bash

   LD_LIBRARY_PATH=/path/to/dist/lib ./build/hello

Expected output:

.. code-block:: text

   [HelloAgent] Hello ! (1/5)
   [HelloAgent] Hello ! (2/5)
   [HelloAgent] Hello ! (3/5)
   [HelloAgent] Hello ! (4/5)
   [HelloAgent] Hello ! (5/5)

.. tip::

   To avoid typing ``LD_LIBRARY_PATH`` every time, export it in your
   shell or use ``ldconfig``:

   .. code-block:: bash

      # Option A - export in the current shell
      export LD_LIBRARY_PATH=/path/to/dist/lib:$LD_LIBRARY_PATH

      # Option B - system-wide installation (needs sudo)
      echo "/path/to/dist/lib" | sudo tee /etc/ld.so.conf.d/gagent.conf
      sudo ldconfig

Next
----

- Edit ``main.cpp`` to add your own behaviours.
- Start ``dist/bin/agentplatform`` to enable the FIPA platform (AMS + DF).
- See :doc:`/pages/messaging` to make two agents communicate.
