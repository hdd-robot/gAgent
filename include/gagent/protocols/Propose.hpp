/*
 * Propose.hpp - Protocole FIPA Propose (FIPA SC00036H), avec annulation
 *
 * Deux behaviours coopératifs :
 *
 *   ProposeInitiator  - envoie une PROPOSE, attend ACCEPT-PROPOSAL ou
 *                       REJECT-PROPOSAL avant une échéance ; peut annuler
 *                       (CANCEL, méta-protocole FIPA Cancel)
 *   ProposeResponder  - reçoit les PROPOSE, décide tout de suite ou plus
 *                       tard (respond()), traite les CANCEL
 *
 * -- Flux FIPA --------------------------------------------------------------
 *
 *  Initiateur                Répondant
 *      |-- PROPOSE ------------->|
 *      |<-- ACCEPT-PROPOSAL -----|   (ou REJECT-PROPOSAL, NOT-UNDERSTOOD)
 *
 *  Annulation (avant la réponse, ou en croisant celle-ci) :
 *      |-- CANCEL -------------->|
 *      |<-- INFORM --------------|   annulation confirmée
 *      |<-- FAILURE -------------|   annulation refusée (ex. déjà exécutée)
 *
 * -- Usage ------------------------------------------------------------------
 *
 *  class Proposition : public ProposeInitiator {
 *  public:
 *      Proposition(Agent* ag) : ProposeInitiator(ag, "alice", "bob",
 *                                                "tache(42)", "", 2000) {}
 *      void handleAccept(const ACLMessage&) override { ... }
 *      void handleReject(const ACLMessage&) override { ... }
 *      void handleTimeout() override { ... }   // proposition perdue ou ignorée
 *  };
 *
 *  class Repondant : public ProposeResponder {
 *  public:
 *      Repondant(Agent* ag) : ProposeResponder(ag, "bob") {}
 *      Decision evaluateProposal(const ACLMessage& p) override {
 *          return accepte(p) ? Decision::Accept : Decision::Reject;
 *      }
 *  };
 *
 *  Décision différée : evaluateProposal() retourne Decision::Defer, puis un
 *  behaviour appelle respond(conversation_id, accepter) - par exemple après
 *  une délibération confiée à runAsync() (temps de délibération simulé en
 *  simulation).
 *
 * Les délais sont des échéances en temps de l'exécuteur (réel ou virtuel).
 * Une réponse arrivée après l'échéance n'est plus réclamée : elle reste en
 * file par défaut et apparaît dans la trace (acl_unclaimed).
 */

#ifndef GAGENT_PROTOCOLS_PROPOSE_HPP_
#define GAGENT_PROTOCOLS_PROPOSE_HPP_

#include <gagent/core/Behaviour.hpp>
#include <gagent/messaging/ACLMessage.hpp>
#include <gagent/messaging/AgentIdentifier.hpp>
#include <gagent/messaging/Mailbox.hpp>
#include <gagent/protocols/ConversationId.hpp>
#include <gagent/protocols/LanguageCheck.hpp>
#include <gagent/protocols/Reply.hpp>
#include <gagent/utils/Logger.hpp>
#include <gagent/protocols/SubConversations.hpp>

#include <algorithm>
#include <chrono>
#include <deque>
#include <map>
#include <optional>
#include <string>

namespace gagent {
namespace protocols {

inline const char* const FIPA_PROPOSE = "fipa-propose";

// -----------------------------------------------------------------------------
// ProposeInitiator
// -----------------------------------------------------------------------------

class ProposeInitiator : public Behaviour {
public:
    /** Issue de la négociation, lisible après done(). */
    enum class Outcome {
        Pending,        ///< en cours
        Accepted,       ///< ACCEPT-PROPOSAL reçu
        Rejected,       ///< REJECT-PROPOSAL reçu
        NotUnderstood,  ///< NOT-UNDERSTOOD reçu
        TimedOut,       ///< aucune réponse avant l'échéance
        Cancelled,      ///< CANCEL confirmé (INFORM)
        CancelRefused,  ///< CANCEL refusé (FAILURE)
        NotSent,        ///< l'offre n'est pas partie (envoi refusé par le transport)
    };

    /**
     * @param ag          agent propriétaire
     * @param my_name     file de l'initiateur
     * @param target      répondant
     * @param content     contenu de la PROPOSE
     * @param ontology    ontologie (optionnel)
     * @param timeout_ms  échéance de la réponse, comptée depuis l'envoi
     *                    (et de la confirmation d'un CANCEL)
     */
    ProposeInitiator(Agent* ag,
                     const std::string& my_name,
                     const std::string& target,
                     const std::string& content,
                     const std::string& ontology   = "",
                     int                timeout_ms = 10000)
        : Behaviour(ag)
        , my_name_(my_name), target_(target), content_(content)
        , ontology_(ontology), timeout_ms_(timeout_ms)
    {
        conv_id_ = makeConversationId(this_agent, "prp", my_name_);
        listen(my_name_);
    }

    // -- Callbacks -----------------------------------------------------------
    virtual void handleAccept(const ACLMessage&) {}
    virtual void handleReject(const ACLMessage&) {}
    virtual void handleNotUnderstood(const ACLMessage&) {}
    virtual void handleTimeout() {}
    virtual void handleCancelConfirmed(const ACLMessage&) {}
    virtual void handleCancelRefused(const ACLMessage&) {}
    /**
     * L'offre n'est pas partie (envoi refusé par le transport) : la
     * conversation finit tout de suite, outcome() vaut NotSent. `failure` est
     * un FAILURE fabriqué sur place, contenu `(not-sent <destinataire>)`. Ce
     * protocole n'a pas de handleFailure() : par défaut, handleTimeout().
     */
    virtual void handleNotSent(const ACLMessage& /*failure*/) { handleTimeout(); }

    /**
     * Demande l'annulation de l'offre. Sans effet si la négociation est
     * terminée. Appelable depuis un autre behaviour du même agent.
     * @return vrai si un CANCEL sera envoyé
     */
    bool cancel() {
        if (done_ || state_ == State::WAIT_CANCEL) return false;
        cancel_requested_ = true;
        restart();
        return true;
    }

    Outcome outcome() const { return outcome_; }
    const std::string& conversationId() const { return conv_id_; }

    /**
     * Ouvre cette conversation au sein de 'parent' : elle sera annulée avec
     * elle (SubConversations.hpp). Une fois, avant addBehaviour().
     */
    void setParentConversation(const std::string& parent) {
        conv_id_ = sub_.open(this_agent->subConversations(), parent, conv_id_, claimed_,
                             [this] { cancel(); });
    }

    void onStart() override { ensureClaimed(); }

    void action() override {
        ensureClaimed();
        for (;;) {
            switch (state_) {

            case State::SEND: {
                ACLMessage p(ACLMessage::Performative::PROPOSE);
                p.setSender(AgentIdentifier{my_name_});
                p.addReceiver(AgentIdentifier{target_});
                p.setContent(content_);
                p.setConversationId(conv_id_);
                p.setReplyWith("prp-" + conv_id_);
                p.setProtocol(FIPA_PROPOSE);
                if (!ontology_.empty()) p.setOntology(ontology_);
                if (!sendTraced(this_agent, target_, p)) {
                    // L'offre n'est pas partie : inutile d'attendre le délai.
                    outcome_ = Outcome::NotSent;
                    handleNotSent(notSentFailure(p, target_));
                    finish();
                    return;
                }
                deadline_ = now() + std::chrono::milliseconds(timeout_ms_);
                state_ = State::WAIT_REPLY;
                continue;
            }

            case State::WAIT_REPLY: {
                while (auto m = receive()) {
                    switch (m->getPerformative()) {
                    case ACLMessage::Performative::ACCEPT_PROPOSAL:
                        outcome_ = Outcome::Accepted;  handleAccept(*m);        finish(); return;
                    case ACLMessage::Performative::REJECT_PROPOSAL:
                        outcome_ = Outcome::Rejected;  handleReject(*m);        finish(); return;
                    case ACLMessage::Performative::NOT_UNDERSTOOD:
                        outcome_ = Outcome::NotUnderstood; handleNotUnderstood(*m); finish(); return;
                    default: break;
                    }
                }
                if (cancel_requested_) {
                    ACLMessage c(ACLMessage::Performative::CANCEL);
                    c.setSender(AgentIdentifier{my_name_});
                    c.addReceiver(AgentIdentifier{target_});
                    c.setConversationId(conv_id_);
                    c.setProtocol(FIPA_PROPOSE);
                    sendTraced(this_agent, target_, c);
                    deadline_ = now() + std::chrono::milliseconds(timeout_ms_);
                    state_ = State::WAIT_CANCEL;
                    continue;
                }
                if (now() >= deadline_) {
                    outcome_ = Outcome::TimedOut;
                    handleTimeout();
                    finish();
                    return;
                }
                blockUntil(deadline_);
                return;
            }

            case State::WAIT_CANCEL: {
                while (auto m = receive()) {
                    switch (m->getPerformative()) {
                    case ACLMessage::Performative::INFORM:
                        outcome_ = Outcome::Cancelled;     handleCancelConfirmed(*m); finish(); return;
                    case ACLMessage::Performative::FAILURE:
                        outcome_ = Outcome::CancelRefused; handleCancelRefused(*m);   finish(); return;
                    // Réponse qui a croisé le CANCEL : signalée, on attend
                    // toujours la réponse à l'annulation.
                    case ACLMessage::Performative::ACCEPT_PROPOSAL: handleAccept(*m); break;
                    case ACLMessage::Performative::REJECT_PROPOSAL: handleReject(*m); break;
                    default: break;
                    }
                }
                if (now() >= deadline_) {
                    outcome_ = Outcome::TimedOut;
                    handleTimeout();
                    finish();
                    return;
                }
                blockUntil(deadline_);
                return;
            }

            case State::DONE:
                return;
            }
        }
    }

    bool done() override { return done_; }

private:
    void ensureClaimed() {
        if (claimed_) return;
        claimed_ = true;
        claim(messaging::MessageTemplate::conversationReplies(conv_id_, {ACLMessage::Performative::PROPOSE}));
    }
    void finish() {
        done_  = true;
        state_ = State::DONE;
        releaseInbox();
        sub_.close();
    }

    enum class State { SEND, WAIT_REPLY, WAIT_CANCEL, DONE };

    std::string my_name_, target_, content_, ontology_, conv_id_;
    int         timeout_ms_;
    State       state_ = State::SEND;
    Outcome     outcome_ = Outcome::Pending;
    SubConversation sub_;
    bool        done_ = false;
    bool        claimed_ = false;
    bool        cancel_requested_ = false;
    time::TimePoint deadline_{};
};

// -----------------------------------------------------------------------------
// ProposeResponder
// -----------------------------------------------------------------------------

class ProposeResponder : public Behaviour {
public:
    enum class Decision { Accept, Reject, Defer };

    /** Ce que le répondant sait d'une offre quand un CANCEL arrive. */
    enum class Status { Unknown, Pending, Accepted, Rejected };

    /**
     * @param ag       agent propriétaire
     * @param my_name  file du répondant
     * @param tick_ms  attente maximale sans message (0 : attendre un message)
     */
    ProposeResponder(Agent* ag, const std::string& my_name, int tick_ms = 0)
        : Behaviour(ag), my_name_(my_name), tick_ms_(tick_ms)
    {
        listen(my_name_);
    }

    // -- À surcharger --------------------------------------------------------

    /** Décider d'une offre ; Defer : décision ultérieure par respond(). */
    virtual Decision evaluateProposal(const ACLMessage& proposal) = 0;

    /** Contenu de la réponse (ACCEPT ou REJECT) ; vide par défaut. */
    virtual std::string replyContent(const ACLMessage& /*proposal*/, bool /*accept*/) { return ""; }

    /**
     * Un CANCEL arrive pour une offre dans l'état <s>.
     * @return vrai pour confirmer (INFORM), faux pour refuser (FAILURE).
     * Par défaut : refusé si l'offre a déjà été acceptée.
     */
    virtual bool handleCancel(const ACLMessage& /*cancel*/, Status s) {
        return s != Status::Accepted;
    }

    /**
     * L'échéance :reply-by d'une offre différée est passée sans décision :
     * l'offre n'est plus en attente, aucune réponse n'est envoyée, et un
     * respond() tardif rend faux.
     */
    virtual void handleExpired(const ACLMessage& /*proposal*/) {}

    // -- Décision différée ---------------------------------------------------

    /**
     * Répond à une offre différée. À appeler depuis un behaviour du même
     * agent (même thread).
     * @return faux si l'offre n'est plus en attente (annulée, déjà répondue)
     */
    bool respond(const std::string& conversation_id, bool accept,
                 const std::string& content = "")
    {
        auto it = pending_.find(conversation_id);
        if (it == pending_.end()) return false;
        ACLMessage proposal = it->second;
        pending_.erase(it);
        expiries_.erase(conversation_id);
        reply(proposal, accept, content);
        return true;
    }

    /** Offres en attente de décision. */
    std::size_t pendingCount() const { return pending_.size(); }

    // -- Behaviour -----------------------------------------------------------

    void onStart() override { ensureClaimed(); }

    void action() override {
        ensureClaimed();
        expire();
        auto m = receive();
        if (!m) {
            // Réveil au rythme de tick_ms, et à la prochaine échéance.
            std::optional<time::TimePoint> next;
            if (tick_ms_ > 0) next = now() + std::chrono::milliseconds(tick_ms_);
            for (const auto& e : expiries_)
                if (!next || e.second < *next) next = e.second;
            if (next) blockUntil(*next);
            else      block();
            return;
        }

        const std::string conv = m->getConversationId();
        if (m->getPerformative() == ACLMessage::Performative::PROPOSE) {
            if (answeredNotUnderstood(this_agent, my_name_, *m)) return;
            // Arrivée après son :reply-by : la réponse ne compterait plus.
            if (arrivedTooLate(my_name_, *m, now())) return;
            switch (evaluateProposal(*m)) {
            case Decision::Accept: reply(*m, true,  replyContent(*m, true));  break;
            case Decision::Reject: reply(*m, false, replyContent(*m, false)); break;
            case Decision::Defer:
                pending_[conv] = *m;
                remember(conv, Status::Pending);
                // :reply-by : passé cette échéance, plus personne n'attend la décision.
                if (const auto by = replyDeadline(*m, now())) expiries_[conv] = *by;
                break;
            }
        } else if (m->getPerformative() == ACLMessage::Performative::CANCEL) {
            auto st = status_.count(conv) ? status_[conv] : Status::Unknown;
            const bool ok = handleCancel(*m, st);
            ACLMessage r = m->createReply(ok ? ACLMessage::Performative::INFORM
                                             : ACLMessage::Performative::FAILURE);
            r.setSender(AgentIdentifier{my_name_});
            r.setProtocol(FIPA_PROPOSE);
            sendReply(this_agent, *m, r);
            if (ok) { pending_.erase(conv); expiries_.erase(conv); }
        }
    }

    bool done() override { return false; }

private:
    void reply(const ACLMessage& proposal, bool accept, const std::string& content) {
        ACLMessage r = proposal.createReply(accept ? ACLMessage::Performative::ACCEPT_PROPOSAL
                                                   : ACLMessage::Performative::REJECT_PROPOSAL);
        r.setSender(AgentIdentifier{my_name_});
        r.setProtocol(FIPA_PROPOSE);
        if (!content.empty()) r.setContent(content);
        sendReply(this_agent, proposal, r);
        remember(proposal.getConversationId(), accept ? Status::Accepted : Status::Rejected);
    }

    /** Abandonne les offres différées dont l'échéance est passée. */
    void expire() {
        for (auto it = expiries_.begin(); it != expiries_.end();) {
            if (now() < it->second) { ++it; continue; }
            const std::string conv = it->first;
            it = expiries_.erase(it);
            auto p = pending_.find(conv);
            if (p == pending_.end()) continue;
            const ACLMessage proposal = std::move(p->second);
            pending_.erase(p);
            remember(conv, Status::Rejected);
            LOG_JSON_WARNING("request_expired", {"subject", my_name_},
                     {"from", proposal.getSender().name}, {"conv", conv});
            handleExpired(proposal);
        }
    }

    /** Le CANCEL d'une offre, même sans champ :protocol. */
    static messaging::MessageTemplate cancelRule(const std::string& conv) {
        auto t = messaging::MessageTemplate::conversation(conv);
        t.performatives = {ACLMessage::Performative::CANCEL};
        return t;
    }

    /**
     * Note l'état d'une offre. Les offres déjà répondues ne sont gardées que
     * pour qualifier un CANCEL tardif : au-delà de MAX_ANSWERED, la plus
     * ancienne est oubliée (un CANCEL la trouvera alors Unknown).
     */
    void remember(const std::string& conv, Status st) {
        if (conv.empty()) return;
        if (!status_.count(conv)) claim(cancelRule(conv));
        status_[conv] = st;
        if (st == Status::Pending) return;
        answered_.push_back(conv);
        while (answered_.size() > MAX_ANSWERED) {
            const std::string old = answered_.front();
            answered_.pop_front();
            auto it = status_.find(old);
            // Rouverte depuis (même identifiant, nouvelle offre en attente) : gardée.
            if (it == status_.end() || it->second == Status::Pending) continue;
            if (std::find(answered_.begin(), answered_.end(), old) != answered_.end()) continue;
            status_.erase(it);
            unclaim(cancelRule(old));
        }
    }

    void ensureClaimed() {
        if (claimed_) return;
        claimed_ = true;
        claim(messaging::MessageTemplate::forProtocol(
            FIPA_PROPOSE, {ACLMessage::Performative::PROPOSE, ACLMessage::Performative::CANCEL}));
        // Compatibilité : PROPOSE envoyée sans champ :protocol.
        claim(messaging::MessageTemplate::forPerformatives({ACLMessage::Performative::PROPOSE}));
    }

    std::string my_name_;
    int         tick_ms_;
    bool        claimed_ = false;
    std::map<std::string, ACLMessage> pending_;   // offres différées
    std::map<std::string, Status>     status_;    // état connu de chaque offre
    std::map<std::string, time::TimePoint> expiries_;   // offres différées avec :reply-by
    std::deque<std::string>           answered_;  // offres répondues, de la plus ancienne à la plus récente

public:
    /** Nombre d'offres répondues dont l'état est gardé pour un CANCEL tardif. */
    static constexpr std::size_t MAX_ANSWERED = 1024;
    /** Offres dont l'état est connu (en attente ou répondues). */
    std::size_t knownCount() const { return status_.size(); }
};

} // namespace protocols
} // namespace gagent

#endif /* GAGENT_PROTOCOLS_PROPOSE_HPP_ */
