/*
 * ACLMessage.cpp
 */

#include <gagent/messaging/ACLMessage.hpp>
#include "FipaAclDriver.hpp"
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <sstream>
#include <stdexcept>

namespace gagent {

/* -- parse ------------------------------------------------- */

std::optional<ACLMessage> ACLMessage::parse(const std::string& input)
{
    return parse(input, nullptr);
}

std::optional<ACLMessage> ACLMessage::parse(const std::string& input, std::string* error)
{
    if (input.size() > MAX_TEXT_SIZE) {
        if (error) *error = "message trop long : " + std::to_string(input.size()) + " octets";
        return std::nullopt;
    }
    FipaAclDriver driver;
    auto result = driver.parse(input);
    if (!result && error) *error = driver.parseError;
    return result;
}

/* -- toString ---------------------------------------------- */

static std::string escapeString(const std::string& s)
{
    return FipaAclDriver::quote(s);
}

/**
 * Une date sans caractère spécial reste un mot, et une date FIPA relative
 * (signe en tête) s'écrit telle quelle ; sinon, chaîne entre guillemets.
 */
static std::string wordOrString(const std::string& s)
{
    static const char* const word =
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-.@:/";
    bool plain = !s.empty() && s[0] >= '0' && s[0] <= '9'
              && s.find_first_not_of(word) == std::string::npos;
    if (!plain && !s.empty() && (s[0] == '+' || s[0] == '-'))
        plain = FipaAclDriver().parseDateTime(s).has_value();
    return plain ? s : escapeString(s);
}

/**
 * Une valeur simple (nom d'agent, de protocole, de langue, identifiant de
 * conversation, valeur d'un paramètre X-...) : un mot s'il se relit comme
 * tel, sinon une chaîne. Rien de ce que l'utilisateur donne ne peut ainsi
 * rendre le message illisible.
 */
static std::string userValue(const std::string& s)
{
    static const char* const word =
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-.@:/";
    static const char* const first =
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    bool plain = !s.empty() && std::strchr(first, s[0]) != nullptr
              && s.find_first_not_of(word) == std::string::npos;
    // Un mot réservé du lexeur, en minuscules exactes : entre guillemets, un
    // lecteur plus ancien ne le prend pas pour une valeur. "Proxy" ou "Set"
    // restent des mots, comme ils l'ont toujours été.
    plain = plain
         && ACLMessage::stringToPerformative(s) == ACLMessage::Performative::UNKNOWN
         && s != "agent-identifier" && s != "set" && s != "sequence";
    return plain ? s : escapeString(s);
}

static void writeAgentId(std::string& out, const AgentIdentifier& aid)
{
    out += "(agent-identifier :name ";
    out += userValue(aid.name);
    if (!aid.addresses.empty()) {
        out += " :addresses (sequence";
        for (const auto& a : aid.addresses) { out += ' '; out += userValue(a); }
        out += ')';
    }
    if (!aid.resolvers.empty()) {
        out += " :resolvers (sequence";
        for (const auto& r : aid.resolvers) { out += ' '; writeAgentId(out, r); }
        out += ')';
    }
    out += ')';
}

static std::string agentIdToString(const AgentIdentifier& aid)
{
    std::string out;
    writeAgentId(out, aid);
    return out;
}

std::string ACLMessage::toString() const
{
    std::ostringstream os;
    os << "(" << performativeToString(performative_) << "\n";

    if (!sender_.name.empty())
        os << " :sender "   << agentIdToString(sender_) << "\n";

    // Un destinataire sans nom n'en est pas un. Plusieurs : un ensemble (SC00061).
    std::vector<const AgentIdentifier*> to;
    for (const auto& r : receivers_)
        if (!r.name.empty()) to.push_back(&r);
    if (to.size() == 1) {
        os << " :receiver " << agentIdToString(*to.front()) << "\n";
    } else if (!to.empty()) {
        os << " :receiver (set";
        for (const auto* r : to) os << " " << agentIdToString(*r);
        os << ")\n";
    }

    if (!content_.empty())
        os << " :content "       << escapeString(content_)  << "\n";
    if (!language_.empty())
        os << " :language "      << userValue(language_)    << "\n";
    if (!encoding_.empty())
        os << " :encoding "      << userValue(encoding_)    << "\n";
    if (!ontology_.empty())
        os << " :ontology "      << userValue(ontology_)    << "\n";
    if (!protocol_.empty())
        os << " :protocol "      << userValue(protocol_)    << "\n";
    if (!conversationId_.empty())
        os << " :conversation-id " << userValue(conversationId_) << "\n";
    if (!replyWith_.empty())
        os << " :reply-with "    << userValue(replyWith_)   << "\n";
    if (!inReplyTo_.empty())
        os << " :in-reply-to "   << userValue(inReplyTo_)   << "\n";
    if (!replyBy_.empty())
        os << " :reply-by "      << wordOrString(replyBy_)  << "\n";
    if (!replyTo_.empty()) {
        os << " :reply-to (set";
        for (const auto& a : replyTo_)
            if (!a.name.empty()) os << " " << agentIdToString(a);
        os << ")\n";
    }
    for (const auto& [name, value] : userParameters_)
        os << " :" << name << " " << userValue(value) << "\n";

    os << ")";
    return os.str();
}

/* -- createReply ------------------------------------------- */

ACLMessage ACLMessage::createReply(Performative p) const
{
    ACLMessage reply(p);
    // Inverse sender/receiver ; :reply-to, s'il est là, désigne les destinataires
    reply.setSender(receivers_.empty() ? AgentIdentifier{} : receivers_.front());
    for (auto& a : replyDestinations()) reply.addReceiver(std::move(a));
    reply.setLanguage(language_);
    reply.setOntology(ontology_);
    reply.setProtocol(protocol_);
    reply.setConversationId(conversationId_);
    if (!replyWith_.empty())
        reply.setInReplyTo(replyWith_);
    return reply;
}

std::vector<AgentIdentifier> ACLMessage::replyDestinations() const
{
    if (!replyTo_.empty()) return replyTo_;
    // Sans expéditeur, personne à qui répondre : pas de destinataire sans nom
    if (sender_.name.empty()) return {};
    return {sender_};
}

/* -- paramètres X- ----------------------------------------- */

bool ACLMessage::isUserParameterName(const std::string& name)
{
    static const char* const allowed =
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-.";
    return name.size() > 2 && name.compare(0, 2, "X-") == 0
        && name.find_first_not_of(allowed) == std::string::npos;
}

void ACLMessage::setUserParameter(const std::string& name, std::string value)
{
    if (!isUserParameterName(name))
        throw std::invalid_argument("ACLMessage : nom de paramètre utilisateur invalide '" + name
                                    + "' (attendu : X-nom)");
    if (value.empty()) userParameters_.erase(name);
    else               userParameters_[name] = std::move(value);
}

std::string ACLMessage::getMessageId() const
{
    auto it = userParameters_.find(MESSAGE_ID_PARAMETER);
    return it == userParameters_.end() ? std::string() : it->second;
}

std::optional<std::string> ACLMessage::getUserParameter(const std::string& name) const
{
    auto it = userParameters_.find(name);
    if (it == userParameters_.end()) return std::nullopt;
    return it->second;
}

/* -- dates FIPA (SC00070) ---------------------------------- */

std::string ACLMessage::dateTimeToString(std::chrono::system_clock::time_point t)
{
    using namespace std::chrono;
    const std::int64_t total = duration_cast<milliseconds>(t.time_since_epoch()).count();
    std::int64_t secs = total / 1000, ms = total % 1000;
    if (ms < 0) { ms += 1000; --secs; }
    const std::time_t tt = static_cast<std::time_t>(secs);
    std::tm tm{};
    ::gmtime_r(&tt, &tm);
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%04d%02d%02dT%02d%02d%02d%03dZ",
                  tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                  tm.tm_hour, tm.tm_min, tm.tm_sec, static_cast<int>(ms));
    return buf;
}

std::optional<std::chrono::system_clock::time_point> ACLMessage::dateTimeFromString(
    const std::string& text, std::chrono::system_clock::time_point now)
{
    using namespace std::chrono;
    FipaAclDriver driver;
    const auto d = driver.parseDateTime(text);
    if (!d) return std::nullopt;
    if (d->hour > 23 || d->minute > 59 || d->second > 59) return std::nullopt;
    const milliseconds in_day = hours(d->hour) + minutes(d->minute) + seconds(d->second)
                              + milliseconds(d->millisecond);
    if (d->sign) {
        // Date relative : des années de 365 jours et des mois de 30 jours.
        const milliseconds delta =
            hours(24) * (std::int64_t(d->year) * 365 + d->month * 30 + d->day) + in_day;
        return d->sign == '-' ? now - delta : now + delta;
    }
    if (d->month < 1 || d->month > 12 || d->day < 1 || d->day > 31) return std::nullopt;
    std::tm tm{};
    tm.tm_year = d->year - 1900;
    tm.tm_mon  = d->month - 1;
    tm.tm_mday = d->day;
    const std::time_t day = ::timegm(&tm);
    return system_clock::from_time_t(day) + in_day;
}

/* -- performativeToString ---------------------------------- */

std::string ACLMessage::performativeToString(Performative p)
{
    switch (p) {
        case Performative::ACCEPT_PROPOSAL:  return "accept-proposal";
        case Performative::AGREE:            return "agree";
        case Performative::CANCEL:           return "cancel";
        case Performative::CFP:              return "cfp";
        case Performative::CONFIRM:          return "confirm";
        case Performative::DISCONFIRM:       return "disconfirm";
        case Performative::FAILURE:          return "failure";
        case Performative::INFORM:           return "inform";
        case Performative::INFORM_IF:        return "inform-if";
        case Performative::INFORM_REF:       return "inform-ref";
        case Performative::NOT_UNDERSTOOD:   return "not-understood";
        case Performative::PROPAGATE:        return "propagate";
        case Performative::PROPOSE:          return "propose";
        case Performative::PROXY:            return "proxy";
        case Performative::QUERY_IF:         return "query-if";
        case Performative::QUERY_REF:        return "query-ref";
        case Performative::REFUSE:           return "refuse";
        case Performative::REJECT_PROPOSAL:  return "reject-proposal";
        case Performative::REQUEST:          return "request";
        case Performative::REQUEST_WHEN:     return "request-when";
        case Performative::REQUEST_WHENEVER: return "request-whenever";
        case Performative::SUBSCRIBE:        return "subscribe";
        default:                             return "unknown";
    }
}

/* -- stringToPerformative ---------------------------------- */

ACLMessage::Performative ACLMessage::stringToPerformative(const std::string& s)
{
    if (s == "accept-proposal")  return Performative::ACCEPT_PROPOSAL;
    if (s == "agree")            return Performative::AGREE;
    if (s == "cancel")           return Performative::CANCEL;
    if (s == "cfp")              return Performative::CFP;
    if (s == "confirm")          return Performative::CONFIRM;
    if (s == "disconfirm")       return Performative::DISCONFIRM;
    if (s == "failure")          return Performative::FAILURE;
    if (s == "inform")           return Performative::INFORM;
    if (s == "inform-if")        return Performative::INFORM_IF;
    if (s == "inform-ref")       return Performative::INFORM_REF;
    if (s == "not-understood")   return Performative::NOT_UNDERSTOOD;
    if (s == "propagate")        return Performative::PROPAGATE;
    if (s == "propose")          return Performative::PROPOSE;
    if (s == "proxy")            return Performative::PROXY;
    if (s == "query-if")         return Performative::QUERY_IF;
    if (s == "query-ref")        return Performative::QUERY_REF;
    if (s == "refuse")           return Performative::REFUSE;
    if (s == "reject-proposal")  return Performative::REJECT_PROPOSAL;
    if (s == "request")          return Performative::REQUEST;
    if (s == "request-when")     return Performative::REQUEST_WHEN;
    if (s == "request-whenever") return Performative::REQUEST_WHENEVER;
    if (s == "subscribe")        return Performative::SUBSCRIBE;
    return Performative::UNKNOWN;
}

} // namespace gagent
