/*
 * SubConversations.hpp - Conversations filles : annuler un but, c'est annuler
 * toutes les conversations qu'il a ouvertes
 *
 * Un agent qui sert une demande (ou poursuit un but) en ouvre d'autres. Reliées
 * à leur mère, leur identifiant commence par le sien :
 *
 *   cnp-client-1                           tâche confiée à A
 *   cnp-client-1/req-A-4                   A en sous-traite une partie à B
 *   cnp-client-1/req-A-4/req-B-2           B aussi, à C
 *
 *   // dans handleDeferred(), chez A
 *   auto* sub = new MaDemande(this_agent, "A", "B", "ouvre la porte");
 *   sub->setParentConversation(accept.getConversationId());
 *   this_agent->addBehaviour(sub);
 *
 *   // CANCEL reçu : annuler B, puis confirmer quand B a répondu
 *   bool handleCancel(const ACLMessage& c) override { return cascadeCancel(c); }
 *
 * Un but sans demande reçue : prendre makeConversationId() comme racine, la
 * donner pour mère à chaque conversation, et appeler
 * agent->subConversations()->cancel(racine).
 */

#ifndef GAGENT_PROTOCOLS_SUBCONVERSATIONS_HPP_
#define GAGENT_PROTOCOLS_SUBCONVERSATIONS_HPP_

#include <gagent/protocols/ConversationId.hpp>

#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace gagent {
namespace protocols {

/** Les conversations filles en cours d'un agent (Agent::subConversations()). */
class SubConversations {
public:
    /**
     * Annule toutes les conversations en cours sous 'root' (filles, petites-
     * filles...) ; 'root' elle-même n'est pas touchée. 'all_ended' est appelé
     * une fois, quand elles sont toutes finies - confirmées, échues, ou
     * terminées par un résultat qui a croisé le CANCEL - et tout de suite s'il
     * n'y en a aucune. Thread de l'agent.
     * @return nombre de conversations annulées
     */
    std::size_t cancel(const std::string& root, std::function<void()> all_ended = nullptr) {
        std::size_t n = 0;
        {
            std::lock_guard<std::mutex> lk(m_);
            for (auto& [id, stop] : open_)
                if (isBelowConversation(id, root)) { stop(); ++n; }
            if (n > 0 && all_ended) watchers_.emplace_back(root, std::move(all_ended));
        }
        if (n == 0 && all_ended) all_ended();
        return n;
    }

    /** Nombre de conversations en cours sous 'root'. */
    std::size_t count(const std::string& root) const {
        std::lock_guard<std::mutex> lk(m_);
        return count_locked(root);
    }

private:
    friend class SubConversation;

    void open(const std::string& id, std::function<void()> stop) {
        std::lock_guard<std::mutex> lk(m_);
        open_[id] = std::move(stop);
    }

    void close(const std::string& id, bool notify) {
        std::vector<std::function<void()>> ended;
        {
            std::lock_guard<std::mutex> lk(m_);
            if (!open_.erase(id) || !notify) return;
            for (auto it = watchers_.begin(); it != watchers_.end();) {
                if (count_locked(it->first) > 0) { ++it; continue; }
                ended.push_back(std::move(it->second));
                it = watchers_.erase(it);
            }
        }
        for (auto& f : ended) f();   // hors verrou
    }

    std::size_t count_locked(const std::string& root) const {
        std::size_t n = 0;
        for (auto& [id, stop] : open_) n += isBelowConversation(id, root);
        return n;
    }

    mutable std::mutex                                         m_;
    std::map<std::string, std::function<void()>>               open_;
    std::vector<std::pair<std::string, std::function<void()>>> watchers_;
};

/** Interne : l'inscription d'un initiateur auprès de son agent. */
class SubConversation {
public:
    SubConversation() = default;
    ~SubConversation() { if (all_) all_->close(id_, false); }
    SubConversation(const SubConversation&)            = delete;
    SubConversation& operator=(const SubConversation&) = delete;

    /** Relie la conversation 'id' à 'parent' ; rend son nouvel identifiant. */
    std::string open(std::shared_ptr<SubConversations> all, const std::string& parent,
                     const std::string& id, bool started, std::function<void()> stop) {
        if (started || all_)
            throw std::logic_error("setParentConversation() : une fois, avant le départ de la conversation");
        if (parent.empty()) throw std::invalid_argument("setParentConversation() : conversation mère vide");
        id_ = childConversationId(parent, id);
        all->open(id_, std::move(stop));
        all_ = std::move(all);
        return id_;
    }

    /** La conversation est finie. */
    void close() {
        if (auto all = std::move(all_)) all->close(id_, true);
    }

private:
    std::shared_ptr<SubConversations> all_;
    std::string                       id_;
};

} // namespace protocols
} // namespace gagent

#endif /* GAGENT_PROTOCOLS_SUBCONVERSATIONS_HPP_ */
