/*
 * Executor.cpp - RealExecutor (un agent par processus) et SimExecutor (E1)
 */

#include "Executor.hpp"
#include <gagent/utils/Logger.hpp>
#include <gagent/utils/CvWait.hpp>

#include <pthread.h>
#include <stdexcept>

namespace gagent {

namespace {

std::string agent_name(const Agent& a)
{
    std::string n = a.getAgentId().getAgentName();
    return n.empty() ? a.getAgentId().getAgentID() : n;
}

} // namespace

// -- RealExecutor -------------------------------------------------------------

RealExecutor::RealExecutor() : RealExecutor(Options{}) {}

RealExecutor::RealExecutor(Options opt)
    : opt_(opt)
    , clock_(opt.clock ? opt.clock : &time::RealClock::instance())
{}

RealExecutor::~RealExecutor()
{
    {
        std::lock_guard<std::mutex> lk(pool_m_);
        pool_stop_ = true;
    }
    pool_cv_.notify_all();
    for (auto& w : workers_) if (w.joinable()) w.join();
    if (agent_) agent_->attachExecutor(nullptr);
}

void RealExecutor::add(Agent& a)
{
    if (agent_)
        throw std::logic_error("RealExecutor : un seul agent par processus");
    agent_ = &a;
    a.attachExecutor(this);
}

void RealExecutor::run()
{
    if (!agent_) return;
    time::ClockScope scope(*clock_);

    while (true) {
        {
            std::lock_guard<std::mutex> lk(m_);
            if (stopped_) break;
        }
        if (agent_->finished()) break;
        if (agent_->runOnce()) continue;
        idleWait(agent_->nextDeadline());
    }
}

void RealExecutor::stop()
{
    std::lock_guard<std::mutex> lk(m_);
    stopped_ = true;
    cv_.notify_all();
}

void RealExecutor::wake(Agent&)
{
    std::lock_guard<std::mutex> lk(m_);
    dirty_ = true;
    cv_.notify_all();
}

void RealExecutor::idleWait(std::optional<time::TimePoint> deadline)
{
    std::unique_lock<std::mutex> lk(m_);
    auto woken = [this] { return dirty_ || stopped_; };

    if (!deadline) {
        cv_.wait(lk, woken);
    } else if (clock_ == &time::RealClock::instance()) {
        // RealClock = steady_clock : attente exacte jusqu'à l'échéance.
        auto until = std::chrono::steady_clock::time_point(
            std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                deadline->time_since_epoch()));
        detail::cvWaitUntil(cv_, lk, until, woken);
    } else {
        // Horloge externe (simulateur physique...) : son temps n'avance pas au
        // rythme du temps réel ; on la relit par tranches courtes.
        while (!woken() && clock_->now() < *deadline) {
            auto left = *deadline - clock_->now();
            auto slice = std::min<time::Duration>(left, std::chrono::milliseconds(10));
            detail::cvWaitFor(cv_, lk, slice, woken);
        }
    }
    dirty_ = false;
}

void RealExecutor::submitAsync(Agent& a, std::function<void()> job,
                               std::function<void()> done,
                               const AsyncOptions& opt)
{
    const std::string label = opt.label;
    const std::string who   = agent_name(a);
    LOG_JSON("async_start", {"subject", who}, {"label", label});

    std::lock_guard<std::mutex> lk(pool_m_);
    if (workers_.empty()) {
        const unsigned n = opt_.async_workers ? opt_.async_workers : 1;
        for (unsigned i = 0; i < n; ++i) {
            workers_.emplace_back(&RealExecutor::worker, this);
#ifdef __linux__
            pthread_setname_np(workers_.back().native_handle(), "gagent-async");
#endif
        }
    }
    jobs_.push_back([job = std::move(job), done = std::move(done), who, label]() {
        job();   // les exceptions sont capturées dans AsyncResult
        LOG_JSON("async_end", {"subject", who}, {"label", label});
        done();
    });
    pool_cv_.notify_one();
}

void RealExecutor::worker()
{
    for (;;) {
        std::function<void()> job;
        {
            std::unique_lock<std::mutex> lk(pool_m_);
            pool_cv_.wait(lk, [this] { return pool_stop_ || !jobs_.empty(); });
            if (pool_stop_ && jobs_.empty()) return;
            job = std::move(jobs_.front());
            jobs_.pop_front();
        }
        job();
    }
}

// -- SimExecutor --------------------------------------------------------------

SimExecutor::SimExecutor(Options opt)
    : opt_(opt)
    , clock_(time::TimePoint(time::Duration(0)))
    , async_rng_(random::Rng::derive(opt.seed, "async"))
{
    transport_ = std::make_shared<messaging::SimTransport>(*this, opt.seed, opt.default_link);
}

SimExecutor::~SimExecutor()
{
    // Ne pas toucher aux agents : ils peuvent avoir été détruits avant
    // l'exécuteur (déclarés après lui). Un agent ne doit plus être exécuté
    // une fois son exécuteur détruit.
}

void SimExecutor::add(Agent& a)
{
    if (a.getAgentId().getAgentName().empty())
        a.setAgentName("agent-" + std::to_string(agents_.size()));
    if (!a.hasTransport()) a.setTransport(transport_);
    a.attachExecutor(this);
    agents_.push_back(&a);
    retired_.push_back(false);
    time::ClockScope scope(clock_);
    a.setup();
}

void SimExecutor::schedule(time::TimePoint at, std::function<void()> fn)
{
    if (at < clock_.now()) at = clock_.now();
    events_.push(Event{at, seq_++, std::move(fn)});
}

std::size_t SimExecutor::indexOf(const Agent& a) const
{
    for (std::size_t i = 0; i < agents_.size(); ++i)
        if (agents_[i] == &a) return i;
    throw std::invalid_argument("SimExecutor : agent inconnu, l'ajouter d'abord");
}

void SimExecutor::kill(Agent& a, time::TimePoint at)
{
    const std::size_t i = indexOf(a);
    schedule(at, [this, i] {
        if (retired_[i]) return;
        LOG_JSON("agent_lifecycle", {"subject", agent_name(*agents_[i])}, {"state", "killed"});
        retired_[i] = true;
        agents_[i]->stopMailboxes();
    });
}

void SimExecutor::suspend(Agent& a, time::TimePoint at)
{
    const std::size_t i = indexOf(a);
    schedule(at, [this, i] { if (!retired_[i]) agents_[i]->doSuspend(); });
}

void SimExecutor::resume(Agent& a, time::TimePoint at)
{
    const std::size_t i = indexOf(a);
    schedule(at, [this, i] { if (!retired_[i]) agents_[i]->doWake(); });
}

std::optional<time::TimePoint> SimExecutor::nextEvent() const
{
    std::optional<time::TimePoint> best;
    if (!events_.empty()) best = events_.top().at;
    for (std::size_t i = 0; i < agents_.size(); ++i) {
        if (retired_[i]) continue;
        if (auto d = agents_[i]->nextDeadline())
            if (!best || *d < *best) best = d;
    }
    return best;
}

bool SimExecutor::stepAtCurrentInstant()
{
    // 1. Événements échus, un par pas, dans l'ordre (instant, séquence).
    if (!events_.empty() && events_.top().at <= clock_.now()) {
        Event e = events_.top();
        events_.pop();
        ++events_processed_;
        e.fn();
        return true;
    }

    // 2. Un pas d'agent, en tourniquet sur l'ordre d'ajout.
    const std::size_t n = agents_.size();
    for (std::size_t k = 0; k < n; ++k) {
        const std::size_t idx = (rr_ + k) % n;
        if (retired_[idx]) continue;
        Agent* a = agents_[idx];
        if (a->finished()) {
            retired_[idx] = true;
            a->stopMailboxes();
            a->takeDown();
            a->leaveEnvironment();
            rr_ = idx + 1;
            return true;
        }
        if (a->runOnce()) {
            rr_ = idx + 1;
            return true;
        }
    }
    return false;
}

bool SimExecutor::countStep()
{
    if (clock_.now() != instant_) { instant_ = clock_.now(); steps_at_instant_ = 0; }
    if (++steps_at_instant_ > opt_.max_steps_per_instant) {
        livelock_ = true;
        LOG_JSON_ERROR("sim_livelock", {"steps", steps_at_instant_});
        return false;
    }
    return true;
}

bool SimExecutor::step()
{
    time::ClockScope scope(clock_);
    if (stopped_ || livelock_) return false;

    if (stepAtCurrentInstant()) return countStep();

    auto nx = nextEvent();
    if (!nx || *nx > opt_.horizon) return false;
    clock_.advanceTo(*nx);
    return true;
}

void SimExecutor::run()
{
    while (step()) {}
}

void SimExecutor::runUntil(time::TimePoint t)
{
    time::ClockScope scope(clock_);
    for (;;) {
        if (stopped_ || livelock_) return;
        if (stepAtCurrentInstant()) {
            if (!countStep()) return;
            continue;
        }
        auto nx = nextEvent();
        if (!nx || *nx > t) {
            if (clock_.now() < t) clock_.advanceTo(t);
            return;
        }
        clock_.advanceTo(*nx);
    }
}

void SimExecutor::submitAsync(Agent& a, std::function<void()> job,
                              std::function<void()> done,
                              const AsyncOptions& opt)
{
    const std::string who = agent_name(a);
    LOG_JSON("async_start", {"subject", who}, {"label", opt.label});
    job();   // sur place : un seul thread, déterministe
    time::Duration d(0);
    if (opt.sim_duration) d = opt.sim_duration->sample(async_rng_);
    const std::string label = opt.label;
    schedule(clock_.now() + d, [done = std::move(done), who, label]() {
        LOG_JSON("async_end", {"subject", who}, {"label", label});
        done();
    });
}

} // namespace gagent
