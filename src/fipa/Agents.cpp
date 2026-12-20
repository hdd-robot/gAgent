#include <gagent/fipa/Agents.hpp>
#include <gagent/protocols/ConversationId.hpp>
#include <gagent/protocols/LanguageCheck.hpp>
#include <gagent/protocols/Reply.hpp>
#include <gagent/protocols/Request.hpp>
#include <gagent/utils/Logger.hpp>

#include <algorithm>
#include <map>
#include <utility>

namespace gagent {
namespace fipa {

using Kind = sl::Node::Kind;
using Performative = ACLMessage::Performative;

namespace {

/** Vrai si un nom d'agent tient dans un mot du protocole texte. */
bool plainName(const std::string& name)
{
    if (name.empty() || name == "-" || name == "*") return false;
    for (unsigned char c : name)
        if (c <= ' ' || c == 0x7f) return false;
    return true;
}

/** Ramène le nom d'un agent à son nom court ; faux s'il est d'une autre plateforme. */
bool ours(AgentIdentifier& aid, const std::string& platform)
{
    const std::string other = platformOf(aid.name);
    if (!other.empty() && other != platform) return false;
    aid.name = localName(aid.name);
    return true;
}

/**
 * Le nom de l'expéditeur pour un contrôle d'accès : son nom court s'il est de
 * cette plateforme (ou sans plateforme), son nom entier sinon - bob@autre
 * n'est pas bob.
 */
std::string senderName(const ACLMessage& msg, const std::string& platform)
{
    const std::string& name = msg.getSender().name;
    const std::string other = platformOf(name);
    return other.empty() || other == platform ? localName(name) : name;
}

bool allowed(const std::string& sender, const std::string& about, const std::vector<std::string>& privileged)
{
    return sender == about ||
           std::find(privileged.begin(), privileged.end(), sender) != privileged.end();
}

/** Réponse à `req`, en SL, dans l'ontologie de la norme. */
ACLMessage replyTo(const ACLMessage& req, Performative p, const std::string& me, std::string content)
{
    ACLMessage r = req.createReply(p);
    r.setSender(AgentIdentifier{me});
    r.setLanguage(sl::FIPA_SL);
    r.setOntology(ONTOLOGY);
    r.setContent(std::move(content));
    return r;
}

ACLMessage errorReply(const ACLMessage& req, const std::string& me, const sl::Node* subject, const Error& e)
{
    const Performative p = e.kind == Error::Kind::Refuse  ? Performative::REFUSE
                         : e.kind == Error::Kind::Failure ? Performative::FAILURE
                         : Performative::NOT_UNDERSTOOD;
    LOG_JSON("fipa_error", {"agent", me}, {"from", req.getSender().name}, {"reason", e.toString()});
    return replyTo(req, p, me, errorContent(subject, e));
}

/** Une ontologie nommée doit être celle de la norme. */
bool wrongOntology(const ACLMessage& msg)
{
    return !msg.getOntology().empty() && msg.getOntology() != ONTOLOGY;
}

/** Nombre de résultats rendus : max-results absent, un seul ; négatif, tous. */
std::size_t limitOf(const SearchConstraints& c, std::size_t found)
{
    const long long wanted = c.max_results ? *c.max_results : 1;
    if (wanted < 0 || static_cast<unsigned long long>(wanted) > found) return found;
    return static_cast<std::size_t>(wanted);
}

/** Vérifie le nombre d'arguments d'une fonction ; `names` les nomme dans l'ordre. */
bool checkArguments(const Request& r, std::initializer_list<const char*> names, Error& why)
{
    if (r.arguments.size() > names.size()) {
        why = Error::refuse("unexpected-argument-count");
        return false;
    }
    if (r.arguments.size() < names.size()) {
        why = Error::refuse("missing-argument", {*(names.begin() + r.arguments.size())});
        return false;
    }
    return true;
}

/** Répond aux actes que personne ne réclame : unsupported-act, ou unexpected-act pour CANCEL. */
class StrayMessages : public Behaviour {
public:
    StrayMessages(Agent* ag, std::string me) : Behaviour(ag), me_(std::move(me)) { listen(me_); }

    void action() override {
        while (auto m = receiveUnclaimed()) {
            switch (m->getPerformative()) {
            case Performative::INFORM:   case Performative::AGREE:  case Performative::REFUSE:
            case Performative::FAILURE:  case Performative::NOT_UNDERSTOOD:
            case Performative::CONFIRM:  case Performative::DISCONFIRM:
                continue;   // des réponses : y répondre ferait une boucle
            default: break;
            }
            if (m->getSender().name.empty()) continue;
            const std::string act = ACLMessage::performativeToString(m->getPerformative());
            const Error e = Error::notUnderstood(
                m->getPerformative() == Performative::CANCEL ? "unexpected-act" : "unsupported-act", act);
            protocols::sendReply(this_agent, *m, errorReply(*m, me_, nullptr, e));
        }
        block();
    }
    bool done() override { return false; }

private:
    std::string me_;
};

// -- DF ------------------------------------------------------------------------------

/** Une demande au DF, vérifiée. */
struct DfCall {
    Request            request;
    DfAgentDescription description;
    SearchConstraints  constraints;
};

/** Lit et vérifie une action du DF. */
bool readDfCall(const std::string& content, const std::string& platform, DfCall& call, Error& why,
                bool search_only = false)
{
    auto r = readRequest(content, &why);
    if (!r) return false;
    call.request = std::move(*r);
    const std::string& f = call.request.function;
    const bool search = f == "search";
    if (!search && (search_only || (f != "register" && f != "deregister" && f != "modify"))) {
        why = Error::refuse("unsupported-function", {f});
        return false;
    }
    if (search ? !checkArguments(call.request, {"df-agent-description", "search-constraints"}, why)
               : !checkArguments(call.request, {"df-agent-description"}, why)) return false;
    if (!read(call.request.arguments[0], call.description, &why)) return false;
    if (!ours(call.description.name, platform)) {
        why = Error::refuse("unrecognised-parameter-value", {"df-agent-description", "name"});
        return false;
    }
    if (search) return read(call.request.arguments[1], call.constraints, &why);

    const DfAgentDescription& d = call.description;
    if (d.name.name.empty()) {
        why = Error::refuse("missing-parameter", {"df-agent-description", "name"});
        return false;
    }
    if (!plainName(d.name.name)) {
        why = Error::refuse("unrecognised-parameter-value", {"df-agent-description", "name"});
        return false;
    }
    for (const auto& s : d.services)
        for (const auto& p : s.properties)
            if (p.name.empty() || p.name.compare(0, std::string(RESERVED_PREFIX).size(), RESERVED_PREFIX) == 0) {
                why = Error::refuse("unrecognised-parameter-value", {"property", "name"});
                return false;
            }
    if (f != "deregister" && !d.lease_time.empty() && *leaseDeadlineMs(d.lease_time) <= wallNowMs()) {
        why = Error::refuse("unrecognised-parameter-value", {"df-agent-description", "lease-time"});
        return false;
    }
    return true;
}

struct DfShared {
    std::shared_ptr<DfDirectory> directory;
    DfAgent::Options             options;

    /** La description telle que df l'écrit : l'agent sous son nom global. */
    sl::Node shown(DfAgentDescription d) const {
        d.name.name = globalName(d.name.name, options.platform);
        return toSl(d);
    }

    Behaviour*                   subscriptions = nullptr;
    bool                         changed = false;   // l'annuaire vient d'être écrit par df

    void touch() {
        changed = true;
        if (subscriptions) subscriptions->restart();
    }
};

class DfRequests : public protocols::RequestParticipant {
public:
    DfRequests(Agent* ag, std::shared_ptr<DfShared> shared)
        : RequestParticipant(ag, shared->options.name, 0), s_(std::move(shared)) {}

    ACLMessage handleRequest(const ACLMessage& req) override {
        if (wrongOntology(req))
            return errorReply(req, my_name_, nullptr, Error::notUnderstood("unsupported-value", "ontology"));
        DfCall call;
        Error why;
        if (!readDfCall(req.getContent(), s_->options.platform, call, why))
            return errorReply(req, my_name_, call.request.function.empty() ? nullptr : &call.request.action, why);
        const sl::Node& act = call.request.action;
        // Seuls l'agent lui-même et la plateforme retirent ou changent une
        // inscription ; n'importe qui peut en ajouter une. Pour un agent
        // qui n'est pas inscrit, la réponse reste not-registered.
        const std::string& fn = call.request.function;
        if ((fn == "deregister" || fn == "modify") &&
            !allowed(senderName(req, s_->options.platform), call.description.name.name, s_->options.privileged)) {
            const auto before = s_->directory->rows();
            if (before) {
                const auto known = fromRows(*before);
                const auto it = known.find(call.description.name.name);
                if (it != known.end() && it->second.registered)
                    return errorReply(req, my_name_, &act, Error::refuse("unauthorised"));
            }
        }
        if (s_->options.agree)
            protocols::sendReply(this_agent, req,
                replyTo(req, Performative::AGREE, my_name_, agreeContent(act)));

        auto rows = s_->directory->rows();
        if (!rows)
            return errorReply(req, my_name_, &act, Error::failure("internal-error", {"annuaire injoignable"}));
        auto entries = fromRows(*rows);
        const std::string& f = call.request.function;

        if (f == "search") {
            std::vector<sl::Node> found;
            for (const auto& [name, e] : entries)
                if (matches(call.description, e.description)) found.push_back(s_->shown(e.description));
            found.resize(limitOf(call.constraints, found.size()));
            return replyTo(req, Performative::INFORM, my_name_,
                           resultContent(act, sl::sequence(std::move(found))));
        }

        DfAgentDescription& d = call.description;
        const auto it = entries.find(d.name.name);
        const bool registered = it != entries.end() && it->second.registered;
        if (f == "register" && registered)
            return errorReply(req, my_name_, &act, Error::failure("already-registered"));
        if (f != "register" && !registered)
            return errorReply(req, my_name_, &act, Error::failure("not-registered"));

        bool ok = true;
        if (registered)
            for (const auto& r : it->second.own_rows)
                s_->directory->remove(r.agentName, r.type, r.serviceName);
        if (f != "deregister") {
            std::int64_t ttl = 0;
            if (!d.lease_time.empty()) {
                const std::int64_t deadline = *leaseDeadlineMs(d.lease_time);
                ttl = std::max<std::int64_t>(1, deadline - wallNowMs());
                d.lease_time = leaseAt(deadline);   // gardée en date absolue
            }
            for (const auto& r : toRows(d)) ok = s_->directory->put(r, ttl) && ok;
        }
        s_->touch();
        LOG_JSON("fipa_df", {"agent", my_name_}, {"function", f}, {"about", d.name.name},
                 {"from", req.getSender().name}, {"ok", ok ? "true" : "false"});
        if (!ok)
            return errorReply(req, my_name_, &act,
                              Error::failure("internal-error", {"écriture refusée par l'annuaire"}));
        return replyTo(req, Performative::INFORM, my_name_, doneContent(act));
    }

private:
    std::shared_ptr<DfShared> s_;
};

/** Abonnés du DF : prévenus quand un agent qui correspond arrive, change ou part. */
class DfSubscriptions : public Behaviour {
public:
    DfSubscriptions(Agent* ag, std::shared_ptr<DfShared> shared)
        : Behaviour(ag), s_(std::move(shared)), me_(s_->options.name)
    {
        listen(me_);
        s_->subscriptions = this;
    }

    void onStart() override { ensureClaimed(); }

    void action() override {
        ensureClaimed();
        while (auto m = receive()) {
            if (m->getPerformative() == Performative::SUBSCRIBE)   onSubscribe(*m);
            else if (m->getPerformative() == Performative::CANCEL) onCancel(*m);
        }
        if (subs_.empty()) { s_->changed = false; block(); return; }
        const auto t = now();
        if (s_->changed || t >= next_) {
            s_->changed = false;
            publish();
            next_ = t + std::chrono::milliseconds(std::max(1, s_->options.poll_ms));
        }
        blockUntil(next_);
    }
    bool done() override { return false; }

private:
    struct Subscription {
        std::string        subscriber, conversation;
        sl::Node           expression;   // (iota ?x (result (action ...) ?x))
        DfAgentDescription model;
        std::map<std::string, std::string> last;   // agent -> description imprimée
        std::vector<std::string> notify;           // à qui écrire : l'abonné, ou son :reply-to
    };

    void ensureClaimed() {
        if (claimed_) return;
        claimed_ = true;
        claim(messaging::MessageTemplate::forProtocol(
            "fipa-subscribe", {Performative::SUBSCRIBE, Performative::CANCEL}));
        claim(messaging::MessageTemplate::forPerformatives({Performative::SUBSCRIBE}));
    }

    /** Réponse à `to` : aux agents de son :reply-to, sinon à son expéditeur. */
    void send(const ACLMessage& m, const ACLMessage& to) { protocols::sendReply(this_agent, to, m); }

    void onSubscribe(const ACLMessage& msg) {
        const std::string sender = msg.getSender().name;
        if (protocols::answeredNotUnderstood(this_agent, me_, msg)) return;
        if (wrongOntology(msg)) {
            send(errorReply(msg, me_, nullptr, Error::notUnderstood("unsupported-value", "ontology")), msg);
            return;
        }
        // ((iota ?x (result (action df (search modèle contraintes)) ?x)))
        auto e = sl::single(msg.getContent());
        if (!e || e->kind != Kind::Iota || e->children.size() != 2 ||
            e->children[0].kind != Kind::Variable || e->children[1].kind != Kind::Result ||
            e->children[1].children.size() != 2 || e->children[1].children[1] != e->children[0]) {
            send(errorReply(msg, me_, nullptr, Error::notUnderstood("unrecognised-value", "content")), msg);
            return;
        }
        const sl::Node& act = e->children[1].children[0];
        DfCall call;
        Error why;
        if (!readDfCall(sl::print(std::vector<sl::Node>{act}), s_->options.platform, call, why, true)) {
            send(errorReply(msg, me_, &act, why), msg);
            return;
        }
        const std::string conv = msg.getConversationId();
        if (conv.empty()) {
            send(errorReply(msg, me_, &act, Error::notUnderstood("unrecognised-value", "conversation-id")), msg);
            return;
        }
        // Un agent relancé se réabonne sans avoir annulé : ses abonnements
        // d'une vie précédente sont retirés, et celui qu'il répète remplacé.
        const std::string origin = protocols::conversationOrigin(conv);
        drop([&](const Subscription& s) {
            return s.subscriber == sender &&
                   (s.conversation == conv || protocols::conversationOrigin(s.conversation) != origin);
        });
        ACLMessage agree = replyTo(msg, Performative::AGREE, me_,
                                   sl::print(std::vector<sl::Node>{*e, sl::truth(true)}));
        agree.setProtocol("fipa-subscribe");
        send(agree, msg);
        claim(messaging::MessageTemplate::conversation(conv));
        subs_.push_back(Subscription{sender, conv, *e, call.description, {}, protocols::replyNames(msg)});
        if (auto rows = s_->directory->rows()) notify(subs_.back(), fromRows(*rows));
    }

    void onCancel(const ACLMessage& msg) {
        const std::string sender = msg.getSender().name, conv = msg.getConversationId();
        const std::size_t before = subs_.size();
        drop([&](const Subscription& s) {
            return s.subscriber == sender && (conv.empty() || s.conversation == conv);
        });
        if (before == subs_.size()) return;
        ACLMessage done = replyTo(msg, Performative::INFORM, me_, doneContent(
            sl::action(sl::agent(AgentIdentifier(sender)), sl::function("cancel"))));
        done.setProtocol("fipa-subscribe");
        send(done, msg);
    }

    template <class Pred>
    void drop(Pred gone) {
        for (auto it = subs_.begin(); it != subs_.end(); ) {
            if (!gone(*it)) { ++it; continue; }
            unclaim(messaging::MessageTemplate::conversation(it->conversation));
            it = subs_.erase(it);
        }
    }

    /**
     * Retire les abonnements des agents que le registre ne connaît plus :
     * morts, ou partis sans CANCEL. Sans registre, ou s'il ne répond pas,
     * personne n'est retiré.
     */
    void prune() {
        if (!s_->options.registry) return;
        const auto agents = s_->options.registry->list();
        if (!agents) return;
        const std::size_t before = subs_.size();
        drop([&](const Subscription& s) {
            // Le registre connaît les noms courts : bob@plateforme y est bob.
            // Un abonné d'une autre plateforme n'y est pas ; il est gardé.
            const std::string other = platformOf(s.subscriber);
            if (!other.empty() && other != s_->options.platform) return false;
            const std::string local = localName(s.subscriber);
            return std::none_of(agents->begin(), agents->end(),
                [&](const platform::AgentInfo& a) { return a.name == local; });
        });
        if (before != subs_.size())
            LOG_JSON("fipa_df", {"agent", me_}, {"function", "unsubscribe-dead"},
                     {"count", std::to_string(before - subs_.size())});
    }

    void publish() {
        prune();
        auto rows = s_->directory->rows();
        if (!rows) return;   // annuaire muet : personne n'est annoncé parti
        const auto entries = fromRows(*rows);
        for (auto& s : subs_) notify(s, entries);
    }

    /** Envoie à l'abonné ce qui a changé depuis sa dernière notification. */
    void notify(Subscription& s, const std::map<std::string, DfEntry>& entries) {
        std::map<std::string, std::string> current;
        std::vector<sl::Node> news;
        for (const auto& [name, e] : entries) {
            if (!matches(s.model, e.description)) continue;
            sl::Node node = s_->shown(e.description);
            std::string text = sl::print(node);
            auto old = s.last.find(name);
            if (old == s.last.end() || old->second != text) news.push_back(std::move(node));
            current.emplace(name, std::move(text));
        }
        // Parti, ou ne correspond plus : sa description réduite à son nom.
        for (const auto& [name, text] : s.last)
            if (!current.count(name)) news.push_back(s_->shown(DfAgentDescription::of(name)));
        s.last = std::move(current);
        if (news.empty()) return;
        ACLMessage inf(Performative::INFORM);
        inf.setSender(AgentIdentifier{me_});
        for (const auto& n : s.notify) inf.addReceiver(AgentIdentifier{n});
        inf.setConversationId(s.conversation);
        inf.setProtocol("fipa-subscribe");
        inf.setLanguage(sl::FIPA_SL);
        inf.setOntology(ONTOLOGY);
        inf.setContent(sl::answerRef(s.expression, sl::sequence(std::move(news))));
        protocols::sendTo(this_agent, s.notify, inf);
    }

    std::shared_ptr<DfShared> s_;
    std::string               me_;
    bool                      claimed_ = false;
    std::vector<Subscription> subs_;
    time::TimePoint           next_{};
};

// -- AMS -----------------------------------------------------------------------------

class AmsRequests : public protocols::RequestParticipant {
public:
    AmsRequests(Agent* ag, std::shared_ptr<AmsDirectory> directory, AmsAgent::Options options)
        : RequestParticipant(ag, options.name, 0), directory_(std::move(directory)), o_(std::move(options)) {}

    ACLMessage handleRequest(const ACLMessage& req) override {
        if (wrongOntology(req))
            return errorReply(req, my_name_, nullptr, Error::notUnderstood("unsupported-value", "ontology"));
        Error why;
        auto r = readRequest(req.getContent(), &why);
        if (!r) return errorReply(req, my_name_, nullptr, why);
        const sl::Node& act = r->action;
        const std::string& f = r->function;
        auto answer = [&](const Error& e) { return errorReply(req, my_name_, &act, e); };

        const bool search = f == "search", describe = f == "get-description";
        const bool writes = !search && !describe;
        if (writes && f != "register" && f != "deregister" && f != "modify")
            return answer(Error::refuse("unsupported-function", {f}));
        AmsAgentDescription d;
        SearchConstraints constraints;
        if (describe) {
            if (!checkArguments(*r, {}, why)) return answer(why);
        } else {
            if (search ? !checkArguments(*r, {"ams-agent-description", "search-constraints"}, why)
                       : !checkArguments(*r, {"ams-agent-description"}, why)) return answer(why);
            if (!read(r->arguments[0], d, &why)) return answer(why);
            if (!ours(d.name, o_.platform))
                return answer(Error::refuse("unrecognised-parameter-value", {"ams-agent-description", "name"}));
            if (search && !read(r->arguments[1], constraints, &why)) return answer(why);
        }
        if (writes) {
            if (d.name.name.empty())
                return answer(Error::refuse("missing-parameter", {"ams-agent-description", "name"}));
            if (!plainName(d.name.name))
                return answer(Error::refuse("unrecognised-parameter-value", {"ams-agent-description", "name"}));
            // Seuls l'agent lui-même et la plateforme touchent à une entrée.
            if (!allowed(senderName(req, o_.platform), d.name.name, o_.privileged))
                return answer(Error::refuse("unauthorised"));
            if (f == "register") {
                if (d.name.addresses.empty() || !plainName(d.name.addresses.front()))
                    return answer(Error::refuse("missing-parameter", {"agent-identifier", "addresses"}));
                // Un agent inscrit ainsi n'a pas de processus connu : il naît actif.
                if (!d.state.empty() && d.state != "active")
                    return answer(Error::refuse("unrecognised-parameter-value", {"ams-agent-description", "state"}));
            }
        }

        auto agents = directory_->list();
        if (!agents) return answer(Error::failure("internal-error", {"registre injoignable"}));
        const platform::AgentInfo* known = nullptr;
        for (const auto& a : *agents)
            if (a.name == d.name.name) known = &a;
        // Un changement d'état agit sur l'agent : refusé s'il n'est pas pris en charge.
        if (f == "modify" && known && !d.state.empty() && !directory_->canSetState(*known, d.state))
            return answer(Error::refuse("unrecognised-parameter-value", {"ams-agent-description", "state"}));

        if (o_.agree)
            protocols::sendReply(this_agent, req,
                replyTo(req, Performative::AGREE, my_name_, agreeContent(act)));

        // Propriétaires gardés ici : le registre n'a pas ce champ.
        for (auto it = owners_.begin(); it != owners_.end(); ) {
            const bool here = std::any_of(agents->begin(), agents->end(),
                [&](const platform::AgentInfo& a) { return a.name == it->first; });
            it = here ? std::next(it) : owners_.erase(it);
        }

        if (describe) {
            ApDescription ap{o_.platform, o_.services};
            if (ap.services.empty())
                for (const auto& a : *agents)
                    if (a.name == my_name_ && !a.address.empty())
                        ap.services.push_back(ApService{"acl", "gagent.mts.zeromq", {a.address}});
            return replyTo(req, Performative::INFORM, my_name_,
                           resultContent(act, sl::sequence({toSl(ap)})));
        }
        if (search) {
            std::vector<sl::Node> found;
            for (const auto& a : *agents) {
                AmsAgentDescription e = describeAgent(a);
                if (!matches(d, e)) continue;
                e.name.name = globalName(e.name.name, o_.platform);
                found.push_back(toSl(e));
            }
            found.resize(limitOf(constraints, found.size()));
            return replyTo(req, Performative::INFORM, my_name_,
                           resultContent(act, sl::sequence(std::move(found))));
        }

        bool ok = true;
        if (f == "register") {
            if (known || !directory_->add(d.name.name, d.name.addresses.front()))
                return answer(Error::failure("already-registered"));
            if (!d.ownership.empty()) owners_[d.name.name] = d.ownership;
        } else if (!known) {
            return answer(Error::failure("not-registered"));
        } else if (f == "deregister") {
            ok = directory_->remove(d.name.name);
            owners_.erase(d.name.name);
        } else {   // modify
            if (!d.state.empty()) ok = directory_->setState(*known, d.state);
            if (!d.ownership.empty()) owners_[d.name.name] = d.ownership;
        }
        LOG_JSON("fipa_ams", {"agent", my_name_}, {"function", f}, {"about", d.name.name},
                 {"from", req.getSender().name}, {"ok", ok ? "true" : "false"});
        if (!ok) return answer(Error::failure("internal-error", {"écriture refusée par le registre"}));
        return replyTo(req, Performative::INFORM, my_name_, doneContent(act));
    }

private:
    AmsAgentDescription describeAgent(const platform::AgentInfo& a) const {
        AmsAgentDescription d;
        d.name = AgentIdentifier(a.name);
        if (!a.address.empty() && a.address != "-") d.name.addresses.push_back(a.address);
        d.state = a.state;
        auto it = owners_.find(a.name);
        if (it != owners_.end()) d.ownership = it->second;
        return d;
    }

    std::shared_ptr<AmsDirectory>      directory_;
    AmsAgent::Options                  o_;
    std::map<std::string, std::string> owners_;
};

} // namespace

// -- Agents --------------------------------------------------------------------------

DfAgent::DfAgent(std::shared_ptr<DfDirectory> directory) : DfAgent(std::move(directory), Options()) {}

DfAgent::DfAgent(std::shared_ptr<DfDirectory> directory, Options options)
    : options_(std::move(options))
{
    // Sur une plateforme, le registre de l'AMS dit quels abonnés vivent encore.
    if (!directory && !options_.registry) options_.registry = std::make_shared<PlatformAmsDirectory>();
    directory_ = directory ? std::move(directory) : std::make_shared<PlatformDfDirectory>();
    if (options_.platform.empty()) options_.platform = platformName();
    setAgentName(options_.name);
}

void DfAgent::setup()
{
    languages().add(sl::language());
    auto shared = std::make_shared<DfShared>();
    shared->directory = directory_;
    shared->options   = options_;
    addBehaviour(new DfRequests(this, shared));
    addBehaviour(new DfSubscriptions(this, shared));
    addBehaviour(new StrayMessages(this, options_.name));
}

AmsAgent::AmsAgent(std::shared_ptr<AmsDirectory> directory) : AmsAgent(std::move(directory), Options()) {}

AmsAgent::AmsAgent(std::shared_ptr<AmsDirectory> directory, Options options)
    : directory_(directory ? std::move(directory) : std::make_shared<PlatformAmsDirectory>())
    , options_(std::move(options))
{
    if (options_.platform.empty()) options_.platform = platformName();
    setAgentName(options_.name);
}

void AmsAgent::setup()
{
    languages().add(sl::language());
    addBehaviour(new AmsRequests(this, directory_, options_));
    addBehaviour(new StrayMessages(this, options_.name));
}

} // namespace fipa
} // namespace gagent
