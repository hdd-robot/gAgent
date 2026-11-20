VI — Simulation reproductible
==============================

Une expérience multi-agent doit pouvoir être rejouée à l'identique : mêmes
délais, mêmes pertes, mêmes échéances, même trace. Le temps réel et le réseau
ne le permettent pas. Le **mode simulation** de gAgent exécute les mêmes
agents, les mêmes behaviours et les mêmes protocoles dans un seul processus,
en **temps virtuel**, sur un réseau simulé dont on règle les délais et les
pertes.

Garantie : **même graine et mêmes paramètres → même trace JSON Lines, octet
pour octet**, d'une exécution à l'autre et d'un processus à l'autre (même
binaire, même plateforme).

Principe
--------

.. code-block:: text

   Mode réel                              Mode simulation
   ──────────────────────────────         ──────────────────────────────
   un processus par agent (fork)          tous les agents, un processus
   un thread d'agent                      un seul thread
   ZeroMQ                                 SimTransport (délai, perte)
   horloge réelle                         horloge virtuelle
   ag.init()                              sim.add(ag)

``SimExecutor`` tient une file d'événements datés (livraisons de messages,
fins de calculs, échéances). Il fait tourner les behaviours prêts, puis
**saute** directement à l'événement suivant : une heure de protocole se
simule en quelques millisecondes. Une ``action()`` dure zéro temps virtuel.

Le code des agents ne change pas : ``block()``, ``receive()``, ``now()`` et
les échéances des protocoles passent par l'horloge de l'exécuteur.

Un exemple complet
------------------

``examples/sim_negotiation.cpp`` : une acheteuse transfère 20 obligations à
un vendeur (capacité 15) par le protocole FIPA Propose, sur un réseau qui
perd 10 % des messages.

.. code-block:: cpp

   #include <gagent/core/Executor.hpp>
   #include <gagent/protocols/Propose.hpp>
   using namespace std::chrono_literals;

   // Le vendeur accepte tant qu'il lui reste de la capacité.
   class Vendeur : public ProposeResponder {
   public:
       explicit Vendeur(Agent* ag) : ProposeResponder(ag, "vendeur") {}
       Decision evaluateProposal(const ACLMessage& offre) override {
           if (acceptees_ >= 15) return Decision::Reject;
           ++acceptees_;
           return Decision::Accept;
       }
   private:
       int acceptees_ = 0;
   };

   int main() {
       SimExecutor::Options o;
       o.seed               = 42;                         // graine
       o.default_link.delay = laws::uniform(5ms, 50ms);   // délai par trajet
       o.default_link.loss  = 0.10;                       // 10 % de pertes
       SimExecutor sim(o);

       sim.add(vendeur);     // pas d'init() : pas de fork
       sim.add(acheteuse);
       sim.runUntil(time::fromMicros(60'000'000));        // 60 s virtuelles
   }

Extrait simplifié : l'exemple complet gère aussi les relances et rend le
vendeur idempotent (une offre relancée reçoit la même réponse). Résultat
(graine 42) :

.. code-block:: text

   $ ./build/examples/sim_negotiation --trace negociation.jsonl
   Négociation simulée (graine 42, perte 10 %)
     obligations transférées : 15
     refusées (capacité)     : 5
     abandonnées (3 échecs)  : 0
     tentatives              : 22
     messages : 43 envoyés, 41 livrés, 2 perdus
     fin de la négociation à 1429 ms virtuelles

Deux messages perdus ont coûté deux relances : l'offre concernée a expiré
au bout de 200 ms (temps virtuel), puis l'acheteuse l'a renvoyée. Avec
``--seed 43`` les pertes tombent ailleurs ; avec ``--seed 42`` elles
retombent exactement au même endroit.

Régler le réseau
----------------

Chaque lien « émetteur → destinataire » suit un ``LinkModel`` :

.. list-table::
   :widths: 25 75
   :header-rows: 1

   * - Champ
     - Rôle
   * - ``delay``
     - loi du délai par message : ``laws::constant``, ``uniform``,
       ``exponential``, ``lognormal``, ``empirical`` (arrondi à la µs)
   * - ``loss``
     - probabilité de perte, indépendante par message
   * - ``fifo``
     - vrai (défaut) : les messages d'un lien ne se doublent pas, comme
       avec ZeroMQ sur TCP

.. code-block:: cpp

   // Un lien particulier : lent et peu fiable
   messaging::LinkModel satellite;
   satellite.delay = laws::lognormal(std::log(300'000.0), 0.3);   // ~300 ms
   satellite.loss  = 0.25;
   sim.simTransport().setLink("rover", "base", satellite);

   auto st = sim.simTransport().stats();   // envoyés, livrés, perdus

Chaque lien tire ses valeurs dans **son propre** flux aléatoire, dérivé de
la graine et du nom du lien : ajouter un agent ne change pas les tirages
des autres. À chaque envoi, la perte puis le délai sont toujours tirés, ce
qui fait que modifier la probabilité de perte ne décale pas les délais.

Modéliser un temps de calcul
----------------------------

Une ``action()`` ne prend aucun temps virtuel. Un temps de délibération
(planificateur, LLM) se déclare avec ``runAsync`` :

.. code-block:: cpp

   void action() override {
       if (!plan_) {
           AsyncOptions opt;
           opt.sim_duration = laws::exponential(40ms);   // Δ_plan
           plan_ = runAsync([p = probleme_] { return planificateur.resoudre(p); }, opt);
           block();
           return;
       }
       if (!plan_->ready()) { block(); return; }          // pas avant t + Δ
       executer(plan_->get());
   }

En simulation, le calcul s'exécute sur place, mais son résultat n'est
visible qu'à **t + Δ** : l'agent continue de répondre aux messages
entre-temps. En temps réel, le même code confie le calcul à un pool de
workers.

La trace
--------

``--trace`` (ou ``Logger::setJsonSink``) enregistre une ligne JSON par
événement, horodatée en temps virtuel :

.. code-block:: text

   {"ts":"1970-01-01T00:00:00.039Z","vt_us":39346,"event":"acl_recv","to":"vendeur","from":"acheteuse","perf":"propose","conv":"prp-acheteuse-1","content":"obligation-0"}
   {"ts":"1970-01-01T00:00:00.435Z","vt_us":435918,"event":"acl_drop","from":"acheteuse","to":"vendeur","perf":"propose","conv":"prp-acheteuse-11","reason":"sim_loss"}

- ``vt_us`` : instant virtuel en microsecondes ;
- ``acl_send`` / ``acl_recv`` : envoi et livraison ;
- ``acl_drop`` : message perdu (``sim_loss``) ou destinataire inconnu
  (``no_such_agent``) ;
- ``acl_unclaimed`` : message arrivé mais réclamé par aucun behaviour
  (par exemple une réponse arrivée après l'échéance) ;
- ``async_start`` / ``async_end`` : calculs ``runAsync``.

Elle se dépouille avec ``jq`` :

.. code-block:: bash

   jq -c 'select(.event == "acl_drop")' negociation.jsonl     # pertes
   jq -s 'map(select(.event == "acl_recv")) | length' negociation.jsonl

Reproductibilité : ce qu'il faut savoir
---------------------------------------

- La garantie vaut pour un même binaire sur une même plateforme. Les lois
  ``uniform``, ``constant`` et ``empirical`` sont calculées en entiers et
  donnent les mêmes valeurs partout ; ``exponential`` et ``lognormal``
  passent par la bibliothèque mathématique du système, qui peut différer
  d'une plateforme à l'autre.
- Les agents doivent avoir un nom (``setAgentName``) ; sinon
  ``SimExecutor`` les nomme ``agent-0``, ``agent-1``… dans l'ordre d'ajout.
  L'ordre d'ajout fait partie des paramètres.
- Pas de ``ThreadedBehaviour`` en simulation (refusé à l'exécution) : un
  thread rendrait l'ordre des événements imprévisible. ``PythonBehaviour``
  avec un vrai script est exclu aussi ; pour un agent LLM, enregistrer ses
  échanges en mode réel puis les **rejouer** (``PythonConfig::record_path``
  puis ``replay_path``, voir :doc:`../pages/python_agent`).
- Un behaviour qui ne bloque jamais ferait tourner la simulation à instant
  constant ; ``SimExecutor`` s'arrête alors et trace ``sim_livelock``.
- ``run()`` s'arrête quand plus rien n'est prévu ; avec des behaviours qui
  se réveillent périodiquement (``TickerBehaviour``, participants avec
  ``tick_ms``), utiliser ``runUntil(t)`` ou ``Options::horizon``.

L'exemple ``sim_negotiation`` est aussi un test : CTest le rejoue avec la
graine 42 et compare sa trace, octet pour octet, à la référence versionnée
``tests/data/sim_negotiation_seed42.jsonl``.
