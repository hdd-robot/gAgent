/*
 * Request.hpp - Protocole FIPA Request (FIPA SC00026H)
 *
 * Deux classes Behaviour réutilisables :
 *
 *   RequestInitiator  - envoie une REQUEST, attend INFORM/REFUSE/FAILURE
 *
 *   RequestParticipant - reçoit les REQUEST, retourne une réponse
 *
 * -- Flux FIPA --------------------------------------------------------------
 *
 *  Initiateur          Participant
 *      |                   |
 *      |-- REQUEST -------->|
 *      |                   |
 *      |<-- AGREE ----------|   (optionnel, si traitement long)
 *      |                   |
 *      |<-- INFORM ---------|   succès
 *      |   (ou REFUSE)      |   refus immédiat
 *      |   (ou FAILURE)     |   échec après AGREE
 *      |   (ou NOT_UNDERSTOOD)|
 *
 * -- Usage ------------------------------------------------------------------
 *
 *  // Initiateur
 *  class MyRequester : public RequestInitiator {
 *  public:
 *      MyRequester(Agent* ag, const std::string& my_name,
 *                  const std::string& target)
 *          : RequestInitiator(ag, my_name, target, "compute-something") {}
 *
 *      void handleInform(const ACLMessage& msg) override {
 *          std::cout << "Résultat : " << msg.getContent() << "\n";
 *      }
 *      void handleRefuse(const ACLMessage& msg) override {
 *          std::cout << "Refusé : " << msg.getContent() << "\n";
 *      }
 *      // Facultatif : compléter la REQUEST avant l'envoi
 *      void prepareRequest(ACLMessage& req) override {
 *          req.setLanguage("scheme");
 *      }
 *  };
 *
 *  // Participant
 *  class MyResponder : public RequestParticipant {
 *  public:
 *      MyResponder(Agent* ag, const std::string& my_name)
 *          : RequestParticipant(ag, my_name) {}
 *
 *      ACLMessage handleRequest(const ACLMessage& req) override {
 *          ACLMessage reply = req.createReply(ACLMessage::Performative::INFORM);
 *          reply.setContent("result : 42");
 *          return reply;
 *      }
 *  };
 *
 *  // Dans setup()
 *  addBehaviour(new MyRequester(this, "alice", "bob"));
 *  addBehaviour(new MyResponder(this, "bob"));
 *
 * -- Exécution --------------------------------------------------------------
 *
 *  Behaviours coopératifs : ils n'attendent jamais dans action(). Les
 *  réponses sont aiguillées par conversation-id vers l'initiateur, les
 *  REQUEST vers le participant ; un agent peut héberger ce protocole à côté
 *  de Contract Net et Subscribe-Notify sous le même nom sans perdre de
 *  message (voir Mailbox.hpp).
 */

#ifndef GAGENT_REQUEST_HPP_
#define GAGENT_REQUEST_HPP_

#include <gagent/core/Behaviour.hpp>
#include <gagent/messaging/ACLMessage.hpp>
#include <gagent/messaging/AgentIdentifier.hpp>
#include <gagent/messaging/Mailbox.hpp>
#include <gagent/protocols/ConversationId.hpp>
#include <chrono>
#include <string>

namespace gagent {
namespace protocols {

// -----------------------------------------------------------------------------
// RequestInitiator
// -----------------------------------------------------------------------------

/**
 * @brief Côté initiateur du protocole FIPA Request.
 *
 * Envoie une REQUEST à un agent cible et attend sa réponse.
 * Termine après réception d'une réponse (INFORM, REFUSE, FAILURE,
 * NOT_UNDERSTOOD) ou après timeout (compté depuis l'envoi, relancé par un
 * AGREE).
 */
class RequestInitiator : public Behaviour {
public:
    /**
     * @param ag          Agent propriétaire
     * @param my_name     Nom de cet agent (pour recevoir la réponse)
     * @param target      Nom de l'agent cible
     * @param content     Contenu de la requête
     * @param ontology    Ontologie (optionnel)
     * @param timeout_ms  Timeout d'attente de la réponse (défaut : 10 s)
     */
    RequestInitiator(Agent* ag,
                     const std::string& my_name,
                     const std::string& target,
                     const std::string& content,
                     const std::string& ontology  = "",
                     int                timeout_ms = 10000)
        : Behaviour(ag)
        , my_name_(my_name)
        , target_(target)
        , content_(content)
        , ontology_(ontology)
        , timeout_ms_(timeout_ms)
    {
        conv_id_ = makeConversationId(this_agent, "req", my_name_);
        listen(my_name_);
    }

    void onStart() override { ensureClaimed(); }

    void action() override {
        ensureClaimed();
        if (state_ == SEND_REQUEST) {
            ACLMessage req(ACLMessage::Performative::REQUEST);
            req.setSender(AgentIdentifier{my_name_});
            req.addReceiver(AgentIdentifier{target_});
            req.setContent(content_);
            req.setConversationId(conv_id_);
            if (!ontology_.empty()) req.setOntology(ontology_);
            req.setProtocol("fipa-request");

            prepareRequest(req);
            // La réponse est aiguillée vers ce behaviour par son
            // conversation-id : il ne peut pas être changé.
            req.setConversationId(conv_id_);

            this_agent->transport().send(target_, req);
            deadline_ = now() + std::chrono::milliseconds(timeout_ms_);
            state_ = WAIT_RESPONSE;
        }

        // WAIT_RESPONSE : seuls les messages de notre conversation nous sont
        // aiguillés ; les autres restent dans la boîte pour leur behaviour.
        while (auto opt = receive()) {
            const ACLMessage& msg = *opt;
            switch (msg.getPerformative()) {
            case ACLMessage::Performative::AGREE:
                handleAgree(msg);
                // attendre INFORM/FAILURE : le délai repart de l'AGREE
                deadline_ = now() + std::chrono::milliseconds(timeout_ms_);
                break;
            case ACLMessage::Performative::INFORM:
                handleInform(msg);         finish(); return;
            case ACLMessage::Performative::REFUSE:
                handleRefuse(msg);         finish(); return;
            case ACLMessage::Performative::FAILURE:
                handleFailure(msg);        finish(); return;
            case ACLMessage::Performative::NOT_UNDERSTOOD:
                handleNotUnderstood(msg);  finish(); return;
            default:
                break;
            }
        }

        if (now() >= deadline_) {
            handleTimeout();
            finish();
            return;
        }
        blockUntil(deadline_);
    }

    bool done() override { return done_; }

    // -- Callbacks à surcharger ----------------------------------------------

    /**
     * Appelé juste avant l'envoi de la REQUEST, déjà remplie (expéditeur,
     * destinataire, contenu, ontologie, protocole) : pour compléter ou
     * changer un champ, par exemple req.setLanguage("scheme"). Le
     * conversation-id est remis après l'appel : la réponse doit revenir à
     * ce behaviour.
     */
    virtual void prepareRequest(ACLMessage& /*req*/) {}

    /** Appelé quand la requête est acceptée (traitement en cours). */
    virtual void handleAgree(const ACLMessage&) {}

    /** Appelé quand la requête aboutit. */
    virtual void handleInform(const ACLMessage&) {}

    /** Appelé quand la requête est refusée. */
    virtual void handleRefuse(const ACLMessage&) {}

    /** Appelé quand la requête a échoué après acceptation. */
    virtual void handleFailure(const ACLMessage&) {}

    /** Appelé quand la requête n'est pas comprise. */
    virtual void handleNotUnderstood(const ACLMessage&) {}

    /** Appelé en cas de timeout (pas de réponse). */
    virtual void handleTimeout() {}

protected:
    /**
     * Réclame la conversation (idempotent) - avant l'envoi : une réponse très
     * rapide nous revient même si elle arrive avant notre premier receive().
     * Aussi appelé par action(), au cas où une sous-classe surcharge
     * onStart() sans appeler la version de base.
     */
    void ensureClaimed() {
        if (claimed_) return;
        claimed_ = true;
        claim(messaging::MessageTemplate::conversation(conv_id_));
    }

    /** Termine le behaviour et libère la conversation. */
    void finish() {
        done_ = true;
        releaseInbox();
    }

    std::string my_name_;
    std::string target_;
    std::string content_;
    std::string ontology_;
    std::string conv_id_;
    int         timeout_ms_;

private:
    enum State { SEND_REQUEST, WAIT_RESPONSE };
    State           state_ = SEND_REQUEST;
    bool            done_  = false;
    bool            claimed_ = false;
    time::TimePoint deadline_{};
};

// -----------------------------------------------------------------------------
// RequestParticipant
// -----------------------------------------------------------------------------

/**
 * @brief Côté participant du protocole FIPA Request.
 *
 * Reçoit les REQUEST entrantes, appelle handleRequest() pour construire
 * la réponse, et la renvoie à l'initiateur.
 *
 * Tourne indéfiniment (done() retourne toujours false).
 */
class RequestParticipant : public Behaviour {
public:
    /**
     * @param ag          Agent propriétaire
     * @param my_name     Nom de cet agent (queue d'écoute)
     * @param tick_ms     Attente maximale sans message (défaut : 500 ms) :
     *                    action() est rappelée au moins à ce rythme, ce dont
     *                    dépendent les sous-classes qui surchargent action().
     */
    RequestParticipant(Agent* ag,
                       const std::string& my_name,
                       int tick_ms = 500)
        : Behaviour(ag)
        , my_name_(my_name)
        , tick_ms_(tick_ms)
    {
        listen(my_name_);
    }

    void onStart() override { ensureClaimed(); }

    void action() override {
        ensureClaimed();
        auto opt = receive();
        if (!opt) {
            if (tick_ms_ > 0) block(std::chrono::milliseconds(tick_ms_));
            else              block();
            return;
        }
        const ACLMessage& msg = *opt;
        if (msg.getPerformative() != ACLMessage::Performative::REQUEST) return;

        const std::string dest = msg.getSender().name;

        // FIPA SC00026H §3.4 : si le traitement est long, envoyer AGREE d'abord.
        // L'initiateur recevra AGREE puis INFORM/REFUSE/FAILURE plus tard.
        if (prepareAgree(msg)) {
            ACLMessage agree = msg.createReply(ACLMessage::Performative::AGREE);
            agree.setSender(AgentIdentifier{my_name_});
            this_agent->transport().send(dest, agree);
        }

        ACLMessage response = handleRequest(msg);

        // S'assurer que la réponse est bien adressée à l'expéditeur
        if (response.getReceivers().empty()) {
            response.addReceiver(msg.getSender());
        }
        if (response.getSender().name.empty()) {
            response.setSender(AgentIdentifier{my_name_});
        }
        if (response.getConversationId().empty()) {
            response.setConversationId(msg.getConversationId());
        }

        this_agent->transport().send(dest, response);
    }

    bool done() override { return false; }

    // -- Callbacks à surcharger ----------------------------------------------

    /**
     * Appelé avant handleRequest().
     *
     * Retourner true pour envoyer AGREE immédiatement (traitement long) :
     * l'initiateur sera notifié que la requête est acceptée et attend INFORM.
     * Retourner false (défaut) pour répondre directement sans AGREE.
     */
    virtual bool prepareAgree(const ACLMessage& /*req*/) { return false; }

    /**
     * Traite la requête et retourne la réponse finale (INFORM, REFUSE ou
     * FAILURE). S'exécute sur le thread de l'agent : un traitement long doit
     * passer par runAsync() dans un behaviour dédié, ou dans un
     * ThreadedBehaviour.
     */
    virtual ACLMessage handleRequest(const ACLMessage& req) {
        ACLMessage reply = req.createReply(ACLMessage::Performative::INFORM);
        reply.setSender(AgentIdentifier{my_name_});
        return reply;
    }

protected:
    /**
     * REQUEST du protocole fipa-request ; à défaut d'un autre preneur, toute
     * REQUEST (envois sans champ :protocol). Idempotent.
     */
    void ensureClaimed() {
        if (claimed_) return;
        claimed_ = true;
        claim(messaging::MessageTemplate::forProtocol(
            "fipa-request", {ACLMessage::Performative::REQUEST}));
        claim(messaging::MessageTemplate::forPerformatives(
            {ACLMessage::Performative::REQUEST}));
    }

    std::string my_name_;
    int         tick_ms_;
    bool        claimed_ = false;
};

} // namespace protocols
} // namespace gagent

#endif /* GAGENT_REQUEST_HPP_ */
