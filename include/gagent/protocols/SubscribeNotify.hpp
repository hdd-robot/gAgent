/*
 * SubscribeNotify.hpp - Protocole FIPA Subscribe-Notify (FIPA SC00035H)
 *
 * Deux classes Behaviour réutilisables :
 *
 *   SubscribeInitiator  - s'abonne à un publisher, reçoit les notifications
 *
 *   SubscribeParticipant - reçoit les abonnements, notifie ses subscribers
 *
 * -- Flux FIPA --------------------------------------------------------------
 *
 *  Subscriber          Publisher
 *      |                   |
 *      |-- SUBSCRIBE ------>|   "notifie-moi quand X change"
 *      |                   |
 *      |<-- AGREE ----------|   accepté
 *      |   (ou REFUSE)      |   refusé > done
 *      |                   |
 *      |             [événement]
 *      |<-- INFORM ---------|   notification (répétée)
 *      |<-- INFORM ---------|
 *      |                   |
 *      |-- CANCEL ---------->|   se désabonner (optionnel)
 *      |<-- INFORM ---------|   confirmation finale
 *
 * -- Usage ------------------------------------------------------------------
 *
 *  // Subscriber
 *  class MonSubscriber : public SubscribeInitiator {
 *  public:
 *      MonSubscriber(Agent* ag, const std::string& my_name,
 *                   const std::string& publisher)
 *          : SubscribeInitiator(ag, my_name, publisher,
 *                               "temperature",   // sujet
 *                               "sensors")       // ontologie
 *      {}
 *
 *      void handleNotify(const ACLMessage& msg) override {
 *          std::cout << "Notification : " << msg.getContent() << "\n";
 *      }
 *      void handleRefuse(const ACLMessage& msg) override {
 *          std::cout << "Refusé : " << msg.getContent() << "\n";
 *      }
 *  };
 *
 *  // Publisher
 *  class MonPublisher : public SubscribeParticipant {
 *  public:
 *      MonPublisher(Agent* ag, const std::string& my_name)
 *          : SubscribeParticipant(ag, my_name) {}
 *
 *      bool handleSubscribe(const ACLMessage& sub) override {
 *          return true;  // accepter tous les abonnements
 *      }
 *
 *      // Appeler notify("nouvelle valeur") quand l'état change
 *  };
 *
 * -- Exécution --------------------------------------------------------------
 *
 *  Behaviours coopératifs. Le subscriber est réveillé par chaque INFORM de
 *  sa conversation ; shouldCancel() est évaluée à chaque réveil, et au plus
 *  tard toutes les cancelPollMs() (300 ms par défaut, 0 pour désactiver) ;
 *  cancel() permet à un autre behaviour de demander le désabonnement.
 *  notify() s'appelle depuis n'importe quel behaviour du même agent : ils
 *  s'exécutent sur le même thread, la table des abonnés n'a pas de course.
 */

#ifndef GAGENT_PROTOCOLS_SUBSCRIBENOTIFY_HPP_
#define GAGENT_PROTOCOLS_SUBSCRIBENOTIFY_HPP_

#include <gagent/core/Behaviour.hpp>
#include <gagent/messaging/ACLMessage.hpp>
#include <gagent/messaging/AgentIdentifier.hpp>
#include <gagent/messaging/Mailbox.hpp>
#include <gagent/protocols/ConversationId.hpp>
#include <gagent/protocols/LanguageCheck.hpp>
#include <gagent/protocols/Reply.hpp>
#include <gagent/protocols/SubConversations.hpp>

#include <string>
#include <map>
#include <vector>
#include <set>
#include <utility>
#include <chrono>
#include <iostream>

namespace gagent {
namespace protocols {

// -- SubscribeInitiator --------------------------------------------------------

class SubscribeInitiator : public Behaviour {
public:
    /**
     * @param ag            pointeur vers l'agent
     * @param my_name       nom de la file de cet agent
     * @param publisher     nom de l'agent publisher à qui s'abonner
     * @param topic         contenu du SUBSCRIBE (sujet / filtre)
     * @param ontology      ontologie (optionnel)
     * @param agree_timeout délai max pour recevoir le AGREE (ms)
     */
    SubscribeInitiator(Agent*             ag,
                       const std::string& my_name,
                       const std::string& publisher,
                       const std::string& topic          = "",
                       const std::string& ontology       = "",
                       int                agree_timeout  = 5000)
        : Behaviour(ag)
        , my_name_(my_name)
        , publisher_(publisher)
        , topic_(topic)
        , ontology_(ontology)
        , agree_timeout_(agree_timeout)
    {
        listen(my_name_);
    }

    // -- À surcharger ---------------------------------------------------------

    /** Appelé à chaque INFORM reçu du publisher. */
    virtual void handleNotify(const ACLMessage& msg) {}

    /**
     * Appelé juste avant l'envoi du SUBSCRIBE, déjà rempli : pour compléter
     * ou changer un champ, par exemple sub.setLanguage("fipa-sl"). Le
     * conversation-id est remis après l'appel.
     */
    virtual void prepareSubscribe(ACLMessage& /*sub*/) {}

    /** Appelé si le publisher refuse l'abonnement. */
    virtual void handleRefuse(const ACLMessage& msg) {}

    /**
     * Appelé si le publisher répond FAILURE, à la place de l'AGREE ou plus
     * tard : il n'y aura pas, ou plus, de notification. L'abonnement finit.
     */
    virtual void handleFailure(const ACLMessage& /*msg*/) {}

    /**
     * Évaluée à chaque réveil (et au plus tard toutes les cancelPollMs()).
     * Retourner true pour envoyer CANCEL et se désabonner.
     */
    virtual bool shouldCancel() { return false; }

    /** Demande le désabonnement (appelable depuis un autre behaviour). */
    void cancel() { cancel_requested_ = true; restart(); }

    /** Vide avant l'envoi du SUBSCRIBE, sauf après setParentConversation(). */
    const std::string& conversationId() const { return conv_id_; }

    /**
     * Ouvre cette conversation au sein de 'parent' : elle sera annulée avec
     * elle (SubConversations.hpp). Une fois, avant addBehaviour().
     */
    void setParentConversation(const std::string& parent) {
        conv_id_ = sub_.open(this_agent->subConversations(), parent, makeConversationId(this_agent, "snp", my_name_), !conv_id_.empty(),
                             [this] { cancel(); });
    }

    /** Période maximale entre deux évaluations de shouldCancel() (0 : aucune). */
    void setCancelPollMs(int ms) { cancel_poll_ms_ = ms; }
    int  cancelPollMs() const    { return cancel_poll_ms_; }

    // -- Behaviour interface ---------------------------------------------------

    void action() override
    {
        for (;;) {
            switch (state_) {

            case State::SEND_SUBSCRIBE: {
                if (conv_id_.empty()) conv_id_ = makeConversationId(this_agent, "snp", my_name_);
                claim(messaging::MessageTemplate::conversationReplies(conv_id_, {ACLMessage::Performative::SUBSCRIBE}));

                ACLMessage sub(ACLMessage::Performative::SUBSCRIBE);
                sub.setSender(AgentIdentifier{my_name_});
                sub.addReceiver(AgentIdentifier{publisher_});
                sub.setContent(topic_);
                if (!ontology_.empty()) sub.setOntology(ontology_);
                sub.setConversationId(conv_id_);
                sub.setReplyWith("sub-" + conv_id_);
                sub.setProtocol("fipa-subscribe");
                prepareSubscribe(sub);
                // Les notifications reviennent par ce conversation-id.
                sub.setConversationId(conv_id_);
                this_agent->transport().send(publisher_, sub);

                deadline_ = now() + std::chrono::milliseconds(agree_timeout_);
                state_ = State::WAIT_AGREE;
                continue;
            }

            case State::WAIT_AGREE: {
                while (auto opt = receive()) {
                    auto p = opt->getPerformative();
                    if (p == ACLMessage::Performative::AGREE) {
                        state_ = State::WAIT_NOTIFY;
                        break;
                    }
                    if (p == ACLMessage::Performative::REFUSE ||
                        p == ACLMessage::Performative::NOT_UNDERSTOOD) {
                        handleRefuse(*opt);
                        finish();
                        return;
                    }
                    if (p == ACLMessage::Performative::FAILURE) {
                        handleFailure(*opt);
                        finish();
                        return;
                    }
                    // Une notification arrivée avant l'AGREE est gardée.
                    if (p == ACLMessage::Performative::INFORM) early_.push_back(*opt);
                }
                if (state_ == State::WAIT_NOTIFY) {
                    for (const auto& m : early_) handleNotify(m);
                    early_.clear();
                    continue;
                }
                if (now() >= deadline_) {
                    std::cerr << "[SubscribeInitiator] timeout AGREE\n";
                    // Le publisher a peut-être pris l'abonnement : CANCEL,
                    // pour qu'il ne notifie pas dans le vide.
                    early_.clear();
                    abandoned_ = true;
                    sendCancel();
                    continue;
                }
                blockUntil(deadline_);
                return;
            }

            case State::WAIT_NOTIFY: {
                while (auto opt = receive()) {
                    const auto p = opt->getPerformative();
                    if (p == ACLMessage::Performative::INFORM) {
                        handleNotify(*opt);
                    } else if (p == ACLMessage::Performative::FAILURE) {
                        handleFailure(*opt);   // l'abonnement est rompu
                        finish();
                        return;
                    }
                }
                if (cancel_requested_ || shouldCancel()) {
                    sendCancel();
                    continue;
                }
                if (cancel_poll_ms_ > 0) block(std::chrono::milliseconds(cancel_poll_ms_));
                else                     block();
                return;
            }

            case State::WAIT_CANCEL_ACK: {
                while (auto opt = receive()) {
                    const bool inform = opt->getPerformative() == ACLMessage::Performative::INFORM;
                    if (opt->getInReplyTo() == cancelTag()) {   // la confirmation
                        // Son contenu, s'il y en a un, est le dernier message du publisher.
                        if (inform && !abandoned_ && !opt->getContent().empty()) handleNotify(*opt);
                        finish();
                        return;
                    }
                    // Une notification qui a croisé le CANCEL.
                    if (inform && !abandoned_) handleNotify(*opt);
                }
                if (now() >= deadline_) { finish(); return; }
                blockUntil(deadline_);
                return;
            }
            }
        }
    }

    bool done() override { return done_; }

private:
    void finish() {
        done_ = true;
        releaseInbox();
        sub_.close();
    }

    std::string cancelTag() const { return "cancel-" + conv_id_; }

    void sendCancel() {
        ACLMessage cancel(ACLMessage::Performative::CANCEL);
        cancel.setSender(AgentIdentifier{my_name_});
        cancel.addReceiver(AgentIdentifier{publisher_});
        cancel.setConversationId(conv_id_);
        cancel.setReplyWith(cancelTag());
        cancel.setProtocol("fipa-subscribe");
        this_agent->transport().send(publisher_, cancel);
        deadline_ = now() + std::chrono::milliseconds(2000);
        state_ = State::WAIT_CANCEL_ACK;
    }

    enum class State { SEND_SUBSCRIBE, WAIT_AGREE, WAIT_NOTIFY, WAIT_CANCEL_ACK };

    std::string my_name_;
    std::string publisher_;
    std::string topic_;
    std::string ontology_;
    int         agree_timeout_;
    int         cancel_poll_ms_ = 300;

    State  state_   = State::SEND_SUBSCRIBE;
    bool   done_    = false;
    bool   cancel_requested_ = false;
    bool   abandoned_        = false;   // CANCEL envoyé faute d'AGREE : plus rien n'est signalé
    std::string conv_id_;
    SubConversation sub_;
    time::TimePoint deadline_{};
    std::vector<ACLMessage> early_;     // notifications reçues avant l'AGREE
};


// -- SubscribeParticipant ------------------------------------------------------

class SubscribeParticipant : public Behaviour {
public:
    /**
     * @param ag         pointeur vers l'agent
     * @param my_name    nom de la file de cet agent
     * @param poll_ms    attente maximale sans message (ms) : action() est
     *                   rappelée au moins à ce rythme, ce dont dépendent les
     *                   sous-classes qui publient depuis action()
     */
    SubscribeParticipant(Agent*             ag,
                         const std::string& my_name,
                         int                poll_ms = 200)
        : Behaviour(ag)
        , my_name_(my_name)
        , poll_ms_(poll_ms)
    {
        listen(my_name_);
    }

    // -- À surcharger ---------------------------------------------------------

    /**
     * Appelé quand un SUBSCRIBE arrive.
     * @return true pour accepter (AGREE), false pour refuser (REFUSE)
     */
    virtual bool handleSubscribe(const ACLMessage& msg) { return true; }

    /**
     * Appelé quand un subscriber envoie CANCEL.
     * Permet de faire un dernier INFORM avant de supprimer l'abonnement.
     * @return contenu du dernier INFORM (vide = pas de dernier message)
     */
    virtual std::string handleCancel(const std::string& subscriber) { return ""; }

    // -- Interface publique ----------------------------------------------------

    /**
     * Notifier tous les subscribers actifs.
     * À appeler depuis action() ou depuis un autre behaviour du même agent.
     */
    void notify(const std::string& content,
                const std::string& ontology = "",
                const std::string& language = "")
    {
        for (const auto& sub : subscriptions_)
            sendInform(sub.first, sub.second, content, ontology, language);
    }

    /** Notifier un seul subscriber (toutes ses souscriptions). */
    void notifyOne(const std::string& subscriber,
                   const std::string& content,
                   const std::string& ontology = "",
                   const std::string& language = "")
    {
        for (const auto& sub : subscriptions_)
            if (sub.first == subscriber)
                sendInform(sub.first, sub.second, content, ontology, language);
    }

    /** Nombre d'abonnements actifs (un agent peut en avoir plusieurs). */
    int subscriberCount() const { return (int)subscriptions_.size(); }

    // -- Behaviour interface ---------------------------------------------------

    void onStart() override { ensureClaimed(); }

    void action() override
    {
        ensureClaimed();
        auto opt = receive();
        if (!opt) {
            if (poll_ms_ > 0) block(std::chrono::milliseconds(poll_ms_));
            else              block();
            return;
        }

        auto& msg = *opt;
        auto  p   = msg.getPerformative();
        std::string sender = msg.getSender().name;

        if (p == ACLMessage::Performative::SUBSCRIBE) {
            if (answeredNotUnderstood(this_agent, my_name_, msg)) return;
            if (msg.getConversationId().empty()) {
                // Rien ne relierait les notifications à cet abonnement, ni
                // son CANCEL à lui seul.
                ACLMessage refuse = msg.createReply(ACLMessage::Performative::REFUSE);
                refuse.setSender(AgentIdentifier{my_name_});
                refuse.setProtocol("fipa-subscribe");
                refuse.setContent("conversation-id manquant");
                sendReply(this_agent, msg, refuse);
                return;
            }
            // Arrivé après son :reply-by : l'abonné n'attend plus l'accord.
            if (arrivedTooLate(my_name_, msg, now())) return;
            bool accepted = handleSubscribe(msg);
            if (accepted) {
                ACLMessage agree = msg.createReply(ACLMessage::Performative::AGREE);
                agree.setSender(AgentIdentifier{my_name_});
                agree.setProtocol("fipa-subscribe");
                sendReply(this_agent, msg, agree);
                dropStale(sender, msg.getConversationId());
                subscriptions_.insert({sender, msg.getConversationId()});
                // :reply-to : les notifications vont aux agents désignés.
                if (!msg.getReplyTo().empty())
                    notify_to_[{sender, msg.getConversationId()}] = replyNames(msg);
                else
                    notify_to_.erase({sender, msg.getConversationId()});
                // Les messages de cette conversation (CANCEL sans :protocol
                // compris) nous reviennent.
                claim(messaging::MessageTemplate::conversation(msg.getConversationId()));
            } else {
                ACLMessage refuse = msg.createReply(ACLMessage::Performative::REFUSE);
                refuse.setSender(AgentIdentifier{my_name_});
                refuse.setProtocol("fipa-subscribe");
                sendReply(this_agent, msg, refuse);
            }

        } else if (p == ACLMessage::Performative::CANCEL) {
            // Le CANCEL est toujours confirmé (INFORM, :in-reply-to du
            // CANCEL) ; le contenu est le dernier message de handleCancel(),
            // s'il y en a un.
            std::string last = handleCancel(sender);
            ACLMessage inf = msg.createReply(ACLMessage::Performative::INFORM);
            inf.setSender(AgentIdentifier{my_name_});
            inf.setContent(last);
            inf.setProtocol("fipa-subscribe");
            sendReply(this_agent, msg, inf);
            // Sans conversation-id : tous les abonnements de cet agent.
            const std::string conv = msg.getConversationId();
            for (auto it = subscriptions_.begin(); it != subscriptions_.end(); ) {
                if (it->first == sender && (conv.empty() || it->second == conv)) it = drop(it);
                else ++it;
            }
        }
    }

    bool done() override { return false; }  // publisher tourne indéfiniment

private:
    void ensureClaimed() {
        if (claimed_) return;
        claimed_ = true;
        claim(messaging::MessageTemplate::forProtocol(
            "fipa-subscribe", {ACLMessage::Performative::SUBSCRIBE,
                               ACLMessage::Performative::CANCEL}));
        // Compatibilité : SUBSCRIBE envoyé sans champ :protocol.
        claim(messaging::MessageTemplate::forPerformatives(
            {ACLMessage::Performative::SUBSCRIBE}));
    }

    /** (abonné, conversation) : trié, donc envois dans un ordre reproductible. */
    using Subscriptions = std::set<std::pair<std::string, std::string>>;

    void sendInform(const std::string& to, const std::string& conv,
                    const std::string& content, const std::string& ontology,
                    const std::string& language)
    {
        ACLMessage inf(ACLMessage::Performative::INFORM);
        inf.setSender(AgentIdentifier{my_name_});
        inf.setContent(content);
        inf.setConversationId(conv);
        inf.setProtocol("fipa-subscribe");
        if (!ontology.empty()) inf.setOntology(ontology);
        if (!language.empty()) inf.setLanguage(language);
        auto designated = notify_to_.find({to, conv});
        if (designated == notify_to_.end()) this_agent->transport().send(to, inf);
        else                                sendTo(this_agent, designated->second, inf);
    }

    Subscriptions::iterator drop(Subscriptions::iterator it) {
        unclaim(messaging::MessageTemplate::conversation(it->second));
        notify_to_.erase(*it);
        return subscriptions_.erase(it);
    }

    /**
     * Un agent relancé se réabonne sans avoir annulé : ses abonnements d'une
     * vie précédente sont retirés. Ceux de la même vie sont gardés.
     */
    void dropStale(const std::string& sender, const std::string& conv) {
        const std::string origin = conversationOrigin(conv);
        for (auto it = subscriptions_.begin(); it != subscriptions_.end(); ) {
            if (it->first == sender && conversationOrigin(it->second) != origin) it = drop(it);
            else ++it;
        }
    }

    std::string my_name_;
    int         poll_ms_;
    bool        claimed_ = false;
    Subscriptions subscriptions_;
    /** Abonnements pris avec :reply-to : les agents à notifier. */
    std::map<std::pair<std::string, std::string>, std::vector<std::string>> notify_to_;
};

} // namespace protocols
} // namespace gagent

#endif /* GAGENT_PROTOCOLS_SUBSCRIBENOTIFY_HPP_ */
