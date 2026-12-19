/*
 * DeferredReplies.hpp - Réponses différées d'un participant
 *
 * Partagé par RequestParticipant et ContractNetParticipant : les demandes
 * acceptées dont la réponse viendra plus tard, et les réponses prêtes à
 * partir. respond() et confirmCancel() sont thread-safe : ils déposent la
 * réponse, que le behaviour envoie sur le thread de l'agent (takeReady()).
 *
 * Une annulation confirmée se distingue d'un résultat par :in-reply-to, qui
 * reprend le :reply-with du CANCEL. Un résultat déposé après un CANCEL reste
 * donc un résultat.
 *
 * Une réponse prête dit à quel message elle répond (Ready::to) : la demande
 * pour un résultat, le CANCEL pour une annulation confirmée. Elle part vers
 * les agents que ce message désigne (sendReply()) : la confirmation revient à
 * celui qui annule, même si la demande portait un :reply-to.
 */

#ifndef GAGENT_PROTOCOLS_DEFERREDREPLIES_HPP_
#define GAGENT_PROTOCOLS_DEFERREDREPLIES_HPP_

#include <gagent/messaging/ACLMessage.hpp>

#include <cstddef>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace gagent {
namespace protocols {

class DeferredReplies {
public:
    struct Ready {
        ACLMessage request;
        ACLMessage reply;
        ACLMessage to;                  ///< le message auquel `reply` répond : la demande, ou son CANCEL
        bool       cancelled = false;   ///< `reply` confirme une annulation
    };

    /** Ouvre une demande ; faux si sa conversation est déjà ouverte. */
    bool open(const ACLMessage& request) {
        std::lock_guard<std::mutex> lk(m_);
        return entries_.emplace(request.getConversationId(), Entry{request, {}, false}).second;
    }

    /** Oublie une demande qui n'est finalement pas différée. */
    void forget(const std::string& conv) {
        std::lock_guard<std::mutex> lk(m_);
        entries_.erase(conv);
    }

    /**
     * Abandonne une demande dont l'échéance est passée ; faux si elle est
     * inconnue ou a déjà sa réponse (elle partira).
     */
    bool expire(const std::string& conv) {
        std::lock_guard<std::mutex> lk(m_);
        auto it = entries_.find(conv);
        if (it == entries_.end() || it->second.answered) return false;
        entries_.erase(it);
        return true;
    }

    /** Note un CANCEL ; faux si la demande est inconnue ou a déjà sa réponse. */
    bool noteCancel(const ACLMessage& cancel) {
        std::lock_guard<std::mutex> lk(m_);
        auto it = entries_.find(cancel.getConversationId());
        if (it == entries_.end() || it->second.answered) return false;
        it->second.cancel = cancel;
        return true;
    }

    /** Vrai si la demande attend encore sa réponse. */
    bool waiting(const std::string& conv) const {
        std::lock_guard<std::mutex> lk(m_);
        auto it = entries_.find(conv);
        return it != entries_.end() && !it->second.answered;
    }

    /** Dépose la réponse finale ; faux si la demande n'attend pas de réponse. */
    bool respond(const std::string& conv, ACLMessage reply) {
        std::lock_guard<std::mutex> lk(m_);
        auto it = entries_.find(conv);
        if (it == entries_.end() || it->second.answered) return false;
        it->second.answered = true;
        ready_.push_back({conv, std::move(reply), false});
        return true;
    }

    /** Confirme l'annulation ; faux si aucun CANCEL n'attend de réponse. */
    bool confirmCancel(const std::string& conv, const std::string& content) {
        std::lock_guard<std::mutex> lk(m_);
        auto it = entries_.find(conv);
        if (it == entries_.end() || it->second.answered || !it->second.cancel) return false;
        ACLMessage reply = it->second.cancel->createReply(ACLMessage::Performative::INFORM);
        reply.setContent(content);
        it->second.answered = true;
        ready_.push_back({conv, std::move(reply), true});
        return true;
    }

    /** Retire les réponses prêtes, dans l'ordre de leur dépôt. */
    std::vector<Ready> takeReady() {
        std::lock_guard<std::mutex> lk(m_);
        std::vector<Ready> out;
        for (auto& w : ready_) {
            auto it = entries_.find(w.conv);
            if (it == entries_.end()) continue;   // forget() entre-temps
            Entry& e = it->second;
            const bool cancelled = w.cancelled && e.cancel;
            ACLMessage to = cancelled ? *e.cancel : e.request;
            out.push_back({std::move(e.request), std::move(w.reply), std::move(to), cancelled});
            entries_.erase(it);
        }
        ready_.clear();
        return out;
    }

    /** Demandes ouvertes (réponse pas encore envoyée). */
    std::size_t size() const {
        std::lock_guard<std::mutex> lk(m_);
        return entries_.size();
    }

private:
    struct Entry {
        ACLMessage                request;
        std::optional<ACLMessage> cancel;
        bool                      answered = false;
    };

    struct Waiting {
        std::string conv;
        ACLMessage  reply;
        bool        cancelled = false;
    };

    mutable std::mutex           m_;
    std::map<std::string, Entry> entries_;
    std::vector<Waiting>         ready_;
};

} // namespace protocols
} // namespace gagent

#endif /* GAGENT_PROTOCOLS_DEFERREDREPLIES_HPP_ */
