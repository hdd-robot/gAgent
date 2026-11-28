/*
 * SimTransport.cpp - voir include/gagent/messaging/SimTransport.hpp
 */

#include <gagent/messaging/SimTransport.hpp>
#include <gagent/utils/Logger.hpp>

#include <stdexcept>

namespace gagent {
namespace messaging {

namespace {

std::string perf(const ACLMessage& m)
{
    return ACLMessage::performativeToString(m.getPerformative());
}

// Perte : un tirage de 64 bits, toujours consommé ; vrai avec probabilité p.
bool lost(random::Rng& rng, double p)
{
    const std::uint64_t r = rng.next() >> 11;           // 53 bits
    if (!(p > 0.0)) return false;
    if (p >= 1.0)   return true;
    return r < static_cast<std::uint64_t>(p * 0x1.0p53);
}

} // namespace

SimTransport::SimTransport(IEventScheduler& sched, std::uint64_t seed, LinkModel def)
    : sched_(sched), seed_(seed), default_(std::move(def))
{}

void SimTransport::setLink(const std::string& from, const std::string& to, LinkModel m)
{
    if (m.loss < 0.0 || m.loss > 1.0)
        throw std::invalid_argument("SimTransport::setLink : perte hors de [0, 1]");
    models_[{from, to}] = std::move(m);
}

SimTransport::Link& SimTransport::link(const std::string& from, const std::string& to)
{
    auto key = std::make_pair(from, to);
    auto it  = links_.find(key);
    if (it == links_.end())
        it = links_.emplace(key, Link{random::Rng::derive(seed_, from + "->" + to), {}}).first;
    return it->second;
}

const LinkModel& SimTransport::model(const std::string& from, const std::string& to) const
{
    auto it = models_.find({from, to});
    return it != models_.end() ? it->second : default_;
}

bool SimTransport::bindPush(const std::string& name, Delivery d)
{
    endpoints_[name] = std::move(d);
    return true;
}

bool SimTransport::send(const std::string& to, const ACLMessage& msg)
{
    const std::string from = msg.getSender().name.empty() ? "?" : msg.getSender().name;
    ++stats_.sent;
    LOG_JSON("acl_send",
        {"from",    from},
        {"to",      to},
        {"perf",    perf(msg)},
        {"conv",    msg.getConversationId()},
        {"content", msg.getContent().substr(0, 120)}
    );

    Link&            L = link(from, to);
    const LinkModel& M = model(from, to);
    const bool       drop  = lost(L.rng, M.loss);       // toujours tiré
    const auto       delay = M.delay.sample(L.rng);     // toujours tiré

    if (drop) {
        ++stats_.dropped;
        LOG_JSON("acl_drop",
            {"from",   from},
            {"to",     to},
            {"perf",   perf(msg)},
            {"conv",   msg.getConversationId()},
            {"reason", "sim_loss"}
        );
        return true;   // pour l'émetteur, l'envoi a eu lieu
    }

    time::TimePoint at = sched_.now() + delay;
    if (M.fifo && at < L.last_delivery) at = L.last_delivery;
    L.last_delivery = at;

    sched_.schedule(at, [this, to, msg] { deliver(to, msg); });
    return true;
}

void SimTransport::deliver(const std::string& to, const ACLMessage& msg)
{
    auto it = endpoints_.find(to);
    if (it == endpoints_.end()) {
        ++stats_.dropped;
        LOG_JSON("acl_drop",
            {"from",   msg.getSender().name},
            {"to",     to},
            {"perf",   perf(msg)},
            {"conv",   msg.getConversationId()},
            {"reason", "no_such_agent"}
        );
        return;
    }
    ++stats_.delivered;
    LOG_JSON("acl_recv",
        {"to",      to},
        {"from",    msg.getSender().name},
        {"perf",    perf(msg)},
        {"conv",    msg.getConversationId()},
        {"content", msg.getContent().substr(0, 120)}
    );
    Delivery d = it->second;   // copie : le rappel peut modifier endpoints_
    d(msg);
}

} // namespace messaging
} // namespace gagent
