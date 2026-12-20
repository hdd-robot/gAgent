/*
 * PlatformWatch.cpp - voir PlatformWatch.hpp
 */

#include <gagent/platform/PlatformWatch.hpp>
#include <gagent/core/Executor.hpp>
#include "PlatformSocket.hpp"
#include "../../platform/common/properties.hpp"

#include <atomic>
#include <chrono>
#include <deque>
#include <iostream>
#include <mutex>
#include <optional>
#include <poll.h>
#include <sstream>
#include <stdexcept>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

namespace gagent {
namespace platform {

namespace {

using Steady = std::chrono::steady_clock;

/** Connexion d'abonnement, reprise quand elle est perdue. */
class EventStream {
public:
    EventStream(PlatformService service, std::string topic)
        : service_(service), command_("SUBSCRIBE " + std::move(topic) + "\n") {}
    ~EventStream() { close(); }

    /** Se connecte et attend l'accord de la plateforme (au plus 1 s). */
    bool open()
    {
        next_try_ = Steady::now() + std::chrono::milliseconds(200);
        fd_ = open_platform_socket(service_);
        if (fd_ < 0) return false;
        if (::send(fd_, command_.data(), command_.size(), MSG_NOSIGNAL)
                != static_cast<ssize_t>(command_.size())) { close(); return false; }
        heard_ = Steady::now();
        const auto limit = heard_ + std::chrono::seconds(1);
        while (Steady::now() < limit) {
            if (auto l = line()) {
                if (*l == "OK") return true;
                if (!warned_) std::cerr << "[PlatformWatch] abonnement refusé par la plateforme ("
                                        << *l << ")\n";
                warned_   = true;
                next_try_ = Steady::now() + std::chrono::seconds(5);
                break;
            }
            if (!fill(50)) break;
        }
        close();
        return false;
    }

    /** Prochaine ligne "genre champs" ; rien après environ <timeout_ms>. */
    std::optional<std::string> next(int timeout_ms)
    {
        if (fd_ < 0) {
            if (Steady::now() < next_try_ || !open()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(timeout_ms));
                return std::nullopt;
            }
        }
        auto l = line();
        if (!l) {
            // Le serveur écrit au moins toutes les 5 s.
            if (!fill(timeout_ms) || Steady::now() - heard_ > std::chrono::seconds(15)) return lost();
            l = line();
        }
        if (!l || l->rfind("EVENT ", 0) != 0) return std::nullopt;   // PING
        return l->substr(6);
    }

    /** Coupe la connexion : l'état présent sera relu. */
    std::string lost()
    {
        close();
        return "reset";
    }

private:
    void close()
    {
        if (fd_ >= 0) ::close(fd_);
        fd_ = -1;
        buffer_.clear();
    }
    std::optional<std::string> line()
    {
        const auto nl = buffer_.find('\n');
        if (nl == std::string::npos) return std::nullopt;
        std::string l = buffer_.substr(0, nl);
        buffer_.erase(0, nl + 1);
        return l;
    }
    /** Lit ce qui est arrivé ; faux si la connexion est perdue. */
    bool fill(int timeout_ms)
    {
        struct pollfd p { fd_, POLLIN, 0 };
        const int r = ::poll(&p, 1, timeout_ms);
        if (r <= 0) return r == 0 || errno == EINTR;
        char buf[4096];
        const ssize_t n = ::recv(fd_, buf, sizeof(buf), MSG_DONTWAIT);
        if (n <= 0) return n < 0 && (errno == EAGAIN || errno == EINTR);
        buffer_.append(buf, static_cast<std::size_t>(n));
        heard_ = Steady::now();
        return true;
    }

    PlatformService    service_;
    std::string        command_;
    std::string        buffer_;
    int                fd_ = -1;
    bool               warned_ = false;
    Steady::time_point heard_{}, next_try_{};
};

// Au-delà (agent suspendu), la file est vidée et l'état présent relu.
constexpr std::size_t MAX_QUEUE = 10000;

} // namespace

struct PlatformWatchBehaviour::Impl {
    PlatformService         service;
    std::string             topic;
    std::atomic<bool>       running{false};
    bool                    finished = false;
    bool                    hooked = false;
    std::thread             thr;
    std::mutex              mtx;
    std::deque<std::string> queue;

    Impl(PlatformService s, std::string t) : service(s), topic(std::move(t)) {}
    void stop()
    {
        running = false;
        if (thr.joinable()) thr.join();
    }
};

PlatformWatchBehaviour::PlatformWatchBehaviour(Agent* ag, Source source, const std::string& topic)
    : Behaviour(ag)
    , impl_(std::make_shared<Impl>(source == Source::AMS ? PlatformService::AMS : PlatformService::DF,
                                   topic.empty() ? "*" : topic))
{}

PlatformWatchBehaviour::~PlatformWatchBehaviour() { impl_->stop(); }

void PlatformWatchBehaviour::onStart()
{
    if (this_agent && this_agent->executor() && !this_agent->executor()->allowsThreads())
        throw std::logic_error(
            "PlatformWatchBehaviour refusé : l'exécuteur (simulation) n'autorise pas de thread");
    Impl& m = *impl_;
    if (m.running) return;
    m.stop();
    m.finished = false;
    {
        std::lock_guard<std::mutex> lk(m.mtx);
        m.queue.clear();
    }
    // Abonné dès ici : un changement fait juste après onStart() est vu.
    auto stream = std::make_shared<EventStream>(m.service, m.topic);
    stream->open();
    m.running = true;
    m.thr = std::thread([this, stream] {
        Impl& im = *impl_;
        while (im.running) {
            auto ev = stream->next(100);
            if (!ev) continue;
            {
                std::lock_guard<std::mutex> lk(im.mtx);
                if (im.queue.size() >= MAX_QUEUE) {
                    im.queue.clear();
                    ev = stream->lost();
                }
                im.queue.push_back(std::move(*ev));
            }
            restart();
        }
    });
    // Arrêté avec l'agent, même si onEnd() n'est jamais appelé.
    if (this_agent && !m.hooked) {
        m.hooked = true;
        std::weak_ptr<Impl> w = impl_;
        this_agent->addStopHook([w] { if (auto p = w.lock()) p->stop(); });
    }
}

void PlatformWatchBehaviour::onEnd() { impl_->stop(); }

bool PlatformWatchBehaviour::done() { return impl_->finished; }

void PlatformWatchBehaviour::stopWatching()
{
    impl_->finished = true;
    restart();
}

void PlatformWatchBehaviour::action()
{
    std::string ev;
    {
        std::lock_guard<std::mutex> lk(impl_->mtx);
        if (!impl_->queue.empty()) {
            ev = std::move(impl_->queue.front());
            impl_->queue.pop_front();
        }
    }
    if (ev.empty()) { block(); return; }
    const auto sp = ev.find(' ');
    onPlatformEvent(ev.substr(0, sp), sp == std::string::npos ? "" : ev.substr(sp + 1));
}

// -- AMS, DF --------------------------------------------------------------------

AMSWatchBehaviour::AMSWatchBehaviour(Agent* ag, const std::string& name)
    : PlatformWatchBehaviour(ag, Source::AMS, name) {}

void AMSWatchBehaviour::onPlatformEvent(const std::string& kind, const std::string& fields)
{
    AgentEvent ev;
    ev.kind = kind;
    std::istringstream ss(fields);
    std::string slave;
    ss >> ev.agent.name >> ev.agent.pid >> ev.agent.address >> ev.agent.state >> slave;
    std::getline(ss >> std::ws, ev.reason);
    if (kind == "reset") ev.agent = AgentInfo{};
    if (slave != "-") ev.agent.slave_ip = slave;
    onAgentEvent(ev);
}

DFWatchBehaviour::DFWatchBehaviour(Agent* ag, const std::string& type)
    : PlatformWatchBehaviour(ag, Source::DF, type) {}

void DFWatchBehaviour::onPlatformEvent(const std::string& kind, const std::string& fields)
{
    ServiceEvent ev;
    ev.kind = kind;
    if (kind != "reset") ev.service = parseServiceLine(fields);
    onServiceEvent(ev);
}

} // namespace platform
} // namespace gagent
