/*
 * EnvWatchBehaviour.cpp - voir EnvWatchBehaviour.hpp
 */

#include <gagent/env/EnvWatchBehaviour.hpp>
#include <gagent/core/Executor.hpp>

#include <nlohmann/json.hpp>

#include <atomic>
#include <deque>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>

using json = nlohmann::json;

namespace gagent {

namespace {

std::string as_text(const json& v)
{
    return v.is_string() ? v.get<std::string>() : v.dump();
}

EnvEvent to_event(const std::string& raw)
{
    EnvEvent e;
    e.json = raw;
    json j = json::parse(raw, nullptr, false);
    if (j.is_discarded()) return e;
    e.kind    = j.value("event", "");
    e.id      = j.value("id", "");
    e.type    = j.value("type", "");
    e.author  = j.value("author", "");
    e.version = j.value("version", std::uint64_t{0});
    e.time_ms = j.value("time_ms", std::int64_t{0});
    if (j.contains("changed") && j["changed"].is_array())
        for (auto& k : j["changed"]) if (k.is_string()) e.changed.push_back(k.get<std::string>());
    if (j.contains("old") && j["old"].is_object())
        for (auto it = j["old"].begin(); it != j["old"].end(); ++it)
            e.old_values[it.key()] = as_text(it.value());
    if (j.contains("new") && j["new"].is_object())
        for (auto it = j["new"].begin(); it != j["new"].end(); ++it)
            e.new_values[it.key()] = as_text(it.value());
    if (j.contains("content")) e.content = as_text(j["content"]);
    return e;
}

} // namespace

// Événements en attente au plus (agent suspendu, watcher abandonné) : au-delà,
// la file est vidée et l'abonnement repart de l'état complet (reset).
constexpr std::size_t MAX_QUEUE = 10000;

struct EnvWatchBehaviour::Impl {
    platform::EnvFilter  filter;
    platform::EnvAddress addr;
    Mode                 mode;

    std::atomic<bool> running{false};
    std::atomic<bool> broadcasts{true};
    std::thread       thr;
    std::mutex        mtx;
    std::deque<std::string> queue;
    std::atomic<std::uint64_t> received{0};
    bool finished = false;
    bool hooked   = false;   // fonction d'arrêt posée sur l'agent
    std::unique_ptr<platform::EnvSubscription> sub;   // prêt avant le thread

    Impl(platform::EnvFilter f, platform::EnvAddress a, Mode m)
        : filter(std::move(f)), addr(std::move(a)), mode(m), broadcasts(filter.broadcasts) {}

    void stop()
    {
        running = false;
        if (thr.joinable()) thr.join();
        sub.reset();
    }
};

EnvWatchBehaviour::EnvWatchBehaviour(Agent* ag, platform::EnvFilter filter, Mode mode)
    : EnvWatchBehaviour(ag, std::move(filter), mode, platform::EnvAddress::fromEnvironment())
{}

EnvWatchBehaviour::EnvWatchBehaviour(Agent* ag, platform::EnvFilter filter, Mode mode,
                                     platform::EnvAddress addr)
    : Behaviour(ag), impl_(std::make_shared<Impl>(std::move(filter), std::move(addr), mode))
{}

EnvWatchBehaviour::~EnvWatchBehaviour()
{
    impl_->stop();
}

void EnvWatchBehaviour::setBroadcasts(bool on) { impl_->broadcasts = on; }
std::uint64_t EnvWatchBehaviour::received() const { return impl_->received.load(); }

void EnvWatchBehaviour::onStart()
{
    // Un thread : refusé par un exécuteur sans thread (simulation), qui ne
    // pourrait pas être réveillé par lui.
    if (this_agent && this_agent->executor()
        && !this_agent->executor()->allowsThreads())
        throw std::logic_error(
            "EnvWatchBehaviour refusé : l'exécuteur (simulation) n'autorise pas de thread");

    Impl& m = *impl_;
    if (m.running) return;
    // Nouveau départ (état d'une FSM, séquence reprise) : rien de l'ancien.
    m.finished = false;
    {
        std::lock_guard<std::mutex> lk(m.mtx);
        m.queue.clear();
    }
    platform::EnvFilter f = m.filter;
    f.broadcasts = true;   // le choix se fait ici, à la volée (setBroadcasts)
    // Abonnement pris ici, dans le thread de l'agent : une écriture faite
    // juste après onStart() est vue. Le thread (dans le processus de
    // l'agent, pas avant un fork) ne fait que le lire.
    m.sub.reset(new platform::EnvSubscription(f, m.addr));
    m.running = true;
    m.thr = std::thread([this] {
        Impl& im = *impl_;
        while (im.running) {
            std::string ev = im.sub->next(100);
            if (ev.empty()) continue;
            {
                std::lock_guard<std::mutex> lk(im.mtx);
                if (im.queue.size() >= MAX_QUEUE) {
                    im.queue.clear();
                    im.sub->resync();
                    continue;
                }
                im.queue.push_back(std::move(ev));
            }
            restart();   // réveille l'agent : action() lira la file
        }
    });
    // Thread arrêté avec l'agent, même si onEnd() n'est jamais appelé.
    if (this_agent && !m.hooked) {
        m.hooked = true;
        std::weak_ptr<Impl> w = impl_;
        this_agent->addStopHook([w] { if (auto p = w.lock()) p->stop(); });
    }
}

void EnvWatchBehaviour::onEnd()
{
    impl_->stop();
}

void EnvWatchBehaviour::action()
{
    Impl& m = *impl_;
    std::string raw;
    {
        std::lock_guard<std::mutex> lk(m.mtx);
        if (!m.queue.empty()) {
            raw = std::move(m.queue.front());
            m.queue.pop_front();
        }
    }
    if (raw.empty()) {
        block();   // rien : dormir jusqu'au prochain événement
        return;
    }
    EnvEvent ev = to_event(raw);
    if (ev.kind == "broadcast" && !m.broadcasts) return;
    m.received++;
    onEvent(ev);
    if (m.mode == Mode::Once) m.finished = true;
}

bool EnvWatchBehaviour::done()
{
    return impl_->finished;
}

} // namespace gagent
