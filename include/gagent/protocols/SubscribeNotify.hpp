/*
 * SubscribeNotify.hpp — Protocole FIPA Subscribe-Notify (FIPA SC00035H)
 *
 * Deux classes Behaviour réutilisables :
 *
 *   SubscribeInitiator  — s'abonne à un publisher, reçoit les notifications
 *
 *   SubscribeParticipant — reçoit les abonnements, notifie ses subscribers
 *
 * ── Flux FIPA ──────────────────────────────────────────────────────────────
 *
 *  Subscriber          Publisher
 *      │                   │
 *      │── SUBSCRIBE ──────►│   "notifie-moi quand X change"
 *      │                   │
 *      │◄── AGREE ──────────│   accepté
 *      │   (ou REFUSE)      │   refusé → done
 *      │                   │
 *      │             [événement]
 *      │◄── INFORM ─────────│   notification (répétée)
 *      │◄── INFORM ─────────│
 *      │                   │
 *      │── CANCEL ──────────►│   se désabonner (optionnel)
 *      │◄── INFORM ─────────│   confirmation finale
 *
 * ── Usage ──────────────────────────────────────────────────────────────────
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
 * ── Exécution ──────────────────────────────────────────────────────────────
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

#include <string>
#include <vector>
#include <map>
#include <chrono>
#include <iostream>

namespace gagent {
namespace protocols {

// ── SubscribeInitiator ────────────────────────────────────────────────────────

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

    // ── À surcharger ─────────────────────────────────────────────────────────

    /** Appelé à chaque INFORM reçu du publisher. */
    virtual void handleNotify(const ACLMessage& msg) {}

    /** Appelé si le publisher refuse l'abonnement. */
    virtual void handleRefuse(const ACLMessage& msg) {}

    /**
     * Évaluée à chaque réveil (et au plus tard toutes les cancelPollMs()).
     * Retourner true pour envoyer CANCEL et se désabonner.
     */
    virtual bool shouldCancel() { return false; }

    /** Demande le désabonnement (appelable depuis un autre behaviour). */
    void cancel() { cancel_requested_ = true; restart(); }

    /** Période maximale entre deux évaluations de shouldCancel() (0 : aucune). */
    void setCancelPollMs(int ms) { cancel_poll_ms_ = ms; }
    int  cancelPollMs() const    { return cancel_poll_ms_; }

    // ── Behaviour interface ───────────────────────────────────────────────────

    void action() override
    {
        for (;;) {
            switch (state_) {

            case State::SEND_SUBSCRIBE: {
                conv_id_ = makeConversationId(this_agent, "snp", my_name_);
                claim(messaging::MessageTemplate::conversation(conv_id_));

                ACLMessage sub(ACLMessage::Performative::SUBSCRIBE);
                sub.setSender(AgentIdentifier{my_name_});
                sub.setContent(topic_);
                if (!ontology_.empty()) sub.setOntology(ontology_);
                sub.setConversationId(conv_id_);
                sub.setReplyWith("sub-" + conv_id_);
                sub.setProtocol("fipa-subscribe");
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
                }
                if (state_ == State::WAIT_NOTIFY) continue;
                if (now() >= deadline_) {
                    std::cerr << "[SubscribeInitiator] timeout AGREE\n";
                    finish();
                    return;
                }
                blockUntil(deadline_);
                return;
            }

            case State::WAIT_NOTIFY: {
                while (auto opt = receive()) {
                    if (opt->getPerformative() == ACLMessage::Performative::INFORM)
                        handleNotify(*opt);
                }
                if (cancel_requested_ || shouldCancel()) {
                    ACLMessage cancel(ACLMessage::Performative::CANCEL);
                    cancel.setSender(AgentIdentifier{my_name_});
                    cancel.setConversationId(conv_id_);
                    cancel.setProtocol("fipa-subscribe");
                    this_agent->transport().send(publisher_, cancel);
                    deadline_ = now() + std::chrono::milliseconds(2000);
                    state_ = State::WAIT_CANCEL_ACK;
                    continue;
                }
                if (cancel_poll_ms_ > 0) block(std::chrono::milliseconds(cancel_poll_ms_));
                else                     block();
                return;
            }

            case State::WAIT_CANCEL_ACK: {
                if (auto opt = receive()) {
                    if (opt->getPerformative() == ACLMessage::Performative::INFORM)
                        handleNotify(*opt);   // dernier INFORM éventuel
                    finish();
                    return;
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
    std::string conv_id_;
    time::TimePoint deadline_{};
};


// ── SubscribeParticipant ──────────────────────────────────────────────────────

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

    // ── À surcharger ─────────────────────────────────────────────────────────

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

    // ── Interface publique ────────────────────────────────────────────────────

    /**
     * Notifier tous les subscribers actifs.
     * À appeler depuis action() ou depuis un autre behaviour du même agent.
     */
    void notify(const std::string& content,
                const std::string& ontology = "")
    {
        for (auto& [name, sub] : subscribers_) {
            ACLMessage inf(ACLMessage::Performative::INFORM);
            inf.setSender(AgentIdentifier{my_name_});
            inf.setContent(content);
            inf.setConversationId(sub.conv_id);
            inf.setProtocol("fipa-subscribe");
            if (!ontology.empty()) inf.setOntology(ontology);
            this_agent->transport().send(name, inf);
        }
    }

    /** Notifier un seul subscriber. */
    void notifyOne(const std::string& subscriber,
                   const std::string& content,
                   const std::string& ontology = "")
    {
        auto it = subscribers_.find(subscriber);
        if (it == subscribers_.end()) return;
        ACLMessage inf(ACLMessage::Performative::INFORM);
        inf.setSender(AgentIdentifier{my_name_});
        inf.setContent(content);
        inf.setConversationId(it->second.conv_id);
        inf.setProtocol("fipa-subscribe");
        if (!ontology.empty()) inf.setOntology(ontology);
        this_agent->transport().send(subscriber, inf);
    }

    /** Nombre de subscribers actifs. */
    int subscriberCount() const { return (int)subscribers_.size(); }

    // ── Behaviour interface ───────────────────────────────────────────────────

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
            bool accepted = handleSubscribe(msg);
            if (accepted) {
                ACLMessage agree = msg.createReply(ACLMessage::Performative::AGREE);
                agree.setSender(AgentIdentifier{my_name_});
                agree.setProtocol("fipa-subscribe");
                this_agent->transport().send(sender, agree);
                subscribers_[sender] = { msg.getConversationId() };
                // Les messages de cette conversation (CANCEL sans :protocol
                // compris) nous reviennent.
                claim(messaging::MessageTemplate::conversation(msg.getConversationId()));
            } else {
                ACLMessage refuse = msg.createReply(ACLMessage::Performative::REFUSE);
                refuse.setSender(AgentIdentifier{my_name_});
                refuse.setProtocol("fipa-subscribe");
                this_agent->transport().send(sender, refuse);
            }

        } else if (p == ACLMessage::Performative::CANCEL) {
            std::string last = handleCancel(sender);
            if (!last.empty()) {
                ACLMessage inf(ACLMessage::Performative::INFORM);
                inf.setSender(AgentIdentifier{my_name_});
                inf.setContent(last);
                inf.setConversationId(msg.getConversationId());
                inf.setProtocol("fipa-subscribe");
                this_agent->transport().send(sender, inf);
            }
            auto it = subscribers_.find(sender);
            if (it != subscribers_.end()) {
                unclaim(messaging::MessageTemplate::conversation(it->second.conv_id));
                subscribers_.erase(it);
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

    struct Subscription { std::string conv_id; };

    std::string my_name_;
    int         poll_ms_;
    bool        claimed_ = false;
    std::map<std::string, Subscription> subscribers_;
};

} // namespace protocols
} // namespace gagent

#endif /* GAGENT_PROTOCOLS_SUBSCRIBENOTIFY_HPP_ */
