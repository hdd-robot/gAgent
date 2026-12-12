Migrating from gAgent 2.x to 3.0
================================

gAgent 3.0 rebuilds the **environment** (generic entries, author noted by
the platform, subscriptions) and adds ``GAGENT_INSTANCE``. Agents,
behaviours, protocols and the message format do not change: a program that
uses neither the environment nor the platform's paths compiles and runs as
it is. This page lists what breaks and what to do.

What breaks
-----------

.. list-table::
   :widths: 40 60
   :header-rows: 1

   * - 2.x
     - 3.0
   * - Writing to the POSIX queue ``/envqueuemsg``
     - ``gagent::platform::EnvClient`` (``put``, ``merge``, ``remove``...),
       or a JSON line on ``ipc:///tmp/gagent_env.in`` (see
       :doc:`../api/env`)
   * - ``Environnement::readDataFromQueueMsg()``, ``Environnement::serve()``
     - ``open()`` and ``close()``, or ``start()`` (open, then
       ``event_loop()``)
   * - ``const char* p = PlatformConfig::ams_socket_path();``
     - ``std::string``: ``PlatformConfig::ams_socket_path().c_str()``
       (likewise for ``df_socket_path()`` and ``env_socket_path()``)
   * - ACL queues ``ipc:///tmp/acl_<instance>_<name>``
     - ``ipc:///tmp/acl.<instance>.<name>`` (only with
       ``GAGENT_INSTANCE``; without it, ``acl_<name>`` as before)

What behaves differently
------------------------

- ``Agent::attributUpdated()`` publishes an entry of type ``agent``. When
  the agent stops (and when it migrates), this entry is deleted if the
  agent created it; an agent that only modified another agent's entry does
  not delete it.
- ``ParallelBehaviour::onEnd()`` also calls ``onEnd()`` on the children
  still running (for example with ``WhenDone::ANY``): a child that releases
  resources in ``onEnd()`` now releases them.
- ``EnvWatchBehaviour`` throws ``std::logic_error`` under ``SimExecutor``,
  like ``ThreadedBehaviour``.
- The AMS takes back the name of a dead local agent: an agent killed and
  restarted under the same name is accepted.
- ``agentplatform`` refuses to start if a platform already serves the same
  instance.

New
---

- Shared environment: :doc:`../api/env`.
- Several platforms on one machine: ``GAGENT_INSTANCE``
  (:doc:`platform`).
- GNU Guix package: ``guix build -f guix.scm``.
