/*
 * ConversationId.hpp - Identifiants de conversation des protocoles
 *
 * Les messages entrants sont aiguillés par conversation-id (voir Mailbox.hpp) :
 * deux conversations simultanées d'un même agent doivent donc avoir des
 * identifiants distincts.
 *
 *   temps réel  : <préfixe>-<nom>-<pid>-<n>   (le pid distingue les vies
 *                                               successives d'un agent relancé)
 *   simulation  : <préfixe>-<nom>-<n>         (ni pid ni horloge : trace
 *                                               reproductible)
 *
 * Une conversation fille (ouverte pour en servir une autre) porte l'identifiant
 * de sa mère, '/', puis le sien : voir SubConversations.hpp.
 *
 * <n> est le compteur de conversations de l'agent (Agent::nextConversationSeq).
 */

#ifndef GAGENT_PROTOCOLS_CONVERSATIONID_HPP_
#define GAGENT_PROTOCOLS_CONVERSATIONID_HPP_

#include <string>

namespace gagent {

class Agent;

namespace protocols {

/**
 * Nouvel identifiant de conversation pour l'agent <ag> (voir l'en-tête du
 * fichier). Le numéro vient du compteur de l'agent ; sans agent, d'un
 * compteur du processus.
 */
std::string makeConversationId(Agent* ag, const std::string& prefix,
                               const std::string& name);

/** Identifiant de la conversation 'id' ouverte au sein de 'parent'. */
inline std::string childConversationId(const std::string& parent, const std::string& id) {
    return parent + "/" + id;
}

/** Vrai si 'id' est une fille de 'root', ou une descendante. */
inline bool isBelowConversation(const std::string& id, const std::string& root) {
    return !root.empty() && id.size() > root.size() && id[root.size()] == '/' &&
           id.compare(0, root.size(), root) == 0;
}

/**
 * Origine d'un identifiant de conversation : lui-même sans son numéro final,
 * ni ses conversations mères.
 * Deux conversations ouvertes par la même vie d'un agent ont la même origine ;
 * un agent relancé (autre pid) en a une autre.
 */
inline std::string conversationOrigin(const std::string& full_id) {
    const auto slash = full_id.rfind('/');
    const std::string id = slash == std::string::npos ? full_id : full_id.substr(slash + 1);
    const auto dash = id.rfind('-');
    if (dash == std::string::npos || dash + 1 == id.size() ||
        id.find_first_not_of("0123456789", dash + 1) != std::string::npos)
        return id;
    return id.substr(0, dash);
}

} // namespace protocols
} // namespace gagent

#endif /* GAGENT_PROTOCOLS_CONVERSATIONID_HPP_ */
