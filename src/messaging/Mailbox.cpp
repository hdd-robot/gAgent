/*
 * Mailbox.cpp - Un seul lecteur par file + aiguillage vers les behaviours
 *
 * Voir include/gagent/messaging/Mailbox.hpp pour le modèle.
 */

#include <gagent/messaging/Mailbox.hpp>
#include <gagent/protocols/ConversationId.hpp>
#include <gagent/utils/Logger.hpp>
#include <gagent/utils/CvWait.hpp>

#include <algorithm>
#include <chrono>
#include <unistd.h>

namespace gagent {
namespace messaging {

// -- MessageTemplate ----------------------------------------------------------

bool MessageTemplate::matches(const ACLMessage& msg) const
{
    if (nothing) return false;
    if (no_conversation) {
        if (!msg.getConversationId().empty()) return false;
        if (!in_reply_to.empty() && !msg.getInReplyTo().empty() && msg.getInReplyTo() != in_reply_to)
            return false;
    }
    if (!conversation_id.empty() && msg.getConversationId() != conversation_id)
        return false;
    if (!conversation_root.empty() && msg.getConversationId() != conversation_root &&
        !protocols::isBelowConversation(msg.getConversationId(), conversation_root))
        return false;
    if (!protocol.empty() && msg.getProtocol() != protocol)
        return false;
    if (!sender.empty() && msg.getSender().name != sender)
        return false;
    if (!performatives.empty() &&
        std::find(performatives.begin(), performatives.end(),
                  msg.getPerformative()) == performatives.end())
        return false;
    return true;
}

int MessageTemplate::tier() const
{
    if (!conversation_id.empty())   return 1;
    if (no_conversation)            return 1;
    if (!protocol.empty())          return 2;
    if (!conversation_root.empty()) return 3;
    return 4;
}

bool MessageTemplate::operator==(const MessageTemplate& o) const
{
    return conversation_id == o.conversation_id && protocol == o.protocol
        && performatives == o.performatives && sender == o.sender
        && conversation_root == o.conversation_root && nothing == o.nothing
        && no_conversation == o.no_conversation && in_reply_to == o.in_reply_to;
}

MessageTemplate MessageTemplate::conversation(std::string conv_id)
{
    MessageTemplate t;
    t.nothing         = conv_id.empty();
    t.conversation_id = std::move(conv_id);
    return t;
}

MessageTemplate MessageTemplate::conversationReplies(
    std::string conv_id, const std::vector<ACLMessage::Performative>& openers)
{
    using P = ACLMessage::Performative;
    MessageTemplate t;
    t.nothing         = conv_id.empty();
    t.conversation_id = std::move(conv_id);
    for (int i = 0; i <= static_cast<int>(P::UNKNOWN); ++i) {
        const P p = static_cast<P>(i);
        if (p == P::CANCEL || std::find(openers.begin(), openers.end(), p) != openers.end())
            continue;
        t.performatives.push_back(p);
    }
    return t;
}

MessageTemplate MessageTemplate::conversationTree(std::string root)
{
    MessageTemplate t;
    t.conversation_root = std::move(root);
    return t;
}

MessageTemplate MessageTemplate::withoutConversation(
    std::string sender, std::string in_reply_to, std::vector<ACLMessage::Performative> perfs)
{
    MessageTemplate t;
    t.nothing         = sender.empty();
    t.no_conversation = true;
    t.sender          = std::move(sender);
    t.in_reply_to     = std::move(in_reply_to);
    t.performatives   = std::move(perfs);
    return t;
}

MessageTemplate MessageTemplate::forProtocol(std::string proto,
                                             std::vector<ACLMessage::Performative> perfs)
{
    MessageTemplate t;
    t.protocol      = std::move(proto);
    t.performatives = std::move(perfs);
    return t;
}

MessageTemplate MessageTemplate::forPerformatives(std::vector<ACLMessage::Performative> perfs)
{
    MessageTemplate t;
    t.performatives = std::move(perfs);
    return t;
}

// -- Mailbox ------------------------------------------------------------------

namespace {

void log_unclaimed(const std::string& mailbox, const ACLMessage& msg)
{
    LOG_JSON_WARNING("acl_unclaimed",
        {"to",       mailbox},
        {"from",     msg.getSender().name},
        {"perf",     ACLMessage::performativeToString(msg.getPerformative())},
        {"conv",     msg.getConversationId()},
        LogField::ifSet("msg", msg.getMessageId()),
        {"protocol", msg.getProtocol()}
    );
}

void call_all(const std::vector<Mailbox::Waker>& ws)
{
    for (auto& w : ws) if (w) w();
}

} // namespace

Mailbox::Mailbox(std::shared_ptr<ITransport> transport, std::string name)
    : transport_(std::move(transport))
    , name_(std::move(name))
{}

Mailbox::~Mailbox()
{
    stop();
}

void Mailbox::start()
{
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (started_) return;
        started_ = true;
    }
    if (!transport_) return;

    // Le rappel tient la boîte par weak_ptr : il peut survivre à la boîte
    // dans le transport le temps d'un unbindPush().
    std::weak_ptr<Mailbox> weak = weak_from_this();
    bool pushed = transport_->bindPush(name_, [weak](ACLMessage m) {
        if (auto mb = weak.lock()) mb->push(std::move(m));
    });

    std::lock_guard<std::mutex> lk(mtx_);
    push_mode_ = pushed;
    if (!pushed) {
        // Transport sans livraison poussée : un thread propre à la boîte est
        // le seul à appeler transport.receive(name_).
        transport_->bind(name_);
        receiver_pid_ = ::getpid();
        receiver_ = std::make_unique<std::thread>(&Mailbox::receiver_loop, this);
    }
}

void Mailbox::receiver_loop()
{
    for (;;) {
        {
            std::lock_guard<std::mutex> lk(mtx_);
            if (stopping_) return;
        }
        auto m = transport_->receive(name_, 100);
        if (m) push(std::move(*m));
    }
}

void Mailbox::stop()
{
    std::unique_ptr<std::thread> th;
    bool unbind = false;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (stopping_) return;
        stopping_ = true;
        unbind    = push_mode_;
        if (receiver_ && receiver_pid_ == ::getpid()) th = std::move(receiver_);
        else receiver_.release();   // hérité d'un fork : rien à joindre
        cv_.notify_all();
    }
    if (unbind && transport_) transport_->unbindPush(name_);
    if (th && th->joinable()) th->join();
}

Mailbox::InboxId Mailbox::route_locked(const ACLMessage& msg) const
{
    for (int tier = 1; tier <= 4; ++tier) {
        const Rule* best = nullptr;
        for (const auto& r : rules_) {
            if (r.tpl.tier() != tier || !r.tpl.matches(msg)) continue;
            // Conversations mères : la plus proche ; sinon, la première règle.
            if (!best || (tier == 3 && r.tpl.conversation_root.size() > best->tpl.conversation_root.size()))
                best = &r;
        }
        if (best) return best->inbox;
    }
    return UNCLAIMED;
}

std::vector<Mailbox::Waker> Mailbox::wakers_for_locked(InboxId routed) const
{
    std::vector<Waker> ws;
    if (routed != UNCLAIMED) {
        auto it = wakers_.find(routed);
        if (it != wakers_.end() && it->second) ws.push_back(it->second);
    } else {
        for (InboxId id : unclaimed_listeners_) {
            auto it = wakers_.find(id);
            if (it != wakers_.end() && it->second) ws.push_back(it->second);
        }
    }
    return ws;
}

void Mailbox::push(ACLMessage msg)
{
    std::vector<Waker> ws;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        InboxId routed = route_locked(msg);
        if (routed == UNCLAIMED) { log_unclaimed(name_, msg); ++unclaimed_; }
        ws = wakers_for_locked(routed);
        pending_.push_back(Item{std::move(msg), routed});
        trim_locked();
        cv_.notify_all();
    }
    call_all(ws);   // hors verrou
    report_dropped();
}

void Mailbox::setUnclaimedLimit(std::size_t limit)
{
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (limit == 0) {
            LOG_JSON_WARNING("mailbox_limit_invalid", {"mailbox", name_}, {"kept", limit_});
            return;
        }
        limit_ = limit;
        trim_locked();
    }
    report_dropped();
}

std::size_t Mailbox::unclaimedLimit() const
{
    std::lock_guard<std::mutex> lk(mtx_);
    return limit_;
}

std::size_t Mailbox::dropped() const
{
    std::lock_guard<std::mutex> lk(mtx_);
    return dropped_;
}

void Mailbox::trim_locked()
{
    // File par défaut pleine : le plus ancien message non réclamé est jeté.
    for (auto it = pending_.begin(); unclaimed_ > limit_ && it != pending_.end();) {
        if (it->route != UNCLAIMED) { ++it; continue; }
        LOG_JSON_WARNING("acl_drop",
            {"to",     name_},
            {"from",   it->msg.getSender().name},
            {"perf",   ACLMessage::performativeToString(it->msg.getPerformative())},
            {"conv",   it->msg.getConversationId()},
            LogField::ifSet("msg", it->msg.getMessageId()),
            {"reason", "unclaimed-limit"},
            {"limit",  limit_}
        );
        if (on_drop_) dropped_now_.push_back(std::move(it->msg));
        it = pending_.erase(it);
        --unclaimed_;
        ++dropped_;
    }
}

void Mailbox::setDropHandler(DropHandler handler)
{
    std::lock_guard<std::mutex> lk(mtx_);
    on_drop_ = std::move(handler);
}

void Mailbox::report_dropped()
{
    std::vector<ACLMessage> gone;
    DropHandler             handler;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (dropped_now_.empty()) return;
        gone.swap(dropped_now_);
        handler = on_drop_;
    }
    if (!handler) return;
    for (const auto& m : gone) handler(m);
}

void Mailbox::reroute_locked(Item& item, std::vector<Waker>& ws)
{
    const InboxId now = route_locked(item.msg);
    if (now == item.route) return;
    if (item.route == UNCLAIMED) --unclaimed_;
    if (now == UNCLAIMED) { log_unclaimed(name_, item.msg); ++unclaimed_; }
    item.route = now;
    auto w = wakers_for_locked(now);
    ws.insert(ws.end(), w.begin(), w.end());
}

Mailbox::InboxId Mailbox::openInbox(Waker waker)
{
    std::lock_guard<std::mutex> lk(mtx_);
    InboxId id = next_id_++;
    wakers_[id] = std::move(waker);
    return id;
}

void Mailbox::addRule(InboxId id, MessageTemplate tpl)
{
    std::vector<Waker> ws;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        rules_.push_back(Rule{id, std::move(tpl)});
        // Des messages déjà en attente peuvent désormais revenir à cette
        // Inbox : seuls ceux que la nouvelle règle accepte changent de route.
        const MessageTemplate& added = rules_.back().tpl;
        for (auto& item : pending_)
            if (item.route != id && added.matches(item.msg)) reroute_locked(item, ws);
        cv_.notify_all();
    }
    call_all(ws);
}

void Mailbox::removeRule(InboxId id, const MessageTemplate& tpl)
{
    std::vector<Waker> ws;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        auto it = std::find_if(rules_.begin(), rules_.end(), [&](const Rule& r) {
            return r.inbox == id && r.tpl == tpl;
        });
        if (it == rules_.end()) return;
        const MessageTemplate removed = std::move(it->tpl);
        rules_.erase(it);

        // Messages qui reviennent à quelqu'un d'autre après le retrait :
        // parmi ceux de cette Inbox que la règle acceptait.
        for (auto& item : pending_)
            if (item.route == id && removed.matches(item.msg)) reroute_locked(item, ws);
        trim_locked();
        cv_.notify_all();
    }
    call_all(ws);
    report_dropped();
}

void Mailbox::listenUnclaimed(InboxId id, bool on)
{
    std::vector<Waker> ws;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        auto it = std::find(unclaimed_listeners_.begin(), unclaimed_listeners_.end(), id);
        if (on && it == unclaimed_listeners_.end()) {
            unclaimed_listeners_.push_back(id);
            if (unclaimed_ > 0) ws = wakers_for_locked(UNCLAIMED);
        } else if (!on && it != unclaimed_listeners_.end()) {
            unclaimed_listeners_.erase(it);
        }
    }
    call_all(ws);
}

void Mailbox::closeInbox(InboxId id)
{
    std::vector<Waker> ws;
    {
        std::lock_guard<std::mutex> lk(mtx_);

        rules_.erase(std::remove_if(rules_.begin(), rules_.end(),
                         [id](const Rule& r) { return r.inbox == id; }),
                     rules_.end());
        wakers_.erase(id);
        unclaimed_listeners_.erase(
            std::remove(unclaimed_listeners_.begin(), unclaimed_listeners_.end(), id),
            unclaimed_listeners_.end());

        // Réaiguillage de ses messages : ceux qui ne trouvent plus preneur
        // rejoignent la file par défaut - on le trace.
        for (auto& item : pending_)
            if (item.route == id) reroute_locked(item, ws);
        trim_locked();
        cv_.notify_all();
    }
    call_all(ws);
    report_dropped();
}

std::optional<ACLMessage> Mailbox::take_locked(InboxId id, const MessageTemplate* filter)
{
    // La route de chaque message est tenue à jour par push() et par les
    // changements de règles : rien n'est recalculé ici.
    for (auto it = pending_.begin(); it != pending_.end(); ++it) {
        if (it->route != id) continue;
        if (filter && !filter->matches(it->msg)) continue;
        ACLMessage msg = std::move(it->msg);
        pending_.erase(it);
        if (id == UNCLAIMED) --unclaimed_;
        return msg;
    }
    return std::nullopt;
}

std::optional<ACLMessage> Mailbox::tryTake(InboxId id, const MessageTemplate* filter)
{
    std::lock_guard<std::mutex> lk(mtx_);
    return take_locked(id, filter);
}

std::optional<ACLMessage> Mailbox::take(InboxId id, int timeout_ms,
                                        const MessageTemplate* filter)
{
    std::unique_lock<std::mutex> lk(mtx_);
    const auto deadline = std::chrono::steady_clock::now()
                        + std::chrono::milliseconds(std::max(0, timeout_ms));
    std::optional<ACLMessage> got;
    detail::cvWaitUntil(cv_, lk, deadline, [&] {
        got = take_locked(id, filter);
        return got.has_value();
    });
    return got;
}

std::size_t Mailbox::pending(InboxId id) const
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (id == UNCLAIMED) return unclaimed_;
    std::size_t n = 0;
    for (const auto& item : pending_)
        if (item.route == id) ++n;
    return n;
}

std::size_t Mailbox::pendingTotal() const
{
    std::lock_guard<std::mutex> lk(mtx_);
    return pending_.size();
}

// -- Inbox --------------------------------------------------------------------

Inbox::Inbox(std::shared_ptr<Mailbox> mb, Mailbox::Waker waker)
    : mb_(std::move(mb))
{
    if (mb_) id_ = mb_->openInbox(std::move(waker));
}

Inbox::Inbox(Inbox&& o) noexcept
    : mb_(std::move(o.mb_)), id_(o.id_)
{
    o.id_ = Mailbox::UNCLAIMED;
}

Inbox& Inbox::operator=(Inbox&& o) noexcept
{
    if (this != &o) {
        close();
        mb_   = std::move(o.mb_);
        id_   = o.id_;
        o.id_ = Mailbox::UNCLAIMED;
    }
    return *this;
}

void Inbox::close()
{
    if (mb_) mb_->closeInbox(id_);
    mb_.reset();
    id_ = Mailbox::UNCLAIMED;
}

} // namespace messaging
} // namespace gagent
