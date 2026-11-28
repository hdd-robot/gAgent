Behaviours
==========

Un ``Behaviour`` est l'unité de comportement d'un agent. Les behaviours d'un
agent sont **coopératifs** : un seul thread, le thread d'agent, les exécute à
tour de rôle dans le processus de l'agent. ``action()`` ne doit donc jamais
bloquer : pour attendre, un behaviour appelle ``block()``, ``block(d)`` ou
``blockUntil(t)`` et rend la main ; il est réveillé par un message qui lui
est aiguillé, par l'échéance, par ``restart()`` ou par la fin d'un
``runAsync()``.

Hiérarchie
----------

.. code-block:: text

   Behaviour
   +-- SimpleBehaviour
   |   +-- OneShotBehaviour    action() appelé une fois, done() = true
   |   +-- CyclicBehaviour     action() en boucle infinie, done() = false (final)
   |   +-- WakerBehaviour      attend N ms puis appelle onWake()
   |   +-- TickerBehaviour     appelle onTick() toutes les N ms
   +-- (direct)                done() libre à surcharger > usage recommandé

Utilisation
-----------

Créer un behaviour
~~~~~~~~~~~~~~~~~~

.. code-block:: cpp

   class MyBehaviour : public Behaviour {
       int count_ = 0;
   public:
       MyBehaviour(Agent* ag) : Behaviour(ag) {}

       void action() override {
           // logique du comportement
           count_++;
       }

       bool done() override {
           return count_ >= 10;  // arrêt après 10 itérations
       }

       void onStart() override { /* appelé avant la boucle */ }
       void onEnd()   override { /* appelé après la boucle */ }
   };

Enregistrer dans setup()
~~~~~~~~~~~~~~~~~~~~~~~~

.. code-block:: cpp

   void MyAgent::setup() override {
       addBehaviour(new MyBehaviour(this));
   }

.. warning::

   ``TickerBehaviour`` et ``CyclicBehaviour`` ont ``done()`` déclaré ``final``.
   Si tu as besoin d'un comportement avec arrêt conditionnel, hérite directement
   de ``Behaviour``.

TickerBehaviour
---------------

.. code-block:: cpp

   class MyTicker : public TickerBehaviour {
   public:
       MyTicker(Agent* ag) : TickerBehaviour(ag, 1000) {}  // 1000 ms

       void onTick() override {
           std::cout << "tick!\n";
       }
       // done() est final -> tourne indéfiniment
   };

WakerBehaviour
--------------

.. code-block:: cpp

   class MyWaker : public WakerBehaviour {
   public:
       MyWaker(Agent* ag) : WakerBehaviour(ag, 5000) {}  // déclenche après 5s

       void onWake() override {
           std::cout << "réveillé!\n";
       }
   };

Exécution et parallélisme
-------------------------

Les behaviours d'un agent tournent **à tour de rôle** sur le thread d'agent
(un ``action()`` par tour, dans l'ordre d'ajout). Ils partagent l'état de
l'agent sans verrou. L'agent s'arrête quand tous ses behaviours sont
terminés, ou sur ``doDelete()``.

.. code-block:: text

   processus de l'agent (fork)
   +-- thread d'agent : behaviours A, B, C à tour de rôle
   +-- thread gagent-reader : lecteur ZeroMQ unique (boîte aux lettres)
   +-- thread gagent-signals : signaux SIG_AGENT_* (agentmanager)
   +-- threads gagent-async : calculs runAsync (créés au premier appel)
   +-- un thread par ThreadedBehaviour (code bloquant, option)

Le parallélisme est **à la demande** : un calcul long passe par
``runAsync(f)`` (pool de workers, résultat livré sur le thread d'agent), un
code bloquant existant par ``ThreadedBehaviour`` ou
``addThreadedBehaviour(b)``. Voir :doc:`migration`.
