/*
 * Behaviour.hpp - Behaviours coopératifs
 *
 *  Created on: 21 juil. 2014
 *      Author: cyberjunky
 *
 * Modèle d'exécution (gAgent 2.x)
 * -------------------------------
 * Les behaviours d'un agent sont exécutés à tour de rôle par UN thread
 * d'agent : action() ne doit jamais bloquer. Pour attendre, un behaviour
 * appelle block() / block(d) / blockUntil(t) puis rend la main ; il est
 * réveillé par un message qui lui est aiguillé, par l'échéance, par
 * restart() ou par la fin d'un runAsync().
 *
 *   void action() override {
 *       if (auto m = receive()) { traiter(*m); return; }
 *       block();                       // rien à faire : attendre un message
 *   }
 *
 * Réception : listen(nom) choisit la file (par défaut celle passée au
 * protocole), claim(modèle) pose une règle d'aiguillage, receive() lit sans
 * attendre les messages aiguillés vers ce behaviour. Voir Mailbox.hpp.
 *
 * Code bloquant existant : l'envelopper dans un ThreadedBehaviour (thread
 * dédié, ancien comportement), ou Agent::addThreadedBehaviour(b).
 */

#include <stdlib.h>
#include <unistd.h>
#include <iostream>
#include <string.h>
#include <stdio.h>
#include <cstdlib>
#include <sys/types.h>
#include <signal.h>
#include <pthread.h>
#include <vector>
#include <map>
#include <string>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <type_traits>
#include <unistd.h>
#include <boost/lexical_cast.hpp>
#include <gagent/utils/udp_client_server.hpp>
#include <gagent/messaging/Mailbox.hpp>
#include <gagent/random/Laws.hpp>
#include <gagent/time/Clock.hpp>



#ifndef BEHAVIOUR_H_
#define BEHAVIOUR_H_

#include "Agent.hpp"
namespace gagent {

// -- runAsync -----------------------------------------------------------------

/** Options d'un calcul long confié à runAsync(). */
struct AsyncOptions {
    /**
     * Durée du calcul en simulation (temps virtuel) : le résultat est livré à
     * now() + durée tirée de cette loi. Ignoré en temps réel. Absent : 0.
     */
    std::optional<laws::DelayLaw> sim_duration;

    /** Étiquette pour la trace (async_start / async_end). */
    std::string label;
};

/**
 * @brief Résultat d'un runAsync(). Lu sur le thread de l'agent, après le
 * réveil du behaviour.
 */
template <class R>
class AsyncResult {
public:
    bool ready() const { return ready_.load(std::memory_order_acquire); }
    bool failed() const { return ready() && error_ != nullptr; }

    /** Valeur calculée ; relance l'exception levée par le calcul. */
    R get() {
        if (!ready()) throw std::logic_error("AsyncResult::get : pas encore prêt");
        if (error_) std::rethrow_exception(error_);
        return std::move(*value_);
    }

    // interne : le calcul dépose son résultat, l'exécuteur le publie à
    // l'instant de livraison (t + delta en simulation, fin du calcul en réel).
    void setValue(R v)                 { value_ = std::move(v); }
    void setError(std::exception_ptr e){ error_ = e; }
    void publish()                     { ready_.store(true, std::memory_order_release); }

private:
    std::optional<R>    value_;
    std::exception_ptr  error_;
    std::atomic<bool>   ready_{false};
};

template <>
class AsyncResult<void> {
public:
    bool ready() const { return ready_.load(std::memory_order_acquire); }
    bool failed() const { return ready() && error_ != nullptr; }
    void get() {
        if (!ready()) throw std::logic_error("AsyncResult::get : pas encore prêt");
        if (error_) std::rethrow_exception(error_);
    }
    void setValue()                     {}
    void setError(std::exception_ptr e) { error_ = e; }
    void publish()                      { ready_.store(true, std::memory_order_release); }
private:
    std::exception_ptr  error_;
    std::atomic<bool>   ready_{false};
};

// -- Behaviour ----------------------------------------------------------------

class Behaviour {
public:
	Behaviour();
	Behaviour(Agent *);
	virtual void action();
	virtual bool done();

	virtual void onStart();
	virtual void onEnd();

	// Valeur de sortie utilisée par FSMBehaviour pour déterminer la transition.
	// À surcharger dans les états FSM pour retourner une valeur significative.
	virtual int exitValue() { return 0; }

	/**
	 * Vrai si ce behaviour doit tourner dans son propre thread : il est alors
	 * enveloppé automatiquement dans un ThreadedBehaviour par addBehaviour().
	 * Cas de PythonBehaviour (attente du script). Faux par défaut.
	 */
	virtual bool wantsOwnThread() const { return false; }

	virtual int doDelete();
	virtual int doActivate();
	virtual int doSuspend();
	virtual int doWait();
	virtual int doWake();
	virtual int doMove();
	int doAction(const int);

	virtual ~Behaviour();

	Agent* this_agent;

	// -- Attente (effet après le retour de action()) -------------------------

	/** Bloque jusqu'au prochain message aiguillé ici (ou restart()). */
	void block();
	/** Bloque au plus d : réveil sur message, restart() ou échéance. */
	void block(time::Duration d);
	/** Bloque jusqu'à l'instant t (échéance absolue, sans dérive). */
	void blockUntil(time::TimePoint t);
	/** Annule un block() en cours ; thread-safe. */
	void restart();

	// -- Messages (non bloquants) --------------------------------------------

	/** File de réception de ce behaviour (à fixer avant le premier claim/receive). */
	void listen(const std::string& queue_name);
	const std::string& queueName() const { return queue_; }

	/** Pose une règle d'aiguillage vers ce behaviour (voir Mailbox.hpp). */
	void claim(const messaging::MessageTemplate& t);
	void unclaim(const messaging::MessageTemplate& t);

	/** Prochain message aiguillé vers ce behaviour, sans attendre. */
	std::optional<ACLMessage> receive();
	/** Idem, filtré : les messages refusés par <t> restent en attente. */
	std::optional<ACLMessage> receive(const messaging::MessageTemplate& t);
	/**
	 * Prochain message de la file par défaut (réclamé par aucune règle).
	 * Le behaviour est ensuite réveillé à chaque message non réclamé.
	 */
	std::optional<ACLMessage> receiveUnclaimed();

	/**
	 * Attente bloquante d'un message aiguillé ici (au plus timeout_ms, temps
	 * réel). Réservé au code exécuté dans un ThreadedBehaviour.
	 */
	std::optional<ACLMessage> receiveBlocking(int timeout_ms);

	/** Envoie <msg> à chacun de ses destinataires via le transport de l'agent. */
	bool send(const ACLMessage& msg);

	/** Instant courant de l'exécuteur (réel ou virtuel). */
	time::TimePoint now() const;

	// -- Calcul long ---------------------------------------------------------

	/**
	 * Exécute f() hors du thread de l'agent (pool de workers en réel ; sur
	 * place en simulation, résultat livré à now() + sim_duration). Le
	 * behaviour est réveillé quand le résultat est prêt. f ne doit pas
	 * toucher à l'état de l'agent.
	 */
	template <class F>
	std::shared_ptr<AsyncResult<std::invoke_result_t<F>>>
	runAsync(F f, AsyncOptions opt = {})
	{
		using R = std::invoke_result_t<F>;
		auto res = std::make_shared<AsyncResult<R>>();
		std::function<void()> job = [res, f = std::move(f)]() mutable {
			try {
				if constexpr (std::is_void_v<R>) { f(); res->setValue(); }
				else                             { res->setValue(f()); }
			} catch (...) {
				res->setError(std::current_exception());
			}
		};
		submitAsync(std::move(job), [res] { res->publish(); }, std::move(opt));
		return res;
	}

	// -- État d'ordonnancement (interne : Agent, exécuteurs, composites) ----

	enum class RunState { New, Ready, Blocked, Done };

	struct Sched {
		RunState                        state = RunState::New;
		bool                            block_requested = false;
		std::optional<time::TimePoint>  block_until;
		std::atomic<bool>               wake{false};
		Behaviour*                      parent = nullptr;
		std::function<void()>           waker_override;  // ThreadedBehaviour
		bool                            owned = false;   // libéré par l'agent à sa fin
	} sched_;

	/**
	 * Témoin de vie : ce que garde un réveil venu d'un autre thread (fin d'un
	 * runAsync()). Si le behaviour a été détruit entre-temps, le réveil ne
	 * fait rien.
	 */
	struct Life {
		std::mutex mtx;
		Behaviour* self = nullptr;   // nul une fois le behaviour détruit
	};

	/** Signale qu'un événement attend ce behaviour (thread-safe). */
	void notifyWake();

	/** Messages en attente aiguillés vers ce behaviour. */
	std::size_t pendingMessages() const;

	/** Ferme l'Inbox (fin du behaviour) : les messages restants sont réaiguillés. */
	void releaseInbox();
	std::shared_ptr<Life> life_ = std::make_shared<Life>();

	bool isBlocked() const { return sched_.state == RunState::Blocked; }

protected:
	/** <publish> rend le résultat visible ; appelé à l'instant de livraison. */
	void submitAsync(std::function<void()> job, std::function<void()> publish,
	                 AsyncOptions opt);

private:
	messaging::Inbox& inbox();

	std::string       queue_;
	messaging::Inbox  inbox_;
	mutable std::mutex inbox_mtx_;
};

/*
 *  SimpleBehaviour
 */

class SimpleBehaviour: public Behaviour {
public:
	SimpleBehaviour();
	SimpleBehaviour(Agent*);
	virtual ~SimpleBehaviour();
	Agent* thisAgent;
};



class OneShotBehaviour: public SimpleBehaviour {
public:
	OneShotBehaviour();
	OneShotBehaviour(Agent*);
	virtual void action();
	virtual bool done() final;
	virtual ~OneShotBehaviour();
};

class CyclicBehaviour: public SimpleBehaviour {
public:
	CyclicBehaviour();
	CyclicBehaviour(Agent*);
	virtual void action();
	virtual bool done() final;
	virtual ~CyclicBehaviour();
};

/*
 *  WakerBehaviour : onWake() une fois, timeout_ms après le démarrage.
 */

class WakerBehaviour: public SimpleBehaviour {
public:
	WakerBehaviour();
	WakerBehaviour(Agent*, unsigned int timeout_ms);
	virtual void action() final;
	virtual bool done() final;
	virtual void onWake();
	virtual ~WakerBehaviour();
private :
	unsigned int internalTimer;
	std::optional<time::TimePoint> wake_at_;
	bool woken_ = false;
};

/*
 *  TickerBehaviour : onTick() toutes les period_ms, sur un échéancier
 *  absolu (début + k x période) : pas de dérive. Un tick en retard d'une
 *  période ou plus est tracé (tick_overrun) et les ticks manqués sautés.
 */

class TickerBehaviour: public SimpleBehaviour {
public:
	TickerBehaviour();
	TickerBehaviour(Agent*, unsigned int period_ms);
	virtual void action() final;
	virtual bool done() final;
	virtual void onTick();
	virtual ~TickerBehaviour();

	/** Ticks sautés depuis le démarrage (dépassements). */
	unsigned long missedTicks() const { return missed_; }
private :
	unsigned int internalTimer;
	std::optional<time::TimePoint> next_;
	unsigned long missed_ = 0;
};

// -- ThreadedBehaviour ---------------------------------------------------------

/**
 * @brief Exécute un behaviour dans son propre thread (compatibilité).
 *
 * Pour le code qui bloque dans action() (acl_receive avec délai, sleep,
 * bibliothèque synchrone) : il retrouve le fonctionnement d'avant (une boucle
 * action()/done() dans un thread dédié) sans gêner les behaviours coopératifs
 * de l'agent. Le behaviour enveloppé peut aussi appeler block() et
 * receiveBlocking(). Refusé en simulation.
 *
 * Le ThreadedBehaviour ne prend pas possession du behaviour enveloppé.
 */
class ThreadedBehaviour : public Behaviour {
public:
	explicit ThreadedBehaviour(Behaviour* inner);
	~ThreadedBehaviour() override;

	void onStart() override;
	void action() override;
	bool done() override;
	void onEnd() override;   // joint le thread (déjà terminé)

	Behaviour* inner() const { return inner_; }

	/** Demande l'arrêt de la boucle (au prochain tour) ; non bloquant. */
	void requestStop();

private:
	void run();

	Behaviour*               inner_;
	std::thread              thread_;
	std::mutex               m_;
	std::condition_variable  cv_;
	std::atomic<bool>        finished_{false};
	std::atomic<bool>        stop_{false};
};

// -- CompositeBehaviour --------------------------------------------------------

/**
 * Behaviour de base pour les comportements composites.
 * Gère une liste de sous-behaviours et leur cycle de vie. Un composite est
 * bloqué quand ses enfants actifs le sont ; un réveil d'enfant le réveille.
 */
class CompositeBehaviour : public Behaviour {
public:
	CompositeBehaviour();
	explicit CompositeBehaviour(Agent*);
	virtual ~CompositeBehaviour();

	void addSubBehaviour(Behaviour* b);
	void removeSubBehaviour(Behaviour* b);

protected:
	/** Exécute une action() de l'enfant ; vrai s'il a demandé à bloquer. */
	static bool runChild(Behaviour* child);
	/** Bloque le composite selon l'échéance (éventuelle) d'un enfant. */
	void blockLike(const Behaviour* child);

	std::vector<Behaviour*> children_;
};

// -- SequentialBehaviour -------------------------------------------------------

/**
 * Exécute les sous-behaviours séquentiellement, un par un dans l'ordre
 * d'ajout. Termine quand tous les enfants sont terminés.
 */
class SequentialBehaviour : public CompositeBehaviour {
public:
	SequentialBehaviour();
	explicit SequentialBehaviour(Agent*);
	virtual ~SequentialBehaviour();

	void action()  override;
	bool done()    override;
	void onStart() override;
	void onEnd()   override;

private:
	std::size_t current_ = 0;
};

// -- ParallelBehaviour ---------------------------------------------------------

/**
 * Exécute tous les sous-behaviours à chaque tour.
 *
 * WhenDone::ALL  - termine quand tous les enfants sont terminés (défaut)
 * WhenDone::ANY  - termine dès qu'un enfant est terminé
 */
class ParallelBehaviour : public CompositeBehaviour {
public:
	enum class WhenDone { ALL, ANY };

	explicit ParallelBehaviour(WhenDone when = WhenDone::ALL);
	ParallelBehaviour(Agent*, WhenDone when = WhenDone::ALL);
	virtual ~ParallelBehaviour();

	void action()  override;
	bool done()    override;
	void onStart() override;
	void onEnd()   override;

private:
	WhenDone when_;
	// Enfants dont onEnd() a déjà été appelé (ils ne sont plus exécutés).
	std::vector<bool> ended_;
};

// -- FSMBehaviour --------------------------------------------------------------

/**
 * Machine à états finis (FSM).
 *
 * Usage :
 *   registerFirstState(new StateA(ag), "A");
 *   registerState     (new StateB(ag), "B");
 *   registerLastState (new StateC(ag), "C");
 *   registerTransition("A", "B", 0);   // StateA::exitValue() == 0 -> B
 *   registerTransition("A", "C", 1);   // StateA::exitValue() == 1 -> C
 *   registerDefaultTransition("B", "C");
 *   registerTimeout("B", std::chrono::seconds(5), "A");   // B trop long -> A
 *
 * Chaque état est un Behaviour dont onEnd() peut fixer exitValue().
 */
class FSMBehaviour : public CompositeBehaviour {
public:
	FSMBehaviour();
	explicit FSMBehaviour(Agent*);
	virtual ~FSMBehaviour();

	void registerFirstState(Behaviour* b, const std::string& name);
	void registerState     (Behaviour* b, const std::string& name);
	void registerLastState (Behaviour* b, const std::string& name);

	// Transition de <from> vers <to> quand l'état courant retourne exit_value
	void registerTransition       (const std::string& from,
	                               const std::string& to,
	                               int exit_value);
	// Transition par défaut (quand aucune transition spécifique ne correspond)
	void registerDefaultTransition(const std::string& from,
	                               const std::string& to);

	/**
	 * Échéance d'un état, comptée à chaque entrée : s'il n'a pas fini après
	 * <limit>, il est arrêté (onEnd()) et l'automate passe à <to>. Un état qui
	 * finit à l'instant même de l'échéance suit sa transition normale. Une
	 * action() en cours n'est jamais interrompue.
	 */
	void registerTimeout(const std::string& state, time::Duration limit,
	                     const std::string& to);

	void action()  override;
	bool done()    override;
	void onStart() override;
	void onEnd()   override;

private:
	void enter(const std::string& name);
	void leave(Behaviour* state);

	struct StateEntry {
		Behaviour* beh;
		bool       is_last = false;
	};

	std::map<std::string, StateEntry>                 states_;
	std::map<std::string, std::map<int, std::string>> transitions_;
	std::map<std::string, std::string>                default_transitions_;
	std::map<std::string, std::pair<time::Duration, std::string>> timeouts_;
	std::optional<time::TimePoint> deadline_;   // de l'état courant
	std::string first_state_;
	std::string current_state_;
	bool        finished_ = false;
};

}
#else
namespace gagent {
class Behaviour;
}
#endif /* BEHAVIOUR_H_ */
