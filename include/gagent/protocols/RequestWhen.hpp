/*
 * RequestWhen.hpp - Protocole FIPA Request-When (FIPA SC00028H)
 *
 * "Fais cette action quand cette condition devient vraie."
 *
 *   RequestWhenInitiator      - envoie un REQUEST_WHEN, attend AGREE puis le résultat
 *   RequestWheneverInitiator  - de même avec REQUEST_WHENEVER : l'action est
 *                               refaite chaque fois que la condition redevient vraie
 *   RequestWhenParticipant    - garde les demandes, surveille leurs conditions,
 *                               fait les actions
 *
 * -- Flux FIPA --------------------------------------------------------------
 *
 *  Initiateur            Participant
 *      |-- REQUEST_WHEN ---->|   (action, condition), en FIPA-SL
 *      |<-- REFUSE ----------|   (ou NOT_UNDERSTOOD)
 *      |<-- AGREE -----------|   la demande est gardée
 *      |                [la condition devient vraie]
 *      |<-- INFORM ----------|   l'action est faite
 *      |   (ou FAILURE)      |   elle a échoué
 *
 *  Avec REQUEST_WHENEVER, la demande reste gardée après chaque INFORM : un
 *  autre suivra quand la condition, redevenue fausse, sera vraie de nouveau.
 *  Elle finit par un FAILURE ou une annulation.
 *
 *  Annulation (méta-protocole FIPA Cancel), comme pour Request :
 *      |-- CANCEL ---------->|
 *      |<-- INFORM ----------|   annulation confirmée (:in-reply-to du CANCEL)
 *      |   (ou FAILURE)      |   refusée : l'action est en cours, son résultat viendra
 *
 * -- Contenu ----------------------------------------------------------------
 *
 *  Deux expressions FIPA-SL, l'action puis la condition :
 *
 *    ((action (agent-identifier :name bob) (ouvrir porte)) (present alice))
 *
 *  requestWhenContent() l'écrit, readRequestWhenContent() le lit (sl::parse).
 *
 * -- Usage ------------------------------------------------------------------
 *
 *  // Initiateur
 *  class Ouvrir : public RequestWhenInitiator {
 *  public:
 *      explicit Ouvrir(Agent* ag)
 *          : RequestWhenInitiator(ag, "alice", "bob",
 *                sl::action(sl::agent(AgentIdentifier{"bob"}),
 *                           sl::function("ouvrir", {sl::symbol("porte")})),
 *                sl::atom("present", {sl::symbol("alice")})) {}
 *      void handleAgree(const ACLMessage&) override    { std::cout << "gardée\n"; }
 *      void handleInform(const ACLMessage& m) override { std::cout << m.getContent() << "\n"; }
 *  };
 *
 *  // Participant
 *  class Portier : public RequestWhenParticipant {
 *  public:
 *      Portier(Agent* ag) : RequestWhenParticipant(ag, "bob") {}
 *      bool conditionHolds(const ACLMessage&, const sl::Node& condition) override {
 *          return faits_.count(sl::print(condition)) != 0;
 *      }
 *      void performAction(const ACLMessage& req, const sl::Node& action) override {
 *          ouvrir();
 *          respond(req.getConversationId(), informDone(action));
 *      }
 *      void apprend(const std::string& fait) { faits_.insert(fait); conditionChanged(); }
 *  private:
 *      std::set<std::string> faits_;
 *  };
 *
 * -- Surveiller la condition -------------------------------------------------
 *
 *  conditionHolds() est appelée à l'acceptation de la demande, puis toutes les
 *  poll_ms, et tout de suite après conditionChanged(). Une application qui
 *  sait quand son état change appelle conditionChanged() (thread-safe) et
 *  peut mettre poll_ms à 0 : rien n'est alors évalué pour rien.
 *
 *  L'action répond par respond(), dans performAction() ou plus tard, depuis
 *  n'importe quel thread : entre-temps l'agent sert les autres demandes.
 */

#ifndef GAGENT_PROTOCOLS_REQUESTWHEN_HPP_
#define GAGENT_PROTOCOLS_REQUESTWHEN_HPP_

#include <gagent/content/SL.hpp>
#include <gagent/core/Behaviour.hpp>
#include <gagent/messaging/ACLMessage.hpp>
#include <gagent/messaging/AgentIdentifier.hpp>
#include <gagent/messaging/Mailbox.hpp>
#include <gagent/protocols/ConversationId.hpp>
#include <gagent/protocols/DeferredReplies.hpp>
#include <gagent/protocols/LanguageCheck.hpp>
#include <gagent/protocols/Reply.hpp>
#include <gagent/protocols/SubConversations.hpp>
#include <gagent/utils/Logger.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace gagent {
namespace protocols {

inline const char* const FIPA_REQUEST_WHEN = "fipa-request-when";

// -- Contenu ---------------------------------------------------------------------------

/** Le contenu d'un REQUEST_WHEN ou d'un REQUEST_WHENEVER. */
struct RequestWhen {
    sl::Node action;      ///< l'action à faire : (action agent terme), ou une suite, un choix
    sl::Node condition;   ///< la formule à attendre
};

/** Contenu "(action condition)". */
inline std::string requestWhenContent(const sl::Node& action, const sl::Node& condition) {
    return sl::print(std::vector<sl::Node>{action, condition});
}

/**
 * Lit un contenu "(action condition)". S'il n'a pas cette forme, rend nullopt
 * et écrit la raison dans `why`.
 */
inline std::optional<RequestWhen> readRequestWhenContent(const std::string& content,
                                                         std::string* why = nullptr,
                                                         const sl::Limits& limits = sl::Limits()) {
    sl::Parsed parsed = sl::parse(content, limits);
    std::string reason;
    if (!parsed)                                  reason = parsed.error->toString();
    else if (parsed.expressions.size() != 2)      reason = "une action et une condition attendues";
    else if (!parsed.expressions[0].isAction())   reason = "la première expression n'est pas une action";
    else if (!parsed.expressions[1].isFormula())  reason = "la seconde expression n'est pas une formule";
    if (!reason.empty()) {
        if (why) *why = reason;
        return std::nullopt;
    }
    return RequestWhen{std::move(parsed.expressions[0]), std::move(parsed.expressions[1])};
}

// -----------------------------------------------------------------------------
// RequestWhenInitiator
// -----------------------------------------------------------------------------

/**
 * @brief Côté initiateur du protocole FIPA Request-When.
 *
 * Envoie un REQUEST_WHEN et attend AGREE, puis le résultat de l'action.
 * Termine après ce résultat (INFORM, FAILURE), un REFUSE, un NOT_UNDERSTOOD,
 * une annulation confirmée, ou un délai dépassé.
 */
class RequestWhenInitiator : public Behaviour {
public:
    /**
     * @param ag          Agent propriétaire
     * @param my_name     Nom de cet agent (pour recevoir les réponses)
     * @param target      Nom de l'agent à qui demander
     * @param action      L'action : sl::action(agent, terme)
     * @param condition   La condition à attendre : une formule
     * @param ontology    Ontologie (optionnel)
     * @param timeout_ms  Délai de la première réponse, AGREE compris (défaut :
     *                    10 s) ; aussi celui de la réponse à un CANCEL, sauf
     *                    setCancelTimeout()
     * @param result_timeout_ms  Délai du résultat, compté depuis l'AGREE ;
     *                    0 ou négatif (défaut) : pas de limite, la condition
     *                    peut rester fausse longtemps
     * @throws std::invalid_argument si `action` n'est pas une action, ou
     *                    `condition` pas une formule
     */
    RequestWhenInitiator(Agent* ag,
                         const std::string& my_name,
                         const std::string& target,
                         sl::Node           action,
                         sl::Node           condition,
                         const std::string& ontology   = "",
                         int                timeout_ms = 10000,
                         int                result_timeout_ms = 0)
        : RequestWhenInitiator(ag, my_name, target, std::move(action), std::move(condition),
                               ontology, timeout_ms, result_timeout_ms,
                               Exchange{ACLMessage::Performative::REQUEST_WHEN, "rqw", false})
    {}

protected:
    /** Ce qui distingue REQUEST_WHEN de REQUEST_WHENEVER. */
    struct Exchange {
        ACLMessage::Performative performative;
        std::string              id_prefix;
        bool                     repeats;   ///< un INFORM ne finit pas la conversation
    };

    RequestWhenInitiator(Agent* ag,
                         const std::string& my_name,
                         const std::string& target,
                         sl::Node           action,
                         sl::Node           condition,
                         const std::string& ontology,
                         int                timeout_ms,
                         int                result_timeout_ms,
                         Exchange           exchange)
        : Behaviour(ag)
        , my_name_(my_name)
        , target_(target)
        , ontology_(ontology)
        , timeout_ms_(timeout_ms)
        , result_timeout_ms_(result_timeout_ms)
        , exchange_(std::move(exchange))
    {
        if (!action.isAction())
            throw std::invalid_argument("RequestWhenInitiator : une action est attendue");
        if (!condition.isFormula())
            throw std::invalid_argument("RequestWhenInitiator : la condition n'est pas une formule");
        content_.action    = std::move(action);
        content_.condition = std::move(condition);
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
            req.setContent(requestWhenContent(content_.action, content_.condition));
            req.setLanguage(sl::FIPA_SL);
            req.setConversationId(conv_id_);
            if (!ontology_.empty()) req.setOntology(ontology_);
            req.setProtocol(FIPA_REQUEST_WHEN);

            prepareRequest(req);
            // Les réponses sont aiguillées vers ce behaviour par son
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

        while (auto opt = receive()) {
            const ACLMessage& msg = *opt;
            if (cancel_sent_ && msg.getInReplyTo() == cancelTag()) {
                // Réponse au CANCEL, et non à la demande.
                if (msg.getPerformative() == ACLMessage::Performative::INFORM) {
                    // Abandon (setCancelOnTimeout) : c'est le délai qui finit.
                    if (giving_up_) handleTimeout();
                    else            handleCancelConfirmed(msg);
                    finish();
                    return;
                }
                if (isUnknownConversation(msg)) {
                    // Le participant ne connaît pas cette demande (il a pu
                    // repartir de zéro) : rien ne viendra, la conversation finit.
                    if (giving_up_) handleTimeout();
                    else            handleCancelUnknown(msg);
                    finish();
                    return;
                }
                cancel_sent_ = false;   // refusée : le résultat viendra
                if (giving_up_) {
                    // Abandon refusé : il n'y en aura pas d'autre. Le résultat
                    // est attendu encore une fois, puis c'est le délai.
                    giving_up_ = false;
                    waitFor(result_timeout_ms_ > 0 ? result_timeout_ms_ : timeout_ms_);
                } else {
                    waitForResult();
                }
                handleCancelRefused(msg);
                continue;
            }
            switch (msg.getPerformative()) {
            case ACLMessage::Performative::AGREE:
                handleAgree(msg);
                agreed_ = true;
                // attendre le résultat : le délai repart de l'AGREE
                if (!cancel_sent_) waitForResult();
                break;
            case ACLMessage::Performative::INFORM:
                handleInform(msg);
                if (!exchange_.repeats) { finish(); return; }
                // REQUEST_WHENEVER : d'autres suivront, le délai repart. Un
                // INFORM sans AGREE avant lui vaut accord : le délai de la
                // première réponse ne court plus.
                agreed_ = true;
                if (!cancel_sent_) waitForResult();
                break;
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
            giving_up_ = false;   // annulation demandée : elle l'emporte sur un abandon
            sendCancel();
        }

        if (!deadline_) { block(); return; }
        if (now() >= *deadline_) {
            if (cancel_on_timeout_ && !cancel_sent_ && !abandoned_) {
                // Abandon : le participant garderait la demande. CANCEL, une
                // seule fois par conversation, puis sa réponse est attendue
                // avant handleTimeout().
                giving_up_ = true;
                abandoned_ = true;
                sendCancel();
                blockUntil(*deadline_);
                return;
            }
            handleTimeout();
            finish();
            return;
        }
        blockUntil(*deadline_);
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

    /** Délai de réponse à un CANCEL, compté depuis son envoi ; négatif (défaut) : timeout_ms. */
    void setCancelTimeout(int ms) { cancel_timeout_ms_ = ms; }

    /**
     * Quand un délai est dépassé (première réponse ou résultat), envoyer
     * CANCEL au participant avant d'abandonner : sans lui, il garde la
     * demande et fera l'action. La réponse au CANCEL est attendue (délai d'un
     * CANCEL) : confirmée ou absente, handleTimeout() est appelé et la
     * conversation finit ; refusée (l'action est en cours),
     * handleCancelRefused() est appelé et le résultat est attendu de nouveau.
     * Faux par défaut. Avant addBehaviour().
     */
    void setCancelOnTimeout(bool on) { cancel_on_timeout_ = on; }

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
     * Appelé juste avant l'envoi de la demande, déjà remplie : pour compléter
     * ou changer un champ, par exemple req.addReplyTo(...). Le
     * conversation-id est remis après l'appel.
     */
    virtual void prepareRequest(ACLMessage& /*req*/) {}

    /** La demande est gardée : l'action sera faite quand la condition sera vraie. */
    virtual void handleAgree(const ACLMessage&) {}

    /** L'action est faite. Avec REQUEST_WHENEVER : à chaque fois. */
    virtual void handleInform(const ACLMessage&) {}

    /** La demande est refusée. */
    virtual void handleRefuse(const ACLMessage&) {}

    /** L'action a échoué : la demande est finie. */
    virtual void handleFailure(const ACLMessage&) {}

    /** La demande n'est pas comprise. */
    virtual void handleNotUnderstood(const ACLMessage&) {}

    /** Pas de réponse dans le délai (à la demande, au CANCEL), ou pas de résultat. */
    virtual void handleTimeout() {}

    /** L'annulation est confirmée : il n'y aura pas, ou plus, de résultat. */
    virtual void handleCancelConfirmed(const ACLMessage&) {}

    /** L'annulation est refusée : l'action est en cours, son résultat viendra. */
    virtual void handleCancelRefused(const ACLMessage&) {}

    /**
     * Le participant répond au CANCEL qu'il ne connaît pas cette conversation
     * (FAILURE, (unknown-conversation)) : la conversation finit. Par défaut :
     * handleCancelRefused().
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
    RequestWhen content_;
    std::string ontology_;
    std::string conv_id_;
    int         timeout_ms_;
    int         result_timeout_ms_;
    int         cancel_timeout_ms_ = -1;

private:
    std::string cancelTag() const { return "cancel-" + conv_id_; }

    void waitFor(int ms) { deadline_ = now() + std::chrono::milliseconds(ms); }

    void sendCancel() {
        ACLMessage c(ACLMessage::Performative::CANCEL);
        c.setSender(AgentIdentifier{my_name_});
        c.addReceiver(AgentIdentifier{target_});
        c.setConversationId(conv_id_);
        c.setReplyWith(cancelTag());
        c.setProtocol(FIPA_REQUEST_WHEN);
        if (!ontology_.empty()) c.setOntology(ontology_);
        sendTraced(this_agent, target_, c);
        cancel_sent_ = true;
        waitFor(cancel_timeout_ms_ < 0 ? timeout_ms_ : cancel_timeout_ms_);
    }

    /** Délai du résultat ; avant l'AGREE, celui de la première réponse reste. */
    void waitForResult() {
        if (!agreed_) return;
        if (result_timeout_ms_ > 0) waitFor(result_timeout_ms_);
        else                        deadline_.reset();
    }

    Exchange exchange_;

    enum State { SEND_REQUEST, WAIT_RESPONSE };
    State             state_ = SEND_REQUEST;
    SubConversation   sub_;
    bool              claimed_ = false;
    bool              abandoned_ = false;   // CANCEL d'abandon déjà envoyé
    bool              agreed_  = false;
    bool              cancel_on_timeout_ = false;
    bool              giving_up_ = false;   // le CANCEL en cours suit un délai dépassé
    std::atomic<bool> done_{false};
    std::atomic<bool> cancel_requested_{false};
    std::atomic<bool> cancel_sent_{false};
    std::optional<time::TimePoint> deadline_;
};

/**
 * @brief Initiateur d'un REQUEST_WHENEVER : l'action est refaite chaque fois
 * que la condition redevient vraie.
 *
 * Comme RequestWhenInitiator, mais handleInform() est appelé à chaque
 * exécution, et la conversation dure jusqu'à cancel(), un FAILURE, ou un
 * délai dépassé (result_timeout_ms, s'il est donné, repart à chaque INFORM).
 */
class RequestWheneverInitiator : public RequestWhenInitiator {
public:
    RequestWheneverInitiator(Agent* ag,
                             const std::string& my_name,
                             const std::string& target,
                             sl::Node           action,
                             sl::Node           condition,
                             const std::string& ontology   = "",
                             int                timeout_ms = 10000,
                             int                result_timeout_ms = 0)
        : RequestWhenInitiator(ag, my_name, target, std::move(action), std::move(condition),
                               ontology, timeout_ms, result_timeout_ms,
                               Exchange{ACLMessage::Performative::REQUEST_WHENEVER, "rqv", true})
    {}
};

// -----------------------------------------------------------------------------
// RequestWhenParticipant
// -----------------------------------------------------------------------------

/**
 * @brief Côté participant du protocole FIPA Request-When.
 *
 * Reçoit les REQUEST_WHEN et les REQUEST_WHENEVER, répond AGREE ou REFUSE,
 * garde chaque demande, et appelle performAction() quand sa condition est
 * vraie. Plusieurs demandes sont gardées à la fois, chacune dans sa
 * conversation.
 *
 * Tourne indéfiniment (done() retourne toujours false).
 */
class RequestWhenParticipant : public Behaviour {
public:
    /**
     * @param ag       Agent propriétaire
     * @param my_name  Nom de cet agent (queue d'écoute)
     * @param poll_ms  Période d'évaluation de la condition de chaque demande
     *                 gardée, comptée depuis son acceptation (défaut : 500 ms) ;
     *                 0 : jamais, seul conditionChanged() la fait évaluer
     */
    RequestWhenParticipant(Agent* ag, const std::string& my_name, int poll_ms = 500)
        : Behaviour(ag)
        , my_name_(my_name)
        , poll_ms_(poll_ms)
    {
        listen(my_name_);
    }

    void onStart() override { ensureClaimed(); }

    void action() override {
        ensureClaimed();
        sendReady();
        while (auto opt = receive()) {
            const ACLMessage& msg = *opt;
            const auto p = msg.getPerformative();
            if (p == ACLMessage::Performative::CANCEL) onCancel(msg);
            else if (p == ACLMessage::Performative::REQUEST_WHEN ||
                     p == ACLMessage::Performative::REQUEST_WHENEVER) onRequest(msg);
            sendReady();
        }

        // Fin de vie : une demande dont l'échéance (:reply-by) est passée
        // avant que sa condition soit vraie n'est plus gardée.
        for (std::size_t i = 0; i < pending_.size();) {
            Pending& e = pending_[i];
            if (e.running || !e.expires || now() < *e.expires) { ++i; continue; }
            const ACLMessage request = e.request;
            drop(request.getConversationId());
            LOG_JSON_WARNING("request_expired", {"subject", my_name_}, {"from", request.getSender().name},
                     {"conv", request.getConversationId()});
            sendExpired(this_agent, my_name_, request);
            handleExpired(request);
        }

        // Conditions : toutes après conditionChanged(), sinon celles dont la
        // période est écoulée ; dans l'ordre d'arrivée des demandes.
        const bool changed = changed_.exchange(false);
        for (std::size_t i = 0; i < pending_.size(); ++i) {
            Pending& e = pending_[i];
            if (e.running) continue;
            const bool due = poll_ms_ > 0 && now() >= e.next_poll;
            if (!changed && !due) continue;
            if (due) e.next_poll = now() + std::chrono::milliseconds(poll_ms_);
            evaluate(e);
        }
        sendReady();   // réponses données dans performAction()

        std::optional<time::TimePoint> next;
        for (const Pending& e : pending_) {
            if (e.running) continue;
            if (poll_ms_ > 0 && (!next || e.next_poll < *next)) next = e.next_poll;
            if (e.expires && (!next || *e.expires < *next))     next = *e.expires;
        }
        if (next) blockUntil(*next);
        else      block();
    }

    bool done() override { return false; }

    // -- Depuis l'application ------------------------------------------------

    /**
     * L'état dont dépendent les conditions a changé : elles sont toutes
     * réévaluées au prochain tour, sur le thread de l'agent. Thread-safe, tant
     * que le behaviour existe.
     */
    void conditionChanged() {
        changed_ = true;
        restart();
    }

    /**
     * Résultat de l'action d'une demande (INFORM ou FAILURE) : voir
     * informDone(), informResult() et failure(). Dans performAction() ou plus tard. Thread-safe,
     * tant que le behaviour existe.
     * @return faux si aucune action n'est en cours pour cette conversation
     */
    bool respond(const std::string& conversation_id, ACLMessage reply) {
        if (!deferred_.respond(conversation_id, std::move(reply))) return false;
        restart();
        return true;
    }

    /**
     * Confirme une annulation demandée par CANCEL pendant l'action : elle est
     * arrêtée. Thread-safe. Remplace respond() pour cette exécution.
     * @return faux si aucun CANCEL n'attend de réponse
     */
    bool confirmCancel(const std::string& conversation_id,
                       const std::string& content = "cancelled") {
        {
            // Inscrite avant le dépôt : sendReady() la trouve toujours.
            std::lock_guard<std::mutex> lk(m_);
            if (!deferred_.confirmCancel(conversation_id, content)) return false;
            cancelled_.insert(conversation_id);
        }
        restart();
        return true;
    }

    /** Demandes gardées : en attente de leur condition, ou action en cours. Thread-safe. */
    std::size_t pendingCount() const { return count_; }

    /** INFORM "((done action))" : l'action est faite. */
    static ACLMessage informDone(const sl::Node& action) {
        return resultMessage(ACLMessage::Performative::INFORM, {sl::done(action)});
    }
    /** INFORM "((result action valeur))" : l'action est faite, et voici ce qu'elle rend. */
    static ACLMessage informResult(const sl::Node& action, const sl::Node& value) {
        return resultMessage(ACLMessage::Performative::INFORM, {sl::result(action, value)});
    }
    /** FAILURE "(action raison)" : l'action a échoué ; `reason` est une formule. */
    static ACLMessage failure(const sl::Node& action, const sl::Node& reason) {
        return resultMessage(ACLMessage::Performative::FAILURE, {action, reason});
    }

    // -- Callbacks à surcharger ----------------------------------------------

    /**
     * Garder cette demande ? Par défaut : oui. En cas de refus, `why` reçoit
     * le contenu du REFUSE.
     */
    virtual bool acceptRequest(const ACLMessage& /*req*/, const RequestWhen& /*content*/,
                               std::string& /*why*/) { return true; }

    /**
     * La condition de cette demande est-elle vraie maintenant ? Appelée sur le
     * thread de l'agent : à l'acceptation, toutes les poll_ms, et après
     * conditionChanged(). Par défaut : seulement si la condition est true.
     */
    virtual bool conditionHolds(const ACLMessage& /*req*/, const sl::Node& condition) {
        return condition.kind == sl::Node::Kind::True;
    }

    /**
     * La condition est vraie : faire l'action, sans bloquer. Le résultat part
     * par respond(req.getConversationId(), ...), ici ou plus tard.
     */
    virtual void performAction(const ACLMessage& req, const sl::Node& action) = 0;

    /**
     * CANCEL reçu pendant l'action.
     * @return vrai si elle va s'arrêter : confirmCancel() doit suivre, ici ou
     *         plus tard (ou respond() si elle a fini entre-temps) ; faux
     *         (défaut) : elle continue, son résultat viendra par respond().
     *         Pour un REQUEST_WHEN l'annulation est alors refusée (FAILURE) ;
     *         pour un REQUEST_WHENEVER elle est confirmée après ce résultat,
     *         et l'action n'est plus refaite.
     */
    virtual bool handleCancel(const ACLMessage& /*cancel*/) { return false; }

    /**
     * CANCEL reçu avant que la condition soit vraie, ou entre deux exécutions :
     * la demande n'est plus gardée, l'annulation est confirmée.
     */
    virtual void handleWithdrawn(const ACLMessage& /*req*/) {}

    /**
     * L'échéance (:reply-by) de la demande est passée avant que sa condition
     * soit vraie : elle n'est plus gardée, et son auteur reçoit FAILURE,
     * contenu (expired). Pour un
     * REQUEST_WHENEVER, l'échéance vaut aussi entre deux exécutions. Une
     * action en cours va à son terme.
     */
    virtual void handleExpired(const ACLMessage& /*req*/) {}

protected:
    /**
     * Demandes du protocole ; à défaut d'un autre preneur, celles sans champ
     * :protocol aussi. Idempotent.
     */
    void ensureClaimed() {
        if (claimed_) return;
        claimed_ = true;
        using P = ACLMessage::Performative;
        claim(messaging::MessageTemplate::forProtocol(
            FIPA_REQUEST_WHEN, {P::REQUEST_WHEN, P::REQUEST_WHENEVER, P::CANCEL}));
        claim(messaging::MessageTemplate::forPerformatives({P::REQUEST_WHEN, P::REQUEST_WHENEVER}));
    }

    std::string my_name_;
    int         poll_ms_;
    bool        claimed_ = false;

private:
    /** Une demande gardée. Thread de l'agent. */
    struct Pending {
        ACLMessage                request;
        RequestWhen               content;
        bool                      whenever = false;
        bool                      running  = false;   // performAction() appelée, résultat attendu
        bool                      held     = false;   // REQUEST_WHENEVER : la condition était vraie
        time::TimePoint           next_poll{};
        std::optional<time::TimePoint> expires;       // fin de vie (:reply-by)
        std::optional<ACLMessage> stop_after;         // CANCEL à confirmer après le résultat
    };

    static ACLMessage resultMessage(ACLMessage::Performative p, const std::vector<sl::Node>& content) {
        ACLMessage r(p);
        r.setLanguage(sl::FIPA_SL);
        r.setContent(sl::print(content));
        return r;
    }

    /**
     * Le nom d'un agent autre que celui-ci chargé d'une action de
     * l'expression (action simple, suite ou choix), ou nullopt. Le nom court
     * et le nom global (bob@plateforme) désignent le même agent.
     */
    std::optional<std::string> foreignActor(const sl::Node& action) const {
        if (action.kind == sl::Node::Kind::Action) {
            if (action.children.empty()) return std::nullopt;
            const auto who = sl::asAgent(action.children[0]);
            if (!who) return std::nullopt;   // variable ou autre terme : à l'application
            const std::string name = who->name.substr(0, who->name.find('@'));
            if (name == my_name_) return std::nullopt;
            // Le nom de l'agent vaut celui de sa file, quand ils diffèrent.
            if (this_agent && name == this_agent->getAgentId().getAgentName()) return std::nullopt;
            return who->name;
        }
        for (const auto& part : action.children)
            if (part.isAction())
                if (auto other = foreignActor(part)) return other;
        return std::nullopt;
    }

    Pending* find(const std::string& conv) {
        for (Pending& e : pending_)
            if (e.request.getConversationId() == conv) return &e;
        return nullptr;
    }

    void drop(const std::string& conv) {
        for (auto it = pending_.begin(); it != pending_.end(); ++it) {
            if (it->request.getConversationId() != conv) continue;
            pending_.erase(it);
            break;
        }
        unclaim(messaging::MessageTemplate::conversation(conv));
        count_ = pending_.size();
    }

    void answer(const ACLMessage& to, ACLMessage::Performative p, const std::string& content) {
        ACLMessage r = to.createReply(p);
        r.setSender(AgentIdentifier{my_name_});
        r.setLanguage("");   // texte libre, pas du FIPA-SL
        r.setContent(content);
        sendReply(this_agent, to, r);
    }

    void onRequest(const ACLMessage& msg) {
        if (answeredNotUnderstood(this_agent, my_name_, msg)) return;
        std::string why;
        std::optional<RequestWhen> content;
        if (!msg.getLanguage().empty() && !sl::isLanguageName(msg.getLanguage())) {
            why = "(unsupported-language " + msg.getLanguage() + ")";
        } else {
            content = readRequestWhenContent(msg.getContent(), &why);
            if (!content) why = "(invalid-content " + why + ")";
        }
        if (!content) {
            ACLMessage r = msg.createReply(ACLMessage::Performative::NOT_UNDERSTOOD);
            r.setSender(AgentIdentifier{my_name_});
            r.setLanguage("");   // la raison n'est pas écrite en FIPA-SL
            r.setContent(why);
            sendReply(this_agent, msg, r);
            LOG_JSON_WARNING("acl_not_understood",
                {"subject", my_name_}, {"from", msg.getSender().name},
                {"conv", msg.getConversationId()}, {"reason", why});
            return;
        }
        const std::string conv = msg.getConversationId();
        if (conv.empty()) {   // rien ne relierait le résultat à la demande
            answer(msg, ACLMessage::Performative::REFUSE, "conversation-id manquant");
            return;
        }
        if (find(conv)) {
            LOG_JSON("request_duplicate", {"subject", my_name_}, {"conv", conv});
            return;   // déjà gardée
        }
        recent_.add(conv);
        // L'action est celle d'un autre agent : ce n'est pas à nous de la faire.
        if (const auto actor = foreignActor(content->action)) {
            answer(msg, ACLMessage::Performative::REFUSE, "(unexpected-actor " + *actor + ")");
            return;
        }
        why.clear();
        if (!acceptRequest(msg, *content, why)) {
            answer(msg, ACLMessage::Performative::REFUSE, why);
            return;
        }
        // Le CANCEL nous revient, même sans champ :protocol.
        claim(messaging::MessageTemplate::conversation(conv));
        answer(msg, ACLMessage::Performative::AGREE, "");

        Pending e;
        e.request   = msg;
        e.content   = std::move(*content);
        e.whenever  = msg.getPerformative() == ACLMessage::Performative::REQUEST_WHENEVER;
        e.next_poll = now() + std::chrono::milliseconds(poll_ms_);
        e.expires   = replyDeadline(msg, now());
        pending_.push_back(std::move(e));
        count_ = pending_.size();
        evaluate(pending_.back());
    }

    /**
     * Évalue la condition d'une demande en attente. REQUEST_WHEN : l'action
     * part dès qu'elle est vraie. REQUEST_WHENEVER : quand elle le devient.
     */
    void evaluate(Pending& e) {
        const bool holds = conditionHolds(e.request, e.content.condition);
        const bool fire  = holds && !(e.whenever && e.held);
        e.held = holds;
        if (!fire) return;
        e.running = true;
        deferred_.open(e.request);
        // Copies : `e` ne doit plus être lu après le code de l'application.
        const ACLMessage request = e.request;
        const sl::Node   action  = e.content.action;
        performAction(request, action);
    }

    /** Envoie les résultats et les confirmations déposés par respond(), confirmCancel(). */
    void sendReady() {
        for (auto& r : deferred_.takeReady()) {
            const std::string conv = r.request.getConversationId();
            bool cancelled = false;
            {
                std::lock_guard<std::mutex> lk(m_);
                cancelled = cancelled_.erase(conv) != 0;
            }
            // Un résultat va aux agents que la demande désigne ; une
            // annulation confirmée, à celui qui a envoyé le CANCEL.
            if (r.reply.getReceivers().empty())
                for (auto& a : r.to.replyDestinations()) r.reply.addReceiver(std::move(a));
            if (r.reply.getProtocol().empty()) r.reply.setProtocol(r.request.getProtocol());
            r.reply.setSender(AgentIdentifier{my_name_});
            r.reply.setConversationId(conv);

            // La demande est retirée avant l'envoi : quand l'initiateur lit
            // la réponse, pendingCount() ne la compte plus.
            Pending* e = find(conv);
            const bool again = e && e->whenever && !cancelled &&
                               r.reply.getPerformative() == ACLMessage::Performative::INFORM;
            std::optional<ACLMessage> stop;
            if (again) stop = e->stop_after;
            if (e && (!again || stop)) { drop(conv); e = nullptr; }
            sendReply(this_agent, r.to, r.reply);
            if (stop) {   // annulée pendant l'action : elle n'est pas refaite
                answer(*stop, ACLMessage::Performative::INFORM, "cancelled");
                continue;
            }
            if (!e) continue;
            // Gardée pour la prochaine fois : la condition doit d'abord retomber.
            e->running   = false;
            e->next_poll = now() + std::chrono::milliseconds(poll_ms_);
            e->held      = conditionHolds(e->request, e->content.condition);
        }
    }

    void onCancel(const ACLMessage& msg) {
        const std::string conv = msg.getConversationId();
        Pending* e = find(conv);
        if (!e) {
            // Déjà finie : le résultat a croisé le CANCEL et suffit.
            if (recent_.has(conv)) return;
            // Jamais vue : rien à annuler, celui qui annule le sait tout de suite.
            answer(msg, ACLMessage::Performative::FAILURE, "(unknown-conversation)");
            return;
        }
        if (!e->running) {
            const ACLMessage request = e->request;
            drop(conv);
            handleWithdrawn(request);
            answer(msg, ACLMessage::Performative::INFORM, "cancelled");
            return;
        }
        const bool whenever = e->whenever;
        if (whenever) e->stop_after = msg;   // confirmée après le résultat, au plus tard
        // Résultat déjà déposé : il part d'abord.
        if (!deferred_.noteCancel(msg)) return;
        if (handleCancel(msg) || !deferred_.waiting(conv) || whenever) return;
        answer(msg, ACLMessage::Performative::FAILURE, "");
    }

    std::vector<Pending>     pending_;          // dans l'ordre d'arrivée
    RecentConversations      recent_;           // pour un CANCEL sans demande gardée
    std::atomic<std::size_t> count_{0};
    std::atomic<bool>        changed_{false};
    DeferredReplies          deferred_;
    mutable std::mutex       m_;
    std::set<std::string>    cancelled_;        // annulations confirmées, pas encore envoyées
};

} // namespace protocols
} // namespace gagent

#endif /* GAGENT_PROTOCOLS_REQUESTWHEN_HPP_ */
