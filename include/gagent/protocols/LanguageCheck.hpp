/*
 * LanguageCheck.hpp - Réponse NOT_UNDERSTOOD commune aux participants
 *
 * Voir ContentLanguage.hpp.
 */

#ifndef GAGENT_PROTOCOLS_LANGUAGECHECK_HPP_
#define GAGENT_PROTOCOLS_LANGUAGECHECK_HPP_

#include <gagent/core/Agent.hpp>
#include <gagent/messaging/ACLMessage.hpp>
#include <gagent/messaging/AgentIdentifier.hpp>
#include <gagent/protocols/Reply.hpp>
#include <gagent/utils/Logger.hpp>

#include <string>

namespace gagent {
namespace protocols {

/**
 * Répond NOT_UNDERSTOOD si l'agent ne comprend pas la langue ou le contenu de
 * cette demande.
 * @return vrai si la demande est traitée ainsi : ne pas la transmettre
 */
inline bool answeredNotUnderstood(Agent* ag, const std::string& my_name, const ACLMessage& msg)
{
    const auto why = ag->languages().problem(msg);
    if (!why) return false;
    ACLMessage r = msg.createReply(ACLMessage::Performative::NOT_UNDERSTOOD);
    r.setSender(AgentIdentifier{my_name});
    r.setLanguage("");   // la raison n'est pas écrite dans la langue refusée
    r.setContent(*why);
    sendReply(ag, msg, r);
    LOG_JSON_WARNING("acl_not_understood",
        {"subject", my_name}, {"from", msg.getSender().name},
        {"conv", msg.getConversationId()}, {"reason", *why});
    return true;
}

} // namespace protocols
} // namespace gagent

#endif /* GAGENT_PROTOCOLS_LANGUAGECHECK_HPP_ */
