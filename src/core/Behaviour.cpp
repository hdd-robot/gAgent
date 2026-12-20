/*
 * Behaviour.cpp
 *
 *  Created on: 21 juil. 2014
 *      Author: cyberjunky
 *
 * Behaviours coopératifs : voir include/gagent/core/Behaviour.hpp.
 */

#include "Behaviour.hpp"
#include "Executor.hpp"
#include <gagent/utils/Logger.hpp>
#include <gagent/utils/CvWait.hpp>

#include <chrono>

namespace gagent {

namespace {

// Instant RealClock (µs depuis l'époque de steady_clock) -> time_point
// steady_clock, pour les attentes bloquantes des ThreadedBehaviour.
std::chrono::steady_clock::time_point to_steady(time::TimePoint t)
{
	return std::chrono::steady_clock::time_point(
		std::chrono::duration_cast<std::chrono::steady_clock::duration>(
			t.time_since_epoch()));
}

} // namespace

/**
 * Behaviour
 */

Behaviour::Behaviour() {
	this_agent = NULL;
	life_->self = this;
}

Behaviour::Behaviour(Agent* ag) {
	this_agent = ag;
	life_->self = this;
}

void Behaviour::action() {

}

bool Behaviour::done() {
	return true;
}

void Behaviour::onStart() {

}

void Behaviour::onEnd() {

}

Behaviour::~Behaviour() {
	{
		// Après ceci, un réveil encore en route ne touche plus ce behaviour.
		std::lock_guard<std::mutex> lk(life_->mtx);
		life_->self = nullptr;
	}
	releaseInbox();
}

int Behaviour::doDelete() {
	return this_agent->doDelete();
}

int Behaviour::doActivate() {
	return this_agent->doActivate();
}

int Behaviour::doSuspend() {
	return this_agent->doSuspend();
}

int Behaviour::doWait() {
	return this_agent->doWait();
}

int Behaviour::doWake() {
	return this_agent->doWake();
}

int Behaviour::doMove() {
	return this_agent->doMove();
}
int Behaviour::doAction(int a) {
	return this_agent->doAction(a);
}

// -- Attente ------------------------------------------------------------------

void Behaviour::block() {
	sched_.block_requested = true;
	sched_.block_until.reset();
}

void Behaviour::block(time::Duration d) {
	blockUntil(now() + d);
}

void Behaviour::blockUntil(time::TimePoint t) {
	sched_.block_requested = true;
	sched_.block_until = t;
}

void Behaviour::restart() {
	notifyWake();
}

void Behaviour::notifyWake() {
	sched_.wake.store(true);
	if (sched_.waker_override) { sched_.waker_override(); return; }
	if (sched_.parent)         { sched_.parent->notifyWake(); return; }
	if (this_agent) {
		if (Executor* ex = this_agent->executor()) ex->wake(*this_agent);
	}
}

time::TimePoint Behaviour::now() const {
	return time::currentClock().now();
}

// -- Messages -----------------------------------------------------------------

void Behaviour::listen(const std::string& queue_name) {
	std::lock_guard<std::mutex> lk(inbox_mtx_);
	if (queue_ == queue_name) return;
	queue_ = queue_name;
	inbox_.close();   // rouverte sur la nouvelle file au prochain usage
}

messaging::Inbox& Behaviour::inbox() {
	std::lock_guard<std::mutex> lk(inbox_mtx_);
	if (!inbox_ && this_agent) {
		std::string name = queue_;
		if (name.empty()) name = this_agent->getAgentId().getAgentName();
		if (name.empty()) name = this_agent->getAgentId().getAgentID();
		// Le réveil est appelé hors verrou par le thread qui dépose un message :
		// il tient le témoin de vie, pas le behaviour, qui peut être libéré
		// entre-temps (behaviour confié à l'agent, fini).
		inbox_ = messaging::Inbox(this_agent->mailbox(name), [life = life_] {
			std::lock_guard<std::mutex> lk(life->mtx);
			if (life->self) life->self->notifyWake();
		});
	}
	return inbox_;
}

void Behaviour::claim(const messaging::MessageTemplate& t) {
	inbox().addRule(t);
}

void Behaviour::unclaim(const messaging::MessageTemplate& t) {
	inbox().removeRule(t);
}

std::optional<ACLMessage> Behaviour::receive() {
	return inbox().tryTake();
}

std::optional<ACLMessage> Behaviour::receive(const messaging::MessageTemplate& t) {
	return inbox().tryTake(&t);
}

std::optional<ACLMessage> Behaviour::receiveUnclaimed() {
	auto& in = inbox();
	if (!in) return std::nullopt;
	in.listenUnclaimed(true);
	return in.mailbox()->tryTake(messaging::Mailbox::UNCLAIMED);
}

std::optional<ACLMessage> Behaviour::receiveBlocking(int timeout_ms) {
	return inbox().take(timeout_ms);
}

bool Behaviour::send(const ACLMessage& msg) {
	if (!this_agent || msg.getReceivers().empty()) return false;
	bool ok = true;
	for (const auto& r : msg.getReceivers())
		ok = this_agent->transport().send(r.name, msg) && ok;
	return ok;
}

std::size_t Behaviour::pendingMessages() const {
	std::lock_guard<std::mutex> lk(inbox_mtx_);
	return inbox_ ? inbox_.pending() : 0;
}

void Behaviour::releaseInbox() {
	std::lock_guard<std::mutex> lk(inbox_mtx_);
	inbox_.close();
}

// -- runAsync -----------------------------------------------------------------

void Behaviour::submitAsync(std::function<void()> job, std::function<void()> publish,
                            AsyncOptions opt) {
	// Le résultat n'est visible qu'à la livraison : en simulation, à
	// t + delta, même si le behaviour se réveille plus tôt pour autre chose.
	// Le témoin de vie : un behaviour détruit avant la fin du travail n'est
	// pas réveillé.
	std::function<void()> done = [life = life_, publish = std::move(publish)] {
		publish();
		std::lock_guard<std::mutex> lk(life->mtx);
		if (life->self) life->self->notifyWake();
	};
	Executor* ex = this_agent ? this_agent->executor() : nullptr;
	if (!ex) {   // hors exécuteur (tests manuels) : sur place
		job();
		done();
		return;
	}
	ex->submitAsync(*this_agent, std::move(job), std::move(done), opt);
}

/**
 * SimpleBehaviour
 */

SimpleBehaviour::SimpleBehaviour() :
		Behaviour() {

}

SimpleBehaviour::SimpleBehaviour(Agent* ag) :
		Behaviour(ag) {

}

SimpleBehaviour::~SimpleBehaviour() {
}

// OneShotBehaviour

OneShotBehaviour::OneShotBehaviour() :
		SimpleBehaviour() {

}

OneShotBehaviour::OneShotBehaviour(Agent* ag) :
		SimpleBehaviour(ag) {

}
void OneShotBehaviour::action() {

}

bool OneShotBehaviour::done() {
	return true;
}

OneShotBehaviour::~OneShotBehaviour() {
}

//  CyclicBehaviour

CyclicBehaviour::CyclicBehaviour() :
		SimpleBehaviour() {

}

CyclicBehaviour::CyclicBehaviour(Agent* ag) :
		SimpleBehaviour(ag) {

}
void CyclicBehaviour::action() {

}

bool CyclicBehaviour::done() {
	return false;
}

CyclicBehaviour::~CyclicBehaviour() {
}

// WakerBehaviour : échéance absolue, sans attente active.

WakerBehaviour::WakerBehaviour() : SimpleBehaviour(), internalTimer(0) {

}

WakerBehaviour::WakerBehaviour(Agent* ag, unsigned int timer) : SimpleBehaviour(ag) {
	this->internalTimer = timer;
}

void WakerBehaviour::action() {
	if (woken_) return;
	const auto t = now();
	if (!wake_at_) wake_at_ = t + std::chrono::milliseconds(internalTimer);
	if (t >= *wake_at_) {
		woken_ = true;
		this->onWake();
		return;
	}
	blockUntil(*wake_at_);
}

bool WakerBehaviour::done() {
	return woken_;
}

void WakerBehaviour::onWake() {

}

WakerBehaviour::~WakerBehaviour() {
}


// TickerBehaviour : échéancier absolu (début + k x période).

TickerBehaviour::TickerBehaviour() : SimpleBehaviour(), internalTimer(0) {

}

TickerBehaviour::TickerBehaviour(Agent* ag, unsigned int timer) : SimpleBehaviour(ag) {
	this->internalTimer = timer;
}

void TickerBehaviour::action() {
	const time::Duration period = std::chrono::milliseconds(internalTimer);
	if (period.count() == 0) { this->onTick(); return; }

	const auto t = now();
	if (!next_) next_ = t + period;

	if (t >= *next_) {
		this->onTick();
		*next_ += period;
		const auto after = now();
		if (after >= *next_) {
			// Dépassement : sauter les ticks manqués plutôt que les rattraper.
			const auto behind = (after - *next_) / period + 1;
			missed_ += static_cast<unsigned long>(behind);
			*next_  += behind * period;
			LOG_JSON("tick_overrun",
				{"agent",  this_agent ? this_agent->getAgentId().getAgentName() : ""},
				{"missed", std::to_string(behind)});
		}
	}
	blockUntil(*next_);
}

bool TickerBehaviour::done() {
	return false;
}

void TickerBehaviour::onTick() {

}

TickerBehaviour::~TickerBehaviour() {
}

// -- ThreadedBehaviour ---------------------------------------------------------

ThreadedBehaviour::ThreadedBehaviour(Behaviour* inner)
	: Behaviour(inner ? inner->this_agent : nullptr), inner_(inner)
{
	inner_->sched_.waker_override = [this] {
		std::lock_guard<std::mutex> lk(m_);
		cv_.notify_all();
	};
}

ThreadedBehaviour::~ThreadedBehaviour() {
	requestStop();
	if (thread_.joinable()) thread_.join();
}

void ThreadedBehaviour::requestStop() {
	stop_.store(true);
	std::lock_guard<std::mutex> lk(m_);
	cv_.notify_all();
}

void ThreadedBehaviour::onStart() {
	if (this_agent && this_agent->executor()
	    && !this_agent->executor()->allowsThreads())
		throw std::logic_error(
			"ThreadedBehaviour refusé : l'exécuteur (simulation) n'autorise pas de thread");
	if (!inner_->this_agent) inner_->this_agent = this_agent;
	// Nouvelle entrée (état d'un FSMBehaviour repris) : repartir de zéro.
	if (thread_.joinable()) { requestStop(); thread_.join(); }
	stop_.store(false);
	finished_.store(false);
	thread_ = std::thread(&ThreadedBehaviour::run, this);
}

void ThreadedBehaviour::run() {
	auto& S = inner_->sched_;
	try {
		inner_->onStart();
		while (!stop_.load()) {
			S.wake.store(false);
			S.block_requested = false;
			S.block_until.reset();
			inner_->action();
			if (inner_->done()) break;
			if (S.block_requested) {
				std::unique_lock<std::mutex> lk(m_);
				auto ready = [&] { return stop_.load() || S.wake.load(); };
				if (S.block_until) detail::cvWaitUntil(cv_, lk, to_steady(*S.block_until), ready);
				else               cv_.wait(lk, ready);
			}
		}
		inner_->onEnd();
	} catch (const std::exception& e) {
		std::cerr << "[ThreadedBehaviour] exception : " << e.what() << "\n";
	}
	inner_->releaseInbox();
	finished_.store(true);
	notifyWake();   // le wrapper, sur le thread de l'agent, passe à done()
}

void ThreadedBehaviour::action() {
	if (!finished_.load()) block();
}

bool ThreadedBehaviour::done() {
	return finished_.load();
}

void ThreadedBehaviour::onEnd() {
	requestStop();   // arrêté avant sa fin par un composite : ne pas l'attendre sans fin
	if (thread_.joinable()) thread_.join();
}

// -- CompositeBehaviour --------------------------------------------------------

CompositeBehaviour::CompositeBehaviour() : Behaviour() {}

CompositeBehaviour::CompositeBehaviour(Agent* ag) : Behaviour(ag) {}

CompositeBehaviour::~CompositeBehaviour() {
	for (auto* b : children_) delete b;
}

void CompositeBehaviour::addSubBehaviour(Behaviour* b) {
	b->this_agent = this_agent;
	b->sched_.parent = this;
	children_.push_back(b);
}

void CompositeBehaviour::removeSubBehaviour(Behaviour* b) {
	auto it = std::find(children_.begin(), children_.end(), b);
	if (it != children_.end()) children_.erase(it);
}

bool CompositeBehaviour::runChild(Behaviour* child) {
	auto& S = child->sched_;
	S.wake.store(false);
	S.block_requested = false;
	S.block_until.reset();
	child->action();
	return S.block_requested;
}

void CompositeBehaviour::blockLike(const Behaviour* child) {
	if (child->sched_.block_until) blockUntil(*child->sched_.block_until);
	else                           block();
}

// -- SequentialBehaviour -------------------------------------------------------

SequentialBehaviour::SequentialBehaviour() : CompositeBehaviour() {}

SequentialBehaviour::SequentialBehaviour(Agent* ag) : CompositeBehaviour(ag) {}

SequentialBehaviour::~SequentialBehaviour() {}

void SequentialBehaviour::onStart() {
	current_ = 0;
	if (!children_.empty())
		children_[current_]->onStart();
}

void SequentialBehaviour::action() {
	if (current_ >= children_.size()) return;

	Behaviour* cur = children_[current_];
	const bool blocked = runChild(cur);

	if (cur->done()) {
		cur->onEnd();
		cur->releaseInbox();
		++current_;
		if (current_ < children_.size())
			children_[current_]->onStart();
	} else if (blocked) {
		blockLike(cur);
	}
}

bool SequentialBehaviour::done() {
	return current_ >= children_.size();
}

// Arrêté avant la fin par un composite : l'enfant en cours est terminé aussi.
void SequentialBehaviour::onEnd() {
	if (current_ >= children_.size()) return;
	Behaviour* cur = children_[current_];
	current_ = children_.size();
	cur->onEnd();
	cur->releaseInbox();
}

// -- ParallelBehaviour ---------------------------------------------------------

ParallelBehaviour::ParallelBehaviour(WhenDone when)
	: CompositeBehaviour(), when_(when) {}

ParallelBehaviour::ParallelBehaviour(Agent* ag, WhenDone when)
	: CompositeBehaviour(ag), when_(when) {}

ParallelBehaviour::~ParallelBehaviour() {}

void ParallelBehaviour::onStart() {
	ended_.assign(children_.size(), false);
	for (auto* b : children_) b->onStart();
}

void ParallelBehaviour::action() {
	// action() puis done() : sans cet ordre, un OneShotBehaviour enfant
	// (done() == true dès le départ) ne serait jamais exécuté.
	if (ended_.size() != children_.size())
		ended_.resize(children_.size(), false);

	bool any_active  = false;
	bool all_blocked = true;
	std::optional<time::TimePoint> earliest;

	for (std::size_t i = 0; i < children_.size(); ++i) {
		if (ended_[i]) continue;
		Behaviour* c = children_[i];
		const bool blocked = runChild(c);
		if (c->done()) {
			c->onEnd();
			c->releaseInbox();
			ended_[i] = true;
			continue;
		}
		any_active = true;
		if (!blocked) { all_blocked = false; continue; }
		if (c->sched_.block_until &&
		    (!earliest || *c->sched_.block_until < *earliest))
			earliest = c->sched_.block_until;
	}

	// Bloqué si tous les enfants actifs le sont ; réveil à la plus proche
	// échéance, ou par le réveil d'un enfant.
	if (any_active && all_blocked && !done()) {
		if (earliest) blockUntil(*earliest);
		else          block();
	}
}

bool ParallelBehaviour::done() {
	if (children_.empty()) return true;
	if (ended_.size() != children_.size()) return false;  // pas encore démarré

	if (when_ == WhenDone::ANY) {
		for (bool e : ended_)
			if (e) return true;
		return false;
	}
	// WhenDone::ALL
	for (bool e : ended_)
		if (!e) return false;
	return true;
}

// Fin du parallèle (WhenDone::ANY : un enfant a fini) : les enfants encore
// actifs sont terminés eux aussi (onEnd()), pour qu'ils libèrent ce qu'ils
// tiennent (thread, abonnement).
void ParallelBehaviour::onEnd() {
	for (std::size_t i = 0; i < children_.size() && i < ended_.size(); ++i) {
		if (ended_[i]) continue;
		children_[i]->onEnd();
		children_[i]->releaseInbox();
		ended_[i] = true;
	}
}

// -- FSMBehaviour --------------------------------------------------------------

FSMBehaviour::FSMBehaviour() : CompositeBehaviour() {}

FSMBehaviour::FSMBehaviour(Agent* ag) : CompositeBehaviour(ag) {}

FSMBehaviour::~FSMBehaviour() {
	for (auto& [name, entry] : states_) delete entry.beh;
	// children_ n'est pas utilisé par FSMBehaviour - éviter double-delete
	children_.clear();
}

void FSMBehaviour::registerFirstState(Behaviour* b, const std::string& name) {
	b->this_agent = this_agent;
	b->sched_.parent = this;
	states_[name] = { b, false };
	first_state_  = name;
}

void FSMBehaviour::registerState(Behaviour* b, const std::string& name) {
	b->this_agent = this_agent;
	b->sched_.parent = this;
	states_[name] = { b, false };
}

void FSMBehaviour::registerLastState(Behaviour* b, const std::string& name) {
	b->this_agent = this_agent;
	b->sched_.parent = this;
	states_[name] = { b, true };
}

void FSMBehaviour::registerTransition(const std::string& from,
                                      const std::string& to,
                                      int exit_value) {
	transitions_[from][exit_value] = to;
}

void FSMBehaviour::registerDefaultTransition(const std::string& from,
                                             const std::string& to) {
	default_transitions_[from] = to;
}

void FSMBehaviour::registerTimeout(const std::string& state, time::Duration limit,
                                   const std::string& to) {
	if (limit <= time::Duration::zero())
		throw std::invalid_argument("FSMBehaviour : échéance de l'état '" + state +
		                            "' nulle ou négative");
	timeouts_[state] = { limit, to };
}

void FSMBehaviour::onStart() {
	finished_ = false;
	current_state_.clear();
	deadline_.reset();
	if (states_.count(first_state_)) enter(first_state_);
	else                             finished_ = true;   // rien à exécuter
}

void FSMBehaviour::enter(const std::string& name) {
	current_state_ = name;
	deadline_.reset();
	auto t = timeouts_.find(name);
	if (t != timeouts_.end()) deadline_ = now() + t->second.first;
	states_[name].beh->onStart();
}

void FSMBehaviour::leave(Behaviour* state) {
	state->onEnd();
	state->releaseInbox();
}

void FSMBehaviour::action() {
	if (finished_ || current_state_.empty()) return;

	auto it = states_.find(current_state_);
	if (it == states_.end()) { finished_ = true; return; }

	StateEntry& entry = it->second;
	Behaviour*  cur   = entry.beh;

	const bool blocked = runChild(cur);

	if (!cur->done()) {
		if (deadline_ && now() >= *deadline_) {
			const std::string to = timeouts_[current_state_].second;
			leave(cur);
			if (states_.count(to)) enter(to);
			else                   finished_ = true;
			return;
		}
		if (!blocked) return;
		const auto& until = cur->sched_.block_until;
		if (deadline_ && (!until || *deadline_ < *until)) blockUntil(*deadline_);
		else                                              blockLike(cur);
		return;
	}

	int ev = cur->exitValue();
	leave(cur);

	if (entry.is_last) { finished_ = true; return; }

	// Résolution de la transition
	std::string next;
	auto it_t = transitions_.find(current_state_);
	if (it_t != transitions_.end()) {
		auto it_ev = it_t->second.find(ev);
		if (it_ev != it_t->second.end())
			next = it_ev->second;
	}
	if (next.empty()) {
		auto it_d = default_transitions_.find(current_state_);
		if (it_d != default_transitions_.end())
			next = it_d->second;
	}
	if (next.empty() || !states_.count(next)) {
		finished_ = true;
		return;
	}

	enter(next);
}

bool FSMBehaviour::done() { return finished_; }

// Arrêté avant la fin par un composite : l'état en cours est terminé aussi.
void FSMBehaviour::onEnd() {
	auto it = states_.find(current_state_);
	if (finished_ || it == states_.end()) return;
	finished_ = true;
	leave(it->second.beh);
}
}
