/*
 * EnvWatchBehaviour.cpp - voir EnvWatchBehaviour.hpp
 */

#include <gagent/env/EnvWatchBehaviour.hpp>

#include <nlohmann/json.hpp>

#include <atomic>
#include <deque>
#include <mutex>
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

    Impl(platform::EnvFilter f, platform::EnvAddress a, Mode m)
        : filter(std::move(f)), addr(std::move(a)), mode(m), broadcasts(filter.broadcasts) {}

    void stop()
    {
        running = false;
        if (thr.joinable()) thr.join();
    }
};

EnvWatchBehaviour::EnvWatchBehaviour(Agent* ag, platform::EnvFilter filter, Mode mode)
    : EnvWatchBehaviour(ag, std::move(filter), mode, platform::EnvAddress::fromEnvironment())
{}

EnvWatchBehaviour::EnvWatchBehaviour(Agent* ag, platform::EnvFilter filter, Mode mode,
                                     platform::EnvAddress addr)
    : Behaviour(ag), impl_(new Impl(std::move(filter), std::move(addr), mode))
{}

EnvWatchBehaviour::~EnvWatchBehaviour()
{
    impl_->stop();
}

void EnvWatchBehaviour::setBroadcasts(bool on) { impl_->broadcasts = on; }
std::uint64_t EnvWatchBehaviour::received() const { return impl_->received.load(); }

void EnvWatchBehaviour::onStart()
{
    // Dans le processus de l'agent : le thread y naît (pas avant un fork).
    Impl& m = *impl_;
    if (m.running) return;
    m.running = true;
    platform::EnvFilter f = m.filter;
    f.broadcasts = true;   // le choix se fait ici, à la volée (setBroadcasts)
    m.thr = std::thread([this, f] {
        Impl& im = *impl_;
        platform::EnvSubscription sub(f, im.addr);
        while (im.running) {
            std::string ev = sub.next(100);
            if (ev.empty()) continue;
            {
                std::lock_guard<std::mutex> lk(im.mtx);
                im.queue.push_back(std::move(ev));
            }
            restart();   // réveille l'agent : action() lira la file
        }
    });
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
