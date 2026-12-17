/*
 * Executor.hpp - Qui fait avancer les agents, et quand
 *
 * L'agent sait exécuter un pas (Agent::runOnce : une action() d'un behaviour
 * prêt, ou une commande en attente) ; l'exécuteur décide quand, sur quel
 * thread et dans quel temps.
 *
 *   RealExecutor : mode réel, UN agent par processus (celui créé par
 *                  Agent::init() après fork). Le thread qui appelle run() est
 *                  le thread d'agent. Pool de workers pour runAsync().
 *
 *   SimExecutor  : simulation, tous les agents dans ce processus, un seul
 *                  thread, horloge virtuelle. Étape E1 : version minimale
 *                  (pas de transport simulé) pour les tests ; complétée en E3.
 */

#ifndef GAGENT_EXECUTOR_HPP_
#define GAGENT_EXECUTOR_HPP_

#include <gagent/core/Agent.hpp>
#include <gagent/core/Behaviour.hpp>
#include <gagent/messaging/SimTransport.hpp>
#include <gagent/random/Random.hpp>
#include <gagent/time/Clock.hpp>

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <queue>
#include <thread>
#include <vector>

namespace gagent {

class Executor {
public:
    virtual ~Executor() = default;

    /** Ajoute un agent (non possédé : l'appelant garantit sa durée de vie). */
    virtual void add(Agent& a) = 0;

    /** Fait tourner les agents jusqu'à ce qu'ils aient tous fini, ou stop(). */
    virtual void run() = 0;

    /** Demande l'arrêt de run() ; thread-safe. */
    virtual void stop() = 0;

    virtual time::IClock& clock() = 0;

    // -- Contrat interne agent - exécuteur ----------------------------------

    /** Un agent a du travail (message, réveil, commande) ; thread-safe. */
    virtual void wake(Agent& a) = 0;

    /**
     * Exécute <job> hors du thread de l'agent puis appelle <done> ; <done>
     * réveille le behaviour concerné. En simulation, <job> s'exécute sur
     * place et <done> est appelé à now() + durée simulée.
     */
    virtual void submitAsync(Agent& a, std::function<void()> job,
                             std::function<void()> done,
                             const AsyncOptions& opt) = 0;

    /** Vrai si les ThreadedBehaviour sont autorisés (réel seulement). */
    virtual bool allowsThreads() const = 0;
};

// -- RealExecutor -------------------------------------------------------------

class RealExecutor : public Executor {
public:
    struct Options {
        /** Workers du pool runAsync, créés au premier appel. */
        unsigned async_workers = 2;
        /** Horloge (RealClock par défaut ; horloge externe possible). */
        time::IClock* clock = nullptr;
    };

    RealExecutor();
    explicit RealExecutor(Options opt);
    ~RealExecutor() override;

    /** Un seul agent : un second add() lève std::logic_error. */
    void add(Agent& a) override;
    void run() override;
    void stop() override;
    time::IClock& clock() override { return *clock_; }

    void wake(Agent& a) override;
    void submitAsync(Agent& a, std::function<void()> job,
                     std::function<void()> done,
                     const AsyncOptions& opt) override;
    bool allowsThreads() const override { return true; }

private:
    void worker();
    /** Attend un réveil ou l'échéance <deadline> (en temps de l'horloge). */
    void idleWait(std::optional<time::TimePoint> deadline);

    Options       opt_;
    time::IClock* clock_;
    Agent*        agent_ = nullptr;

    std::mutex              m_;
    std::condition_variable cv_;
    bool                    dirty_   = false;
    bool                    stopped_ = false;

    // Pool runAsync
    std::mutex                          pool_m_;
    std::condition_variable             pool_cv_;
    std::deque<std::function<void()>>   jobs_;
    std::vector<std::thread>            workers_;
    bool                                pool_stop_ = false;
};

// -- SimExecutor --------------------------------------------------------------

/**
 * @brief Simulation à événements discrets, en temps virtuel, sur un thread.
 *
 * Une seule file d'événements, ordonnée par (instant, numéro de séquence) :
 * livraisons du SimTransport, fins de runAsync, actions planifiées. Entre deux
 * événements, les agents exécutent leurs behaviours prêts (tourniquet dans
 * l'ordre d'ajout) ; puis l'horloge saute au prochain événement ou à la
 * prochaine échéance de block(d). Une action() dure zéro temps virtuel.
 *
 * Reproductibilité : même graine, mêmes paramètres, même ordre d'ajout ->
 * même suite d'événements, donc même trace JSON (horodatée en temps virtuel).
 *
 * Transport : un agent ajouté sans transport reçoit le SimTransport de
 * l'exécuteur (délai et perte selon Options::default_link et setLink()). Un
 * agent auquel on a donné un transport (MockTransport...) le garde.
 */
class SimExecutor : public Executor, public messaging::IEventScheduler {
public:
    struct Options {
        std::uint64_t   seed = 0;
        /** Au-delà, run() s'arrête (les participants qui sondent ne finissent jamais). */
        time::TimePoint horizon = time::TimePoint::max();
        /** Modèle des liens du SimTransport (délai, perte, FIFO). */
        messaging::LinkModel default_link = {};
        /** Pas consécutifs à instant constant avant de déclarer un blocage actif. */
        std::uint64_t   max_steps_per_instant = 1000000;
    };

    explicit SimExecutor(Options opt);
    ~SimExecutor() override;

    /**
     * Ajoute un agent (nommé "agent-<i>" s'il n'a pas de nom), lui donne le
     * SimTransport s'il n'a pas de transport, et appelle son setup().
     */
    void add(Agent& a) override;
    /** Jusqu'à ce que plus rien ne se passe, ou l'horizon. */
    void run() override;
    void stop() override { stopped_ = true; }
    time::IClock& clock() override { return clock_; }

    /** Avance jusqu'à t inclus : tout ce qui est prévu avant ou à t est traité. */
    void runUntil(time::TimePoint t);

    /**
     * Traite UN pas : un événement échu, sinon une action() d'un agent prêt,
     * sinon saute à la prochaine échéance.
     * @return faux s'il n'y a plus rien à faire (ou horizon atteint).
     */
    bool step();

    // -- Pannes programmées ------------------------------------------------------

    /**
     * Arrête net l'agent à l'instant <at>, comme un processus tué : ni
     * takeDown(), ni onEnd(), ni message d'adieu. Ses messages en attente sont
     * perdus et ceux qui lui arrivent ensuite aussi (acl_drop, no_such_agent).
     * Un autre agent du même nom peut être ajouté après (relance).
     * Comme pour suspend() et resume(), un instant passé vaut maintenant, et
     * l'agent doit avoir été ajouté (std::invalid_argument sinon).
     */
    void kill(Agent& a, time::TimePoint at);
    /** Suspend l'agent à <at> : ses messages s'accumulent, ses échéances attendent. */
    void suspend(Agent& a, time::TimePoint at);
    /** Le réveille à <at> : messages et échéances passées sont traités alors. */
    void resume(Agent& a, time::TimePoint at);

    /** Transport simulé de cet exécuteur (liens, statistiques). */
    messaging::SimTransport& simTransport() { return *transport_; }

    // IEventScheduler
    time::TimePoint now() const override { return clock_.now(); }
    void schedule(time::TimePoint at, std::function<void()> fn) override;

    void wake(Agent&) override {}
    void submitAsync(Agent& a, std::function<void()> job,
                     std::function<void()> done,
                     const AsyncOptions& opt) override;
    bool allowsThreads() const override { return false; }

    /** Vrai si un behaviour a été arrêté pour boucle à instant constant. */
    bool livelockDetected() const { return livelock_; }

    /** Nombre d'événements traités (livraisons, fins de runAsync...). */
    std::uint64_t eventsProcessed() const { return events_processed_; }

private:
    struct Event {
        time::TimePoint       at;
        std::uint64_t         seq;
        std::function<void()> fn;
        bool operator>(const Event& o) const {
            return at != o.at ? at > o.at : seq > o.seq;
        }
    };

    std::optional<time::TimePoint> nextEvent() const;
    std::size_t indexOf(const Agent& a) const;
    bool stepAtCurrentInstant();
    bool countStep();   // détection de boucle à instant constant

    Options             opt_;
    time::VirtualClock  clock_;
    random::Rng         async_rng_;
    std::shared_ptr<messaging::SimTransport> transport_;
    std::vector<Agent*> agents_;
    std::vector<bool>   retired_;
    std::size_t         rr_ = 0;
    std::priority_queue<Event, std::vector<Event>, std::greater<Event>> events_;
    std::uint64_t       seq_ = 0;
    std::uint64_t       events_processed_ = 0;
    bool                stopped_ = false;
    bool                livelock_ = false;
    time::TimePoint     instant_{};
    std::uint64_t       steps_at_instant_ = 0;
};

} // namespace gagent

#endif /* GAGENT_EXECUTOR_HPP_ */
