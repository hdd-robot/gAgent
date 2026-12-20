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
 *  Annulation (méta-protocole FIPA Cancel), tant que le résultat n'est pas là :
 *      |-- CANCEL --------->|
 *      |<-- INFORM ---------|   annulation confirmée (:in-reply-to du CANCEL)
 *      |   (ou FAILURE)     |   annulation refusée : le résultat viendra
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
 * -- Tâche longue : réponse différée et annulation ---------------------------
 *
 *  class Travailleur : public RequestParticipant {
 *      Decision decide(const ACLMessage&) override { return Decision::Defer; }
 *      // AGREE est parti : lancer le travail, sans bloquer.
 *      void handleDeferred(const ACLMessage& req) override { demarrer(req); }
 *      // Vrai : le travail va s'arrêter, confirmCancel() suivra.
 *      bool handleCancel(const ACLMessage& c) override {
 *          arreter(c.getConversationId());
 *          return confirmCancel(c.getConversationId());
 *      }
 *  };
 *  // à la fin du travail, depuis n'importe quel thread :
 *  travailleur->respond(conversation_id, resultat);
 *
 *  Entre-temps l'agent sert les autres REQUEST. Côté initiateur, cancel()
 *  envoie le CANCEL ; l'issue arrive par handleCancelConfirmed(),
 *  handleCancelRefused() (la demande continue) ou handleTimeout(). Si le
 *  résultat croise le CANCEL, c'est lui qui compte : handleInform().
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
#include <gagent/protocols/SubConversations.hpp>
#include <gagent/protocols/DeferredReplies.hpp>
#include <gagent/protocols/LanguageCheck.hpp>
#include <gagent/protocols/Reply.hpp>
#include <gagent/utils/Logger.hpp>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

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
 * NOT_UNDERSTOOD), après une annulation confirmée, ou après timeout (compté
 * depuis l'envoi, relancé par un AGREE ; depuis l'envoi du CANCEL pendant
 * une annulation, voir setCancelTimeout()).
 */
class RequestInitiator : public Behaviour {
public:
    /**
     * @param ag          Agent propriétaire
     * @param my_name     Nom de cet agent (pour recevoir la réponse)
     * @param target      Nom de l'agent cible
     * @param content     Contenu de la requête
     * @param ontology    Ontologie (optionnel)
     * @param timeout_ms  Timeout d'attente de la première réponse, AGREE
     *                    compris (défaut : 10 s) ; aussi celui de la réponse
     *                    à un CANCEL, sauf setCancelTimeout()
     * @param result_timeout_ms  Timeout du résultat, compté depuis l'AGREE ;
     *                    négatif (défaut) : timeout_ms
     */
    RequestInitiator(Agent* ag,
                     const std::string& my_name,
                     const std::string& target,
                     const std::string& content,
                     const std::string& ontology  = "",
                     int                timeout_ms = 10000,
                     int                result_timeout_ms = -1)
        : RequestInitiator(ag, my_name, target, content, ontology, timeout_ms, result_timeout_ms,
                           Exchange{ACLMessage::Performative::REQUEST, "fipa-request", "req"})
    {}

protected:
    /** Ce qui distingue un protocole de même déroulement (voir Query.hpp). */
    struct Exchange {
        ACLMessage::Performative performative;
        std::string              protocol;
        std::string              id_prefix;
    };

    RequestInitiator(Agent* ag,
                     const std::string& my_name,
                     const std::string& target,
                     const std::string& content,
                     const std::string& ontology,
                     int                timeout_ms,
                     int                result_timeout_ms,
                     Exchange           exchange)
        : Behaviour(ag)
        , my_name_(my_name)
        , target_(target)
        , content_(content)
        , ontology_(ontology)
        , timeout_ms_(timeout_ms)
        , result_timeout_ms_(result_timeout_ms < 0 ? timeout_ms : result_timeout_ms)
        , exchange_(std::move(exchange))
    {
        conv_id_ = makeConversationId(this_agent, exchange_.id_prefix, my_name_);
        listen(my_name_);
    }

public:

    void onStart() override { ensureClaimed(); }

    void action() override {
        ensureClaimed();
        if (state_ == SEND_REQUEST) {
            ACLMessage req(exchange_.performative);
            req.setSender(AgentIdentifier{my_name_});
            req.addReceiver(AgentIdentifier{target_});
            req.setContent(content_);
            req.setConversationId(conv_id_);
            if (!ontology_.empty()) req.setOntology(ontology_);
            req.setProtocol(exchange_.protocol);

            prepareRequest(req);
            // La réponse est aiguillée vers ce behaviour par son
            // conversation-id : il ne peut pas être changé.
            req.setConversationId(conv_id_);

            if (!sendTraced(this_agent, target_, req)) {
                // La demande n'est pas partie : inutile d'attendre le délai.
                handleNotSent(notSentFailure(req, target_));
                finish();
                return;
            }
            // :reply-by, s'il est donné, est le délai de la première réponse.
            deadline_ = replyDeadline(req, now()).value_or(
                now() + std::chrono::milliseconds(timeout_ms_));
            state_ = WAIT_RESPONSE;
        }

        // WAIT_RESPONSE : seuls les messages de notre conversation nous sont
        // aiguillés ; les autres restent dans la boîte pour leur behaviour.
        while (auto opt = receive()) {
            const ACLMessage& msg = *opt;
            if (cancel_sent_ && msg.getInReplyTo() == cancelTag()) {
                // Réponse au CANCEL, et non à la REQUEST.
                if (msg.getPerformative() == ACLMessage::Performative::INFORM) {
                    handleCancelConfirmed(msg);
                    finish();
                    return;
                }
                if (isUnknownConversation(msg)) {
                    // Le participant ne connaît pas cette demande : rien ne viendra.
                    handleCancelUnknown(msg);
                    finish();
                    return;
                }
                cancel_sent_ = false;   // refusée : le résultat viendra
                deadline_ = now() + std::chrono::milliseconds(result_timeout_ms_);
                handleCancelRefused(msg);
                continue;
            }
            switch (msg.getPerformative()) {
            case ACLMessage::Performative::AGREE:
                handleAgree(msg);
                // attendre INFORM/FAILURE : le délai repart de l'AGREE
                if (!cancel_sent_)
                    deadline_ = now() + std::chrono::milliseconds(result_timeout_ms_);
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

        if (cancel_requested_.exchange(false) && !cancel_sent_) {
            ACLMessage c(ACLMessage::Performative::CANCEL);
            c.setSender(AgentIdentifier{my_name_});
            c.addReceiver(AgentIdentifier{target_});
            c.setConversationId(conv_id_);
            c.setReplyWith(cancelTag());
            c.setProtocol(exchange_.protocol);
            if (!ontology_.empty()) c.setOntology(ontology_);
            sendTraced(this_agent, target_, c);
            cancel_sent_ = true;
            deadline_ = now() + std::chrono::milliseconds(
                cancel_timeout_ms_ < 0 ? timeout_ms_ : cancel_timeout_ms_);
        }

        if (now() >= deadline_) {
            handleTimeout();
            finish();
            return;
        }
        blockUntil(deadline_);
    }

    bool done() override { return done_; }

    /**
     * Demande l'annulation : CANCEL part au prochain tour. Thread-safe, tant
     * que le behaviour existe.
     * @return faux si la demande est finie ou déjà en cours d'annulation
     */
    bool cancel() {
        if (done_ || cancel_sent_) return false;
        cancel_requested_ = true;
        restart();
        return true;
    }

    const std::string& conversationId() const { return conv_id_; }

    /**
     * Délai de réponse à un CANCEL, compté depuis son envoi. Arrêter un
     * travail peut prendre plus longtemps que l'accepter : ce délai peut
     * être plus long que timeout_ms, qui continue de repérer vite un agent
     * muet. Négatif (défaut) : timeout_ms. Avant l'envoi du CANCEL.
     */
    void setCancelTimeout(int ms) { cancel_timeout_ms_ = ms; }

    /**
     * Ouvre cette conversation au sein de 'parent' : elle sera annulée avec
     * elle (SubConversations.hpp). Une fois, avant addBehaviour().
     */
    void setParentConversation(const std::string& parent) {
        conv_id_ = sub_.open(this_agent->subConversations(), parent, conv_id_, claimed_,
                             [this] { cancel(); });
    }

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

    /** Appelé en cas de timeout (pas de réponse, à la REQUEST ou au CANCEL). */
    virtual void handleTimeout() {}

    /** L'annulation est confirmée : il n'y aura pas de résultat. */
    virtual void handleCancelConfirmed(const ACLMessage&) {}

    /** L'annulation est refusée : la demande continue, le résultat viendra. */
    virtual void handleCancelRefused(const ACLMessage&) {}

    /**
     * Le participant répond au CANCEL qu'il ne connaît pas cette conversation
     * (FAILURE, (unknown-conversation)) : il n'y aura ni annulation ni
     * résultat, la conversation finit. Par défaut : handleCancelRefused().
     */
    virtual void handleCancelUnknown(const ACLMessage& failure) { handleCancelRefused(failure); }

    /**
     * La demande n'est pas partie (envoi refusé par le transport) : la
     * conversation finit tout de suite. `failure` est un FAILURE fabriqué
     * sur place, contenu `(not-sent <destinataire>)`. Par défaut :
     * handleFailure().
     */
    virtual void handleNotSent(const ACLMessage& failure) { handleFailure(failure); }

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
        claim(messaging::MessageTemplate::conversationReplies(conv_id_, {exchange_.performative}));
    }

    /** Termine le behaviour et libère la conversation. */
    void finish() {
        done_ = true;
        releaseInbox();
        sub_.close();
    }

    std::string my_name_;
    std::string target_;
    std::string content_;
    std::string ontology_;
    std::string conv_id_;
    int         timeout_ms_;
    int         result_timeout_ms_;
    int         cancel_timeout_ms_ = -1;

private:
    Exchange    exchange_;
    std::string cancelTag() const { return "cancel-" + conv_id_; }

    enum State { SEND_REQUEST, WAIT_RESPONSE };
    State             state_ = SEND_REQUEST;
    SubConversation   sub_;
    bool              claimed_ = false;
    std::atomic<bool> done_{false};
    std::atomic<bool> cancel_requested_{false};
    std::atomic<bool> cancel_sent_{false};
    time::TimePoint deadline_{};
};

// -----------------------------------------------------------------------------
// RequestParticipant
// -----------------------------------------------------------------------------

/**
 * @brief Côté participant du protocole FIPA Request.
 *
 * Reçoit les REQUEST entrantes, appelle handleRequest() pour construire
 * la réponse, et la renvoie à l'initiateur. Une demande longue peut être
 * différée (decide()) : AGREE part tout de suite, la réponse viendra par
 * respond(), et un CANCEL peut l'interrompre.
 *
 * Tourne indéfiniment (done() retourne toujours false).
 */
class RequestParticipant : public Behaviour {
public:
    enum class Decision {
        Reply,   ///< handleRequest() rend la réponse tout de suite
        Defer,   ///< AGREE maintenant, réponse plus tard par respond()
    };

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
        : RequestParticipant(ag, my_name, tick_ms, "fipa-request",
                             {ACLMessage::Performative::REQUEST})
    {}

protected:
    /** Protocole de même déroulement, ouvert par d'autres performatives (Query.hpp). */
    RequestParticipant(Agent* ag, const std::string& my_name, int tick_ms,
                       std::string protocol, std::vector<ACLMessage::Performative> opening)
        : Behaviour(ag)
        , my_name_(my_name)
        , tick_ms_(tick_ms)
        , protocol_(std::move(protocol))
        , opening_(std::move(opening))
    {
        listen(my_name_);
    }

public:

    void onStart() override { ensureClaimed(); }

    void action() override {
        ensureClaimed();
        sendReady();
        expire();
        auto opt = receive();
        if (!opt) {
            // Réveil au rythme de tick_ms, et à la prochaine échéance.
            std::optional<time::TimePoint> next;
            if (tick_ms_ > 0) next = now() + std::chrono::milliseconds(tick_ms_);
            for (const auto& e : expiries_)
                if (!next || e.second.first < *next) next = e.second.first;
            if (next) blockUntil(*next);
            else      block();
            return;
        }
        const ACLMessage& msg = *opt;
        if (msg.getPerformative() == ACLMessage::Performative::CANCEL) {
            onCancel(msg);
            return;
        }
        if (std::find(opening_.begin(), opening_.end(), msg.getPerformative()) == opening_.end())
            return;
        if (answeredNotUnderstood(this_agent, my_name_, msg)) return;

        // Ouverte avant decide() : le travail lancé par decide() ou
        // handleDeferred() peut finir avant leur retour.
        const std::string conv = msg.getConversationId();
        recent_.add(conv);
        const bool opened = !conv.empty() && deferred_.open(msg);
        if (!conv.empty() && !opened) {
            LOG_JSON("request_duplicate", {"subject", my_name_}, {"conv", conv});
            return;   // déjà en cours : sa réponse viendra
        }
        if (decide(msg) == Decision::Defer) {
            if (!opened) {   // sans conversation-id, rien ne relierait la réponse
                ACLMessage refuse = msg.createReply(ACLMessage::Performative::REFUSE);
                refuse.setSender(AgentIdentifier{my_name_});
                refuse.setContent("conversation-id manquant");
                sendReply(this_agent, msg, refuse);
                return;
            }
            // Le CANCEL nous revient, même avec plusieurs participants.
            claim(messaging::MessageTemplate::conversation(conv));
            ACLMessage agree = msg.createReply(ACLMessage::Performative::AGREE);
            agree.setSender(AgentIdentifier{my_name_});
            sendReply(this_agent, msg, agree);
            // :reply-by : passé cette échéance, plus personne n'attend la réponse.
            if (const auto by = replyDeadline(msg, now())) expiries_[conv] = {*by, msg};
            handleDeferred(msg);
            return;
        }
        if (opened) deferred_.forget(conv);

        // FIPA SC00026H §3.4 : si le traitement est long, envoyer AGREE d'abord.
        // L'initiateur recevra AGREE puis INFORM/REFUSE/FAILURE plus tard.
        if (prepareAgree(msg)) {
            ACLMessage agree = msg.createReply(ACLMessage::Performative::AGREE);
            agree.setSender(AgentIdentifier{my_name_});
            sendReply(this_agent, msg, agree);
        }

        ACLMessage response = handleRequest(msg);

        // S'assurer que la réponse est bien adressée à l'expéditeur, ou aux
        // agents de :reply-to
        if (response.getReceivers().empty()) {
            for (auto& a : msg.replyDestinations()) response.addReceiver(std::move(a));
        }
        if (response.getSender().name.empty()) {
            response.setSender(AgentIdentifier{my_name_});
        }
        if (response.getConversationId().empty()) {
            response.setConversationId(msg.getConversationId());
        }

        sendReply(this_agent, msg, response);
    }

    bool done() override { return false; }

    // -- Réponse différée ----------------------------------------------------

    /**
     * Réponse finale d'une demande différée (INFORM, REFUSE ou FAILURE).
     * Thread-safe, tant que le behaviour existe. En simulation, une tâche de
     * runAsync() s'exécute sur place : appeler respond() quand son résultat
     * est prêt (AsyncResult::ready()), pas depuis la tâche.
     * @return faux si la demande n'attend pas (ou plus) de réponse
     */
    bool respond(const std::string& conversation_id, ACLMessage reply) {
        if (!deferred_.respond(conversation_id, std::move(reply))) return false;
        restart();
        return true;
    }

    /**
     * Confirme une annulation demandée par CANCEL : le travail est arrêté.
     * Thread-safe. Remplace respond() pour cette demande.
     * @return faux si aucun CANCEL n'attend de réponse
     */
    bool confirmCancel(const std::string& conversation_id,
                       const std::string& content = "cancelled") {
        if (!deferred_.confirmCancel(conversation_id, content)) return false;
        restart();
        return true;
    }

    /**
     * À rendre depuis handleCancel() quand le travail est confié à des
     * conversations filles de cette demande : les annule, et confirme quand
     * elles sont toutes finies. Si leur résultat arrive quand même et que
     * respond() est appelé, c'est lui qui compte. Thread de l'agent.
     */
    bool cascadeCancel(const ACLMessage& cancel) {
        const std::string conv = cancel.getConversationId();
        this_agent->subConversations()->cancel(conv, [this, conv] { confirmCancel(conv); });
        return true;
    }

    /** Demandes différées dont la réponse n'est pas encore partie. */
    std::size_t pendingCount() const { return deferred_.size(); }

    // -- Callbacks à surcharger ----------------------------------------------

    /** Répondre tout de suite (défaut) ou plus tard ; appelé à chaque REQUEST. */
    virtual Decision decide(const ACLMessage& /*req*/) { return Decision::Reply; }

    /** Demande différée, AGREE envoyé : lancer le travail sans bloquer. */
    virtual void handleDeferred(const ACLMessage& /*req*/) {}

    /**
     * CANCEL d'une demande différée encore en attente.
     * @return vrai si le travail va s'arrêter : confirmCancel() doit suivre,
     *         ici ou plus tard (ou respond() s'il a fini entre-temps) ;
     *         faux (défaut) : annulation refusée (FAILURE), le travail
     *         continue et sa réponse viendra par respond().
     */
    virtual bool handleCancel(const ACLMessage& /*cancel*/) { return false; }

    /**
     * L'échéance (:reply-by) d'une demande différée est passée sans
     * réponse : la demande est abandonnée, son auteur reçoit FAILURE, contenu
     * (expired), et respond() rendra faux. À l'application d'arrêter le
     * travail.
     */
    virtual void handleExpired(const ACLMessage& /*req*/) {}

    /**
     * Appelé avant handleRequest() (pas pour une demande différée, qui
     * envoie toujours AGREE).
     *
     * Retourner true pour envoyer AGREE immédiatement (traitement long) :
     * l'initiateur sera notifié que la requête est acceptée et attend INFORM.
     * Retourner false (défaut) pour répondre directement sans AGREE.
     */
    virtual bool prepareAgree(const ACLMessage& /*req*/) { return false; }

    /**
     * Traite la requête et retourne la réponse finale (INFORM, REFUSE ou
     * FAILURE). S'exécute sur le thread de l'agent : un traitement long doit
     * être différé (voir decide()).
     */
    virtual ACLMessage handleRequest(const ACLMessage& req) {
        ACLMessage reply = req.createReply(ACLMessage::Performative::INFORM);
        reply.setSender(AgentIdentifier{my_name_});
        return reply;
    }

protected:
    /**
     * Demandes du protocole ; à défaut d'un autre preneur, celles sans champ
     * :protocol aussi. Idempotent.
     */
    void ensureClaimed() {
        if (claimed_) return;
        claimed_ = true;
        auto with_cancel = opening_;
        with_cancel.push_back(ACLMessage::Performative::CANCEL);
        claim(messaging::MessageTemplate::forProtocol(protocol_, with_cancel));
        claim(messaging::MessageTemplate::forPerformatives(opening_));
    }

    std::string my_name_;
    int         tick_ms_;
    bool        claimed_ = false;

private:
    /** Envoie les réponses différées déposées par respond(), confirmCancel(). */
    void sendReady() {
        for (auto& r : deferred_.takeReady()) {
            const std::string conv = r.request.getConversationId();
            unclaim(messaging::MessageTemplate::conversation(conv));
            expiries_.erase(conv);
            // Un résultat va aux agents que la demande désigne ; une
            // annulation confirmée, à celui qui a envoyé le CANCEL.
            if (r.reply.getReceivers().empty())
                for (auto& a : r.to.replyDestinations()) r.reply.addReceiver(std::move(a));
            if (r.reply.getProtocol().empty())  r.reply.setProtocol(r.request.getProtocol());
            r.reply.setSender(AgentIdentifier{my_name_});
            r.reply.setConversationId(conv);
            sendReply(this_agent, r.to, r.reply);
        }
    }

    /** Abandonne les demandes différées dont l'échéance (:reply-by) est passée. */
    void expire() {
        for (auto it = expiries_.begin(); it != expiries_.end();) {
            if (now() < it->second.first) { ++it; continue; }
            const std::string conv = it->first;
            const ACLMessage  req  = std::move(it->second.second);
            it = expiries_.erase(it);
            if (!deferred_.expire(conv)) continue;   // sa réponse est déposée : elle part
            unclaim(messaging::MessageTemplate::conversation(conv));
            LOG_JSON_WARNING("request_expired", {"subject", my_name_}, {"from", req.getSender().name},
                     {"conv", conv});
            sendExpired(this_agent, my_name_, req);
            handleExpired(req);
        }
    }

    void onCancel(const ACLMessage& msg) {
        const std::string conv = msg.getConversationId();
        if (!deferred_.noteCancel(msg)) {
            // Déjà répondue : la réponse a croisé le CANCEL et suffit.
            if (recent_.has(conv)) return;
            // Jamais vue : rien à annuler. Celui qui annule le sait tout de
            // suite, au lieu d'attendre son délai.
            ACLMessage r = msg.createReply(ACLMessage::Performative::FAILURE);
            r.setSender(AgentIdentifier{my_name_});
            r.setContent("(unknown-conversation)");
            sendReply(this_agent, msg, r);
            return;
        }
        if (handleCancel(msg) || !deferred_.waiting(conv)) return;
        ACLMessage r = msg.createReply(ACLMessage::Performative::FAILURE);
        r.setSender(AgentIdentifier{my_name_});
        sendReply(this_agent, msg, r);
    }

    std::string                           protocol_;
    std::vector<ACLMessage::Performative> opening_;   // performatives d'une demande
    DeferredReplies deferred_;
    RecentConversations recent_;   // pour un CANCEL sans demande en cours
    // Demandes différées qui portent une échéance : conversation -> (échéance, demande).
    std::map<std::string, std::pair<time::TimePoint, ACLMessage>> expiries_;
};

} // namespace protocols
} // namespace gagent

#endif /* GAGENT_REQUEST_HPP_ */
