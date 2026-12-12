Migrer de gAgent 2.x à 3.0
==========================

gAgent 3.0 refait l'**environnement** (entrées génériques, auteur noté par
la plateforme, abonnements) et ajoute ``GAGENT_INSTANCE``. Les agents, les
behaviours, les protocoles et le format des messages ne changent pas : un
programme qui n'utilise ni l'environnement ni les chemins de la plateforme
compile et tourne tel quel. Cette page liste ce qui casse, et quoi faire.

Ce qui casse
------------

.. list-table::
   :widths: 40 60
   :header-rows: 1

   * - 2.x
     - 3.0
   * - Écrire dans la file POSIX ``/envqueuemsg``
     - ``gagent::platform::EnvClient`` (``put``, ``merge``, ``remove``...),
       ou une ligne JSON sur ``ipc:///tmp/gagent_env.in`` (voir
       :doc:`../api/env`)
   * - ``Environnement::readDataFromQueueMsg()``, ``Environnement::serve()``
     - ``open()`` et ``close()``, ou ``start()`` (ouverture puis
       ``event_loop()``)
   * - ``const char* p = PlatformConfig::ams_socket_path();``
     - ``std::string`` : ``PlatformConfig::ams_socket_path().c_str()``
       (de même pour ``df_socket_path()`` et ``env_socket_path()``)
   * - Files ACL ``ipc:///tmp/acl_<instance>_<nom>``
     - ``ipc:///tmp/acl.<instance>.<nom>`` (seulement avec
       ``GAGENT_INSTANCE`` ; sans, ``acl_<nom>`` comme avant)

Ce qui change de comportement
-----------------------------

- ``Agent::attributUpdated()`` publie une entrée de type ``agent``. À
  l'arrêt de l'agent (et à sa migration), cette entrée est effacée si
  l'agent l'a créée ; un agent qui a seulement modifié l'entrée d'un autre
  ne l'efface pas.
- ``ParallelBehaviour::onEnd()`` appelle aussi ``onEnd()`` sur les enfants
  encore actifs (par exemple en ``WhenDone::ANY``) : un enfant qui libère
  des ressources dans ``onEnd()`` les libère désormais.
- ``EnvWatchBehaviour`` lève ``std::logic_error`` sous ``SimExecutor``,
  comme ``ThreadedBehaviour``.
- L'AMS reprend le nom d'un agent local mort : un agent tué puis relancé
  sous le même nom est accepté.
- ``agentplatform`` refuse de démarrer si une plateforme sert déjà la même
  instance.

Nouveautés
----------

- Environnement partagé : :doc:`../api/env`.
- Plusieurs plateformes sur une machine : ``GAGENT_INSTANCE``
  (:doc:`platform`).
- Paquet GNU Guix : ``guix build -f guix.scm``.
