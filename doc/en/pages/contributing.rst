Contributing
============

Development build
-----------------

.. code-block:: bash

   mkdir build && cd build
   cmake .. -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTS=ON
   make -j$(nproc)

Structure of a new agent
------------------------

1. Create your class in ``examples/`` or ``tests/``
2. Inherit from ``gagent::Agent``
3. Implement ``setup()``
4. Add your ``Behaviour`` objects in ``setup()``

Coding conventions
------------------

- C++17 minimum
- ``std::string`` everywhere (no ``char*``)
- Public headers -> ``include/gagent/{module}/``
- Private implementation -> ``src/{module}/``
- No external dependency in public headers (libgagent must not impose Qt, gRPC, etc.)

Adding a test
-------------

.. code-block:: cmake

   # In tests/CMakeLists.txt
   add_gagent_test(my_test  my_test.cpp)

Updating the documentation
--------------------------

.. code-block:: bash

   cd doc
   make html
   # -> doc/_build/html/index.html (French)

   cd doc/en
   make html
   # -> doc/en/_build/html/index.html (English)
