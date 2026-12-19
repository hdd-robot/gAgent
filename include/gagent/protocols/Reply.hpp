/*
 * Reply.hpp - Envoyer une réponse là où le message la demande
 *
 * Un message peut porter :reply-to : les agents à qui répondre, à la place de
 * son expéditeur (FIPA SC00061). ACLMessage::createReply() adresse la réponse
 * à ces agents ; sendReply() l'envoie à chacun. Sans :reply-to, la réponse va
 * à l'expéditeur, comme avant.
 *
 *   ACLMessage r = msg.createReply(ACLMessage::Performative::INFORM);
 *   r.setSender(AgentIdentifier{my_name_});
 *   sendReply(this_agent, msg, r);
 *
 * Tous les participants des protocoles répondent ainsi. La conversation se
 * poursuit alors avec les agents désignés : c'est à eux qu'arrivent AGREE,
 * le résultat, les notifications d'un abonnement.
 */

#ifndef GAGENT_PROTOCOLS_REPLY_HPP_
#define GAGENT_PROTOCOLS_REPLY_HPP_

#include <gagent/core/Agent.hpp>
#include <gagent/messaging/ACLMessage.hpp>

#include <gagent/time/Clock.hpp>

#include <chrono>
#include <optional>
#include <string>
#include <vector>

namespace gagent {
namespace protocols {

/** Noms des agents à qui répondre à `msg` : ceux de :reply-to, sinon l'expéditeur. */
inline std::vector<std::string> replyNames(const ACLMessage& msg)
{
    std::vector<std::string> names;
    for (const auto& a : msg.replyDestinations()) names.push_back(a.name);
    return names;
}

/** Envoie `msg` à chacun des agents nommés. */
inline bool sendTo(Agent* ag, const std::vector<std::string>& names, const ACLMessage& msg)
{
    bool ok = true;
    for (const auto& n : names) ok = ag->transport().send(n, msg) && ok;
    return ok;
}

/** Envoie `reply`, réponse à `to` : aux agents de son :reply-to, sinon à son expéditeur. */
inline bool sendReply(Agent* ag, const ACLMessage& to, const ACLMessage& reply)
{
    return sendTo(ag, replyNames(to), reply);
}

/**
 * L'échéance de :reply-by dans le temps de l'exécuteur, ou nullopt si le
 * message n'en porte pas, ou pas sous la forme d'une date FIPA. `now` est
 * l'instant courant du behaviour (Behaviour::now()). En simulation, la date
 * est comptée depuis l'époque 0, comme l'horodatage des traces.
 *
 * Les initiateurs en tirent le délai de la première réponse ; les
 * participants qui gardent une demande l'abandonnent à cette échéance.
 */
inline std::optional<time::TimePoint> replyDeadline(const ACLMessage& msg, time::TimePoint now)
{
    if (msg.getReplyBy().empty()) return std::nullopt;
    using Wall = std::chrono::system_clock;
    const Wall::time_point wall = time::currentClock().isDeterministic()
        ? Wall::time_point(std::chrono::duration_cast<Wall::duration>(now.time_since_epoch()))
        : Wall::now();
    const auto by = msg.getReplyByTime(wall);
    if (!by) return std::nullopt;
    return now + std::chrono::duration_cast<time::Duration>(*by - wall);
}

} // namespace protocols
} // namespace gagent

#endif /* GAGENT_PROTOCOLS_REPLY_HPP_ */
