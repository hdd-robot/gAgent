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

.. figure:: /figures/fr/behaviours-hierarchy.svg
   :align: center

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

À qui appartient un behaviour
-----------------------------

``addBehaviour(Behaviour*)`` laisse le behaviour à l'appelant : l'agent ne le
libère jamais, qu'il vienne de ``new``, d'un ``std::unique_ptr`` gardé
ailleurs ou d'un membre de l'agent ; on peut donc lire son état après sa fin.
Une fois fini, il est retiré de la liste d'exécution.

``addBehaviour(std::unique_ptr<Behaviour>)`` le confie à l'agent, qui le
libère dès qu'il est fini (après ``onEnd()``), ou au plus tard avec l'agent :
c'est la forme à employer pour les behaviours créés en cours de route, un par
conversation, que personne ne garde. Ne pas conserver de pointeur vers un tel
behaviour au-delà de sa fin. Un calcul lancé par ``runAsync()`` peut finir
après la destruction de son behaviour : le réveil est alors sans effet.

.. code-block:: cpp

   addBehaviour(std::make_unique<MaDemande>(this, "alice", "bob"));

Exception dans un behaviour
---------------------------

Une exception qui sort de ``action()``, ``done()`` ou ``onEnd()`` est tracée
(``behaviour_exception``, et un message sur la sortie d'erreur), puis l'agent
s'arrête comme après ``doDelete()`` : ``takeDown()`` est appelé et l'agent
est retiré de la plateforme. Les autres agents continuent.

L'arrêt ne passe pas inaperçu. L'agent prévient l'AMS avec la raison : ses
abonnés (``AMSWatchBehaviour``, voir :doc:`platform`) reçoivent l'événement
``dead``, dont ``reason`` porte le texte de l'exception. Il se retire aussi
du DF, sous son nom et sous celui de chacune de ses files : le DF n'annonce
plus les compétences d'un agent qui ne répond plus. Cela vaut pour un
processus d'agent comme pour un agent d'un exécuteur relié à la plateforme
(transport ZeroMQ) ; un agent de simulation n'y est pas inscrit.

``addBehaviour(nullptr)`` n'ajoute rien.

Exécution et parallélisme
-------------------------

Les behaviours d'un agent tournent **à tour de rôle** sur le thread d'agent
(un ``action()`` par tour, dans l'ordre d'ajout). Ils partagent l'état de
l'agent sans verrou. L'agent s'arrête quand tous ses behaviours sont
terminés, ou sur ``doDelete()``.

.. figure:: /figures/fr/agent-threads.svg
   :align: center

Le parallélisme est **à la demande** : un calcul long passe par
``runAsync(f)`` (pool de workers, résultat livré sur le thread d'agent), un
code bloquant existant par ``ThreadedBehaviour`` ou
``addThreadedBehaviour(b)``. Voir :doc:`migration`.
