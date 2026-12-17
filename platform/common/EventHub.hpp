/*
 * EventHub.hpp - Diffusion des événements de l'AMS et du DF à leurs abonnés
 *
 * Un abonné est une connexion gardée ouverte : après "OK", une ligne "EVENT
 * ..." par événement, et "PING" toutes les 5 s sans événement (chaque côté
 * s'aperçoit ainsi que l'autre a disparu).
 *
 * add() et publish() sont appelés sous le verrou du registre concerné : l'état
 * initial et les événements se suivent sans trou ni doublon.
 */

#ifndef GAGENT_PLATFORM_EVENTHUB_HPP_
#define GAGENT_PLATFORM_EVENTHUB_HPP_

#include <gagent/utils/CvWait.hpp>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include <sys/socket.h>
#include <sys/time.h>

namespace gagent {
namespace platform {

class EventHub {
public:
    struct Subscriber {
        std::string             topic;      // "*" : tout
        std::mutex              m;
        std::condition_variable cv;
        std::deque<std::string> queue;
        bool                    overflow = false;
    };

    /** Nouvel abonné ; <first> : lignes envoyées avant tout événement. */
    std::shared_ptr<Subscriber> add(std::string topic, std::deque<std::string> first)
    {
        auto s = std::make_shared<Subscriber>();
        s->topic = std::move(topic);
        s->queue = std::move(first);
        std::lock_guard<std::mutex> lk(m_);
        subscribers_.push_back(s);
        return s;
    }

    void publish(const std::string& topic, const std::string& line)
    {
        std::lock_guard<std::mutex> lk(m_);
        for (auto& s : subscribers_) {
            if (s->topic != "*" && s->topic != topic) continue;
            std::lock_guard<std::mutex> ls(s->m);
            // Abonné qui ne lit plus : coupé, il se réabonnera.
            if (s->queue.size() >= MAX_QUEUE) s->overflow = true;
            else                              s->queue.push_back(line);
            s->cv.notify_one();
        }
    }

    /** Envoie les événements sur <fd> jusqu'à la perte de l'abonné. */
    void serve(int fd, const std::shared_ptr<Subscriber>& s)
    {
        struct timeval tv { 5, 0 };
        ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        for (bool alive = true; alive; ) {
            std::string out;
            {
                std::unique_lock<std::mutex> lk(s->m);
                gagent::detail::cvWaitFor(s->cv, lk, std::chrono::seconds(5),
                               [&] { return s->overflow || !s->queue.empty(); });
                if (s->overflow) break;
                for (auto& l : s->queue) out += l + "\n";
                s->queue.clear();
            }
            if (out.empty()) out = "PING\n";
            for (std::size_t sent = 0; sent < out.size(); ) {
                const ssize_t n = ::send(fd, out.data() + sent, out.size() - sent, MSG_NOSIGNAL);
                if (n <= 0) { alive = false; break; }
                sent += static_cast<std::size_t>(n);
            }
        }
        std::lock_guard<std::mutex> lk(m_);
        subscribers_.erase(std::remove(subscribers_.begin(), subscribers_.end(), s),
                           subscribers_.end());
    }

private:
    static constexpr std::size_t MAX_QUEUE = 10000;
    std::mutex                               m_;
    std::vector<std::shared_ptr<Subscriber>> subscribers_;
};

} // namespace platform
} // namespace gagent

#endif
