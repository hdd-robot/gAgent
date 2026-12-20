/*
 * Proxy.hpp - L'acte PROXY : ce que partagent Brokering et Recruiting
 *
 * Un initiateur demande à un intermédiaire de trouver des agents et de leur
 * transmettre un acte à sa place. Brokering.hpp et Recruiting.hpp donnent
 * les deux protocoles ; ce fichier donne leur contenu commun et leurs bases.
 *
 * -- Contenu d'un PROXY (FIPA SC00037, en FIPA-SL) ------------------------------
 *
 * Trois expressions : les agents visés, l'acte à leur transmettre, et une
 * condition (true par défaut) :
 *
 *   ((all ?x (registered (df-agent-description :name ?x
 *               :services (set (service-description :name aller-vers)))))
 *    (action (agent-identifier :name courtier)
 *            (request :sender (agent-identifier :name courtier)
 *                     :content "((action x (aller-vers porte)))"
 *                     :language fipa-sl :protocol fipa-request))
 *    true)
 *
 * Les agents visés sont une expression référentielle :
 *   all   tous ceux qui conviennent
 *   any   un seul, le premier
 *   iota  le seul qui convient ; s'il y en a plusieurs, aucun
 * sur une formule faite de :
 *   (registered (df-agent-description ...))   les agents inscrits au DF qui
 *                                             correspondent à ce modèle
 *   (= ?x (agent-identifier :name bob))       cet agent, sans passer par le DF
 *   (or f g)                                  ceux de f et ceux de g
 *
 *   auto qui = registeredAgents(fipa::DfAgentDescription().skill("aller-vers"));
 *   auto eux = namedAgents({"bob", "carol"});
 *
 * -- Réponses de l'intermédiaire --------------------------------------------------
 *
 *   NOT_UNDERSTOOD  (unrecognised-value content)   contenu illisible
 *   REFUSE          (unsupported-act cfp), (unsupported-condition), ou la
 *                   raison donnée par acceptProxy()
 *   AGREE           la recherche commence
 *   FAILURE         failure-no-match               aucun agent ne convient
 *   FAILURE         (failure-proxy "raison")       la recherche a échoué
 *   INFORM          ((done (action courtier (proxy (set agents...)))))
 *                   l'acte est transmis à ces agents
 *
 * Les raisons se lisent avec fipa::readReply().
 */

#ifndef GAGENT_PROTOCOLS_PROXY_HPP_
#define GAGENT_PROTOCOLS_PROXY_HPP_

#include <gagent/content/SL.hpp>
#include <gagent/core/Behaviour.hpp>
#include <gagent/fipa/AgentManagement.hpp>
#include <gagent/fipa/Client.hpp>
#include <gagent/messaging/ACLMessage.hpp>
#include <gagent/messaging/AgentIdentifier.hpp>
#include <gagent/messaging/Mailbox.hpp>
#include <gagent/protocols/ConversationId.hpp>
#include <gagent/protocols/LanguageCheck.hpp>
#include <gagent/protocols/Reply.hpp>
#include <gagent/protocols/SubConversations.hpp>
#include <gagent/utils/Logger.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace gagent {
namespace protocols {

/** Paramètre X- d'une réponse relayée par un courtier : l'agent qui l'a écrite. */
inline const char* const PROXY_ORIGIN = "X-origin";

/** Raisons d'un FAILURE de l'intermédiaire. */
inline const char* const FAILURE_NO_MATCH  = "failure-no-match";
inline const char* const FAILURE_PROXY     = "failure-proxy";
inline const char* const FAILURE_BROKERING = "failure-brokering";

// -- Contenu ---------------------------------------------------------------------------

/** Lesquels des agents qui conviennent : all, any ou iota. */
enum class Which { All, Any, The };

/** Le contenu d'un PROXY. */
struct Proxy {
    sl::Node   targets;                         ///< expression référentielle : les agents visés
    ACLMessage act;                             ///< l'acte à leur transmettre
    sl::Node   condition = sl::truth(true);     ///< condition de transmission
};

/** Les agents inscrits au DF qui correspondent à `model`. */
sl::Node registeredAgents(const fipa::DfAgentDescription& model, Which which = Which::All);
/**
 * Ces agents, par leur nom, sans passer par le DF.
 * @throws std::invalid_argument si la liste est vide
 */
sl::Node namedAgents(const std::vector<std::string>& names, Which which = Which::All);

/** Une désignation lue : les modèles à chercher au DF, et les agents nommés. */
struct Targets {
    Which                                 which = Which::All;
    std::vector<fipa::DfAgentDescription> models;
    std::vector<AgentIdentifier>          agents;
};
/** Lit une expression référentielle (voir l'en-tête du fichier), ou nullopt. */
std::optional<Targets> readTargets(const sl::Node& expression);

/** Un message ACL en terme SL : (request :sender ... :content "..."). */
sl::Node messageToSl(const ACLMessage& message);
/** L'inverse ; nullopt si le terme n'est pas un message. */
std::optional<ACLMessage> messageFromSl(const sl::Node& term);

/** Contenu d'un PROXY adressé à `proxy_agent`. */
std::string proxyContent(const Proxy& proxy, const std::string& proxy_agent);
std::optional<Proxy> readProxyContent(const std::string& content);

/** Contenu de l'INFORM qui suit la transmission : les agents à qui l'acte est parti. */
std::string proxyDoneContent(const std::string& proxy_agent, const std::vector<AgentIdentifier>& targets);
std::optional<std::vector<AgentIdentifier>> readProxyDone(const std::string& content);

/** Vrai si cet acte appelle une réponse : request, query-if, query-ref, cfp, propose, subscribe... */
bool actExpectsReply(ACLMessage::Performative p);

// -----------------------------------------------------------------------------
// ProxyInitiator
// -----------------------------------------------------------------------------

/**
 * @brief Côté initiateur, commun à BrokeringInitiator et RecruitingInitiator.
 *
 * Envoie le PROXY, puis suit la conversation jusqu'à la réponse de chaque
 * agent à qui l'acte a été transmis. Termine après un refus, un échec de
 * l'intermédiaire, la dernière réponse attendue, une annulation confirmée,
 * ou au bout du délai.
 */
class ProxyInitiator : public Behaviour {
protected:
    /** Ce qui distingue les deux protocoles. */
    struct Exchange {
        std::string protocol;
        std::string id_prefix;
        bool        direct;    ///< les réponses viennent des agents eux-mêmes (recruiting)
    };

    ProxyInitiator(Agent* ag,
                   const std::string& my_name,
                   const std::string& proxy_agent,
                   sl::Node           targets,
                   ACLMessage         act,
                   int                timeout_ms,
                   int                result_timeout_ms,
                   Exchange           exchange)
        : Behaviour(ag)
        , my_name_(my_name)
        , proxy_agent_(proxy_agent)
        , timeout_ms_(timeout_ms)
        , result_timeout_ms_(result_timeout_ms < 0 ? timeout_ms : result_timeout_ms)
        , exchange_(std::move(exchange))
    {
        if (!readTargets(targets))
            throw std::invalid_argument("ProxyInitiator : désignation des agents invalide");
        proxy_.targets = std::move(targets);
        proxy_.act     = std::move(act);
        conv_id_ = makeConversationId(this_agent, exchange_.id_prefix, my_name_);
        listen(my_name_);
    }

public:
    void onStart() override { ensureClaimed(); }

    void action() override {
        ensureClaimed();
        if (state_ == SEND_PROXY) {
            // L'acte part au nom de l'intermédiaire.
            proxy_.act.setSender(AgentIdentifier{proxy_agent_});
            ACLMessage m(ACLMessage::Performative::PROXY);
            m.setSender(AgentIdentifier{my_name_});
            m.addReceiver(AgentIdentifier{proxy_agent_});
            m.setContent(proxyContent(proxy_, proxy_agent_));
            m.setLanguage(sl::FIPA_SL);
            m.setProtocol(exchange_.protocol);
            m.setConversationId(conv_id_);

            prepareProxy(m);
            // Les réponses sont aiguillées vers ce behaviour par son
            // conversation-id : il ne peut pas être changé.
            m.setConversationId(conv_id_);

            if (!sendTraced(this_agent, proxy_agent_, m)) {
                // Le PROXY n'est pas parti : inutile d'attendre le délai.
                handleNotSent(notSentFailure(m, proxy_agent_));
                finish();
                return;
            }
            deadline_ = now() + std::chrono::milliseconds(timeout_ms_);
            state_ = WAIT;
        }

        while (auto opt = receive()) {
            handle(*opt);
            if (done_) return;
        }

        if (cancel_requested_.exchange(false) && !cancel_sent_) {
            cancel_sent_ = true;
            // Avant la transmission, ou si les réponses passent par lui :
            // c'est l'intermédiaire qui annule. Sinon, chaque agent.
            cancel_to_proxy_ = !(exchange_.direct && targets_known_);
            if (cancel_to_proxy_) sendCancel(proxy_agent_, exchange_.protocol);
            else for (const auto& t : pending_) sendCancel(t, proxy_.act.getProtocol());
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
     * Demande l'annulation : CANCEL part au prochain tour, à l'intermédiaire,
     * ou aux agents eux-mêmes quand ils répondent directement et que l'acte
     * leur est déjà parvenu. Thread-safe, tant que le behaviour existe.
     * @return faux si la conversation est finie ou déjà en cours d'annulation
     */
    bool cancel() {
        if (done_ || cancel_sent_) return false;
        cancel_requested_ = true;
        restart();
        return true;
    }

    const std::string& conversationId() const { return conv_id_; }

    /** Délai de réponse à un CANCEL ; négatif (défaut) : timeout_ms. */
    void setCancelTimeout(int ms) { cancel_timeout_ms_ = ms; }

    /** Condition de transmission, à la place de true. Avant addBehaviour(). */
    void setCondition(sl::Node condition) { proxy_.condition = std::move(condition); }

    /**
     * Ouvre cette conversation au sein de 'parent' : elle sera annulée avec
     * elle (SubConversations.hpp). Une fois, avant addBehaviour().
     */
    void setParentConversation(const std::string& parent) {
        conv_id_ = sub_.open(this_agent->subConversations(), parent, conv_id_, claimed_,
                             [this] { cancel(); });
    }

    /** Agents dont la réponse est encore attendue. Thread de l'agent. */
    std::vector<std::string> pendingTargets() const {
        return std::vector<std::string>(pending_.begin(), pending_.end());
    }

    // -- Callbacks à surcharger ----------------------------------------------

    /** Juste avant l'envoi du PROXY, déjà rempli ; le conversation-id est remis après. */
    virtual void prepareProxy(ACLMessage& /*proxy*/) {}

    /** L'intermédiaire accepte : il cherche les agents. */
    virtual void handleAgree(const ACLMessage&) {}
    /** L'intermédiaire refuse. */
    virtual void handleRefuse(const ACLMessage&) {}
    /** L'intermédiaire n'a pas compris le PROXY. */
    virtual void handleNotUnderstood(const ACLMessage&) {}
    /** Aucun agent ne convient (failure-no-match). */
    virtual void handleNoMatch(const ACLMessage&) {}
    /** La recherche ou la transmission a échoué (failure-proxy). */
    virtual void handleProxyFailure(const ACLMessage&) {}
    /** L'acte est transmis à ces agents. */
    virtual void handleTargets(const std::vector<AgentIdentifier>& /*targets*/) {}
    /**
     * Réponse de l'agent `target` à l'acte transmis. Par un courtier, les
     * AGREE ne sont pas relayés ; en direct, un AGREE passe aussi par ici.
     * Pour un REQUEST_WHENEVER, à chaque INFORM : la conversation dure alors
     * jusqu'à cancel(), un FAILURE, ou le délai, qui repart à chaque INFORM.
     */
    virtual void handleReply(const std::string& /*target*/, const ACLMessage& /*reply*/) {}
    /** Le courtier n'a pas obtenu de réponse de `target` (failure-brokering). */
    virtual void handleBrokeringFailure(const std::string& /*target*/, const ACLMessage&) {}
    /** Tous les agents ont répondu, ou aucune réponse n'est attendue ici : c'est fini. */
    virtual void handleAllReplies() {}
    /** Pas de réponse dans le délai (au PROXY, des agents, ou au CANCEL). */
    virtual void handleTimeout() {}
    /** L'annulation est confirmée. */
    virtual void handleCancelConfirmed(const ACLMessage&) {}
    /** L'annulation est refusée : la conversation continue. */
    virtual void handleCancelRefused(const ACLMessage&) {}
    /**
     * Le PROXY n'est pas parti (envoi refusé par le transport) : la
     * conversation finit tout de suite. `failure` est un FAILURE fabriqué sur
     * place, contenu `(not-sent <intermédiaire>)`. Par défaut :
     * handleProxyFailure().
     */
    virtual void handleNotSent(const ACLMessage& failure) { handleProxyFailure(failure); }

protected:
    void ensureClaimed() {
        if (claimed_) return;
        claimed_ = true;
        // Les réponses seulement. Par un recruteur, l'acte garde cette
        // conversation : si l'initiateur est lui-même un des agents choisis,
        // sa copie de l'acte (et un CANCEL) va à son participant, pas ici.
        std::vector<ACLMessage::Performative> openers{ACLMessage::Performative::PROXY};
        if (actExpectsReply(proxy_.act.getPerformative()))
            openers.push_back(proxy_.act.getPerformative());
        claim(messaging::MessageTemplate::conversationReplies(conv_id_, openers));
    }

    void finish() {
        done_ = true;
        releaseInbox();
        sub_.close();
    }

    std::string my_name_;
    std::string proxy_agent_;
    std::string conv_id_;
    Proxy       proxy_;
    int         timeout_ms_;
    int         result_timeout_ms_;
    int         cancel_timeout_ms_ = -1;

private:
    using P = ACLMessage::Performative;

    std::string cancelTag() const { return "cancel-" + conv_id_; }

    void sendCancel(const std::string& to, const std::string& protocol) {
        ACLMessage c(P::CANCEL);
        c.setSender(AgentIdentifier{my_name_});
        c.addReceiver(AgentIdentifier{to});
        c.setConversationId(conv_id_);
        c.setReplyWith(cancelTag());
        if (!protocol.empty()) c.setProtocol(protocol);
        sendTraced(this_agent, to, c);
    }

    /** Vrai si les réponses des agents arrivent à cet initiateur. */
    bool repliesComeHere() const {
        if (!actExpectsReply(proxy_.act.getPerformative())) return false;
        if (!exchange_.direct || proxy_.act.getReplyTo().empty()) return true;
        for (const auto& a : proxy_.act.getReplyTo())
            if (a.name == my_name_) return true;
        return false;
    }

    void handle(const ACLMessage& msg) {
        const auto origin = msg.getUserParameter(PROXY_ORIGIN);
        const bool from_proxy = !origin && msg.getSender().name == proxy_agent_;

        if (cancel_sent_ && msg.getInReplyTo() == cancelTag()) {
            const bool confirmed = msg.getPerformative() == P::INFORM;
            if (isUnknownConversation(msg)) {
                // Celui qui répond ne connaît pas cette conversation : rien
                // ne viendra de lui.
                handleCancelRefused(msg);
                if (from_proxy) { finish(); return; }
                pending_.erase(msg.getSender().name);
                if (pending_.empty()) finish();
                return;
            }
            if (from_proxy) {
                if (confirmed) { handleCancelConfirmed(msg); finish(); return; }
                cancel_sent_ = false;   // refusée : la conversation continue
                deadline_ = now() + std::chrono::milliseconds(result_timeout_ms_);
                handleCancelRefused(msg);
                return;
            }
            if (!confirmed) {
                // Refusée par cet agent : son résultat viendra, le délai repart.
                deadline_ = now() + std::chrono::milliseconds(result_timeout_ms_);
                handleCancelRefused(msg);
                return;
            }
            pending_.erase(msg.getSender().name);
            if (pending_.empty()) { handleCancelConfirmed(msg); finish(); }
            return;
        }

        if (origin) {                       // réponse relayée par le courtier
            handleReply(*origin, msg);
            if (lastReply(msg)) settle(*origin);
            else                extend();
            return;
        }
        if (!from_proxy) {                  // réponse directe d'un agent
            if (!exchange_.direct) return;
            const std::string target = msg.getSender().name;
            handleReply(target, msg);
            if (lastReply(msg))                         settle(target);
            else if (msg.getPerformative() != P::AGREE) extend();
            return;
        }

        switch (msg.getPerformative()) {
        case P::AGREE:
            handleAgree(msg);
            if (!cancel_sent_) deadline_ = now() + std::chrono::milliseconds(result_timeout_ms_);
            break;
        case P::REFUSE:
            handleRefuse(msg);        finish(); break;
        case P::NOT_UNDERSTOOD:
            handleNotUnderstood(msg); finish(); break;
        case P::FAILURE: {
            const fipa::Error e = fipa::readReply(msg).error;
            if (e.name == FAILURE_NO_MATCH) { handleNoMatch(msg); finish(); break; }
            if (e.name == FAILURE_BROKERING && !e.arguments.empty()) {
                handleBrokeringFailure(e.arguments.front(), msg);
                settle(e.arguments.front());
                break;
            }
            handleProxyFailure(msg);  finish(); break;
        }
        case P::INFORM: {
            auto targets = readProxyDone(msg.getContent());
            if (!targets || targets_known_) break;
            targets_known_ = true;
            for (const auto& t : *targets)
                if (!early_.count(t.name)) pending_.insert(t.name);
            handleTargets(*targets);
            if (pending_.empty() || !repliesComeHere()) {
                pending_.clear();
                handleAllReplies();
                finish();
                break;
            }
            if (cancel_sent_) {
                // Le CANCEL a croisé la transmission : aux agents de l'annuler.
                if (exchange_.direct) {
                    cancel_to_proxy_ = false;
                    for (const auto& t : pending_) sendCancel(t, proxy_.act.getProtocol());
                }
            } else {
                deadline_ = now() + std::chrono::milliseconds(result_timeout_ms_);
            }
            break;
        }
        default:
            break;
        }
    }

    /**
     * Vrai si cette réponse d'un agent est sa dernière. Un AGREE ne l'est
     * pas ; ni l'INFORM d'un REQUEST_WHENEVER, que d'autres suivront.
     */
    bool lastReply(const ACLMessage& msg) const {
        const P p = msg.getPerformative();
        if (p == P::AGREE) return false;
        return !(p == P::INFORM && proxy_.act.getPerformative() == P::REQUEST_WHENEVER);
    }

    /** Une réponse qui en annonce d'autres : le délai repart. */
    void extend() {
        if (!cancel_sent_) deadline_ = now() + std::chrono::milliseconds(result_timeout_ms_);
    }

    /** L'agent `target` a donné sa dernière réponse. */
    void settle(const std::string& target) {
        if (!targets_known_) { early_.insert(target); return; }
        pending_.erase(target);
        if (!pending_.empty()) return;
        handleAllReplies();
        finish();
    }

    Exchange exchange_;

    enum State { SEND_PROXY, WAIT };
    State                 state_ = SEND_PROXY;
    SubConversation       sub_;
    bool                  claimed_ = false;
    bool                  targets_known_ = false;
    bool                  cancel_to_proxy_ = true;
    std::set<std::string> pending_;   // agents dont la réponse est attendue
    std::set<std::string> early_;     // réponses arrivées avant la liste des agents
    std::atomic<bool>     done_{false};
    std::atomic<bool>     cancel_requested_{false};
    std::atomic<bool>     cancel_sent_{false};
    time::TimePoint       deadline_{};
};

// -----------------------------------------------------------------------------
// ProxyParticipant
// -----------------------------------------------------------------------------

/**
 * @brief Côté intermédiaire, commun à BrokeringParticipant et RecruitingParticipant.
 *
 * Reçoit les PROXY, répond AGREE ou REFUSE, cherche les agents au DF, puis
 * confie la transmission à la sous-classe (dispatch()). Sert plusieurs
 * conversations à la fois. Tourne indéfiniment.
 */
class ProxyParticipant : public Behaviour {
public:
    struct Options {
        /** Nom de l'agent d'accueil du DF. */
        std::string df = fipa::DF_NAME;
        /** Délai d'une recherche au DF, en ms. */
        int df_timeout_ms = 10000;
        /** Délai de la première réponse d'un agent à l'acte relayé (courtier), en ms. */
        int sub_timeout_ms = 10000;
        /** Délai de son résultat, compté depuis son AGREE ; négatif : sub_timeout_ms. */
        int sub_result_timeout_ms = -1;
        /**
         * Délai du résultat d'un REQUEST_WHEN ou d'un REQUEST_WHENEVER relayé
         * (courtier), compté depuis l'AGREE, puis depuis chaque INFORM d'un
         * REQUEST_WHENEVER, en ms ; 0 (défaut) : pas de limite, la condition
         * peut rester fausse longtemps. Au bout de ce délai le courtier
         * abandonne : il envoie CANCEL à l'agent.
         */
        int sub_condition_timeout_ms = 0;
        /** Attente maximale sans message, en ms ; 0 : pas de réveil périodique. */
        int tick_ms = 500;
    };

    void onStart() override { ensureClaimed(); }

    void action() override {
        ensureClaimed();
        auto opt = receive();
        if (!opt) {
            if (options_.tick_ms > 0) block(std::chrono::milliseconds(options_.tick_ms));
            else                      block();
            return;
        }
        const ACLMessage& msg = *opt;
        if (msg.getPerformative() == P::CANCEL)     onCancel(msg);
        else if (msg.getPerformative() == P::PROXY) onProxy(msg);
    }

    bool done() override { return false; }

    /** Conversations en cours : recherche, ou réponses encore attendues. */
    std::size_t pendingCount() const { return jobs_.size(); }

    // -- Callbacks à surcharger ----------------------------------------------

    /**
     * Accepter ce PROXY ? Par défaut : oui si sa condition est true. En cas
     * de refus, `why` reçoit la raison, envoyée dans le REFUSE.
     */
    virtual bool acceptProxy(const ACLMessage& /*proxy*/, const Proxy& content, fipa::Error& why) {
        if (content.condition.kind == sl::Node::Kind::True) return true;
        why = fipa::Error::refuse("unsupported-condition");
        return false;
    }

    /**
     * Cherche les agents qui correspondent à `model`, puis appelle `done`
     * (thread de l'agent). Par défaut : une recherche au DF, par messages
     * FIPA (fipa::FipaDF).
     */
    virtual void findAgents(const fipa::DfAgentDescription& model,
                            std::function<void(const fipa::DfResult&)> done) {
        fipa::FipaDF(this_agent, my_name_, options_.df, options_.df_timeout_ms)
            .releaseWhenDone()
            .search(model, std::move(done));
    }

    /**
     * Choisit les agents à qui transmettre l'acte, parmi ceux qui conviennent
     * (les agents nommés d'abord, puis ceux du DF, sans doublon). Par défaut :
     * tous pour all, le premier pour any, le seul pour iota. Aucun : l'
     * initiateur reçoit failure-no-match.
     */
    virtual std::vector<AgentIdentifier> selectTargets(
        const ACLMessage& /*proxy*/, const Proxy& /*content*/, Which which,
        const std::vector<fipa::DfAgentDescription>& candidates)
    {
        std::vector<AgentIdentifier> out;
        if (which == Which::The && candidates.size() != 1) return out;
        for (const auto& c : candidates) {
            out.push_back(c.name);
            if (which != Which::All) break;
        }
        return out;
    }

protected:
    using P = ACLMessage::Performative;

    /** Une conversation en cours. */
    struct Job {
        std::uint64_t                         id = 0;
        ACLMessage                            proxy;
        Proxy                                 content;
        Which                                 which = Which::All;
        std::vector<fipa::DfAgentDescription> candidates;
        std::size_t                           searching = 0;     // recherches sans réponse
        std::string                           search_error;
        bool                                  dispatched = false;
        std::optional<ACLMessage>             cancel;            // CANCEL en attente de confirmation
        bool                                  cancel_refused = false;   // FAILURE déjà répondu à ce CANCEL
        std::set<std::string>                 cancelled;         // agents qui ont confirmé l'annulation
        std::set<std::string>                 pending;           // agents dont la réponse est attendue
    };

    ProxyParticipant(Agent* ag, const std::string& my_name, std::string protocol, Options options)
        : Behaviour(ag)
        , my_name_(my_name)
        , protocol_(std::move(protocol))
        , options_(std::move(options))
    {
        listen(my_name_);
    }

    /**
     * Vrai si cet intermédiaire sait transmettre un acte de cette sorte. Par
     * défaut : les actes sans réponse, et ceux dont l'échange finit par une
     * réponse de l'agent (REQUEST, REQUEST_WHEN, REQUEST_WHENEVER, QUERY_IF,
     * QUERY_REF). Un CFP ou un SUBSCRIBE ouvre un échange plus long, que ni
     * l'intermédiaire ni l'initiateur ne suivent : refusé (unsupported-act).
     */
    virtual bool canForward(ACLMessage::Performative p) const {
        return !actExpectsReply(p) || p == P::REQUEST || p == P::REQUEST_WHEN ||
               p == P::REQUEST_WHENEVER || p == P::QUERY_IF || p == P::QUERY_REF;
    }

    /**
     * Transmet l'acte aux agents choisis. La conversation reste ouverte tant
     * que la sous-classe n'appelle pas close().
     */
    virtual void dispatch(const std::string& conv, Job& job,
                          const std::vector<AgentIdentifier>& targets) = 0;

    /** CANCEL reçu après la transmission ; par défaut, sans réponse. */
    virtual void cancelDispatched(const std::string& /*conv*/, Job& /*job*/) {}

    /** Réponse à l'initiateur, dans le protocole. */
    void answer(const ACLMessage& to, P performative, const std::string& content) {
        ACLMessage r = to.createReply(performative);
        r.setSender(AgentIdentifier{my_name_});
        r.setProtocol(protocol_);
        r.setLanguage(sl::FIPA_SL);
        r.setContent(content);
        sendReply(this_agent, to, r);
    }

    void answerError(const ACLMessage& to, const fipa::Error& e) {
        const P p = e.kind == fipa::Error::Kind::Refuse  ? P::REFUSE
                  : e.kind == fipa::Error::Kind::Failure ? P::FAILURE
                  : P::NOT_UNDERSTOOD;
        LOG_JSON_WARNING("proxy_error", {"subject", my_name_}, {"from", to.getSender().name},
                 {"conv", to.getConversationId()}, {"reason", e.toString()});
        answer(to, p, fipa::errorContent(nullptr, e));
    }

    /** L'acte tel qu'il part vers `target`, au nom de l'intermédiaire. */
    ACLMessage actFor(const ACLMessage& act, const AgentIdentifier& target) const {
        ACLMessage m(act.getPerformative());
        m.setSender(AgentIdentifier{my_name_});
        m.addReceiver(target);
        m.setContent(act.getContent());
        m.setLanguage(act.getLanguage());
        m.setEncoding(act.getEncoding());
        m.setOntology(act.getOntology());
        m.setProtocol(act.getProtocol());
        m.setReplyWith(act.getReplyWith());
        m.setReplyBy(act.getReplyBy());
        for (const auto& a : act.getReplyTo()) m.addReplyTo(a);
        for (const auto& [name, value] : act.getUserParameters()) m.setUserParameter(name, value);
        return m;
    }

    /** Confirme le CANCEL de cette conversation, et la ferme. */
    void confirmCancel(const std::string& conv) {
        auto it = jobs_.find(conv);
        if (it == jobs_.end() || !it->second.cancel) return;
        ACLMessage r = it->second.cancel->createReply(P::INFORM);
        r.setSender(AgentIdentifier{my_name_});
        r.setProtocol(protocol_);
        r.setContent("cancelled");
        sendReply(this_agent, *it->second.cancel, r);
        close(conv);
    }

    /**
     * Refuse le CANCEL de cette conversation (FAILURE) : un agent au moins
     * n'a pas annulé. La conversation continue.
     */
    void refuseCancel(Job& j) {
        if (!j.cancel || j.cancel_refused) return;
        j.cancel_refused = true;
        ACLMessage r = j.cancel->createReply(P::FAILURE);
        r.setSender(AgentIdentifier{my_name_});
        r.setProtocol(protocol_);
        sendReply(this_agent, *j.cancel, r);
    }

    Job* job(const std::string& conv) {
        auto it = jobs_.find(conv);
        return it == jobs_.end() ? nullptr : &it->second;
    }

    void close(const std::string& conv) {
        if (jobs_.erase(conv)) unclaim(cancelRule(conv));
    }

    /**
     * Les PROXY et les CANCEL du protocole ; à défaut d'un autre preneur, les
     * PROXY sans champ :protocol aussi. Idempotent.
     */
    void ensureClaimed() {
        if (claimed_) return;
        claimed_ = true;
        claim(messaging::MessageTemplate::forProtocol(protocol_, {P::PROXY, P::CANCEL}));
        claim(messaging::MessageTemplate::forPerformatives({P::PROXY}));
    }

    std::string my_name_;
    std::string protocol_;
    Options     options_;
    bool        claimed_ = false;

private:
    /** Le CANCEL d'une conversation en cours nous revient, même sans champ :protocol. */
    static messaging::MessageTemplate cancelRule(const std::string& conv) {
        messaging::MessageTemplate t = messaging::MessageTemplate::conversation(conv);
        t.performatives = {P::CANCEL};
        return t;
    }

    void onProxy(const ACLMessage& msg) {
        if (answeredNotUnderstood(this_agent, my_name_, msg)) return;
        auto content = readProxyContent(msg.getContent());
        if (!content) {
            answerError(msg, fipa::Error::notUnderstood("unrecognised-value", "content"));
            return;
        }
        const std::string conv = msg.getConversationId();
        if (conv.empty()) {   // rien ne relierait les réponses
            answerError(msg, fipa::Error::refuse("missing-parameter", {"conversation-id"}));
            return;
        }
        if (jobs_.count(conv)) {
            LOG_JSON("proxy_duplicate", {"subject", my_name_}, {"conv", conv});
            return;   // déjà en cours
        }
        if (!canForward(content->act.getPerformative())) {
            answerError(msg, fipa::Error::refuse("unsupported-act",
                {ACLMessage::performativeToString(content->act.getPerformative())}));
            return;
        }
        fipa::Error why = fipa::Error::refuse("refused");
        if (!acceptProxy(msg, *content, why)) {
            why.kind = fipa::Error::Kind::Refuse;
            answerError(msg, why);
            return;
        }
        answer(msg, P::AGREE, "");

        const Targets targets = *readTargets(content->targets);
        Job& j = jobs_[conv];
        claim(cancelRule(conv));
        j.id        = ++next_job_;
        j.proxy     = msg;
        j.content   = std::move(*content);
        j.which     = targets.which;
        j.searching = targets.models.size();
        for (const auto& a : targets.agents) addCandidate(j, fipa::DfAgentDescription::of(a.name));

        // findAgents() peut répondre sur place : `j` n'est plus lu après.
        const std::uint64_t id = j.id;
        if (targets.models.empty()) { proceed(conv); return; }
        for (const auto& model : targets.models)
            findAgents(model, [this, conv, id](const fipa::DfResult& r) { onFound(conv, id, r); });
    }

    static void addCandidate(Job& j, fipa::DfAgentDescription d) {
        // Le nom court : celui du routage.
        d.name.name = fipa::localName(d.name.name);
        for (const auto& c : j.candidates)
            if (c.name.name == d.name.name) return;
        j.candidates.push_back(std::move(d));
    }

    void onFound(const std::string& conv, std::uint64_t id, const fipa::DfResult& r) {
        Job* j = job(conv);
        if (!j || j->id != id || j->dispatched || j->searching == 0) return;   // annulée entre-temps
        if (!r.ok() && j->search_error.empty()) j->search_error = r.error.toString();
        for (const auto& d : r.agents) addCandidate(*j, d);
        if (--j->searching == 0) proceed(conv);
    }

    void proceed(const std::string& conv) {
        Job& j = jobs_.at(conv);
        if (!j.search_error.empty()) {
            answerError(j.proxy, fipa::Error::failure(FAILURE_PROXY, {j.search_error}));
            close(conv);
            return;
        }
        const auto targets = selectTargets(j.proxy, j.content, j.which, j.candidates);
        if (targets.empty()) {
            answerError(j.proxy, fipa::Error::failure(FAILURE_NO_MATCH));
            close(conv);
            return;
        }
        j.dispatched = true;
        dispatch(conv, j, targets);
    }

    void onCancel(const ACLMessage& msg) {
        const std::string conv = msg.getConversationId();
        Job* j = job(conv);
        // Inconnue ou déjà finie : les réponses ont croisé le CANCEL et suffisent.
        if (!j) return;
        // Déjà en cours d'annulation ; après un refus, un nouveau CANCEL est repris.
        if (j->cancel && !j->cancel_refused) return;
        j->cancel = msg;
        j->cancel_refused = false;
        if (j->dispatched) cancelDispatched(conv, *j);
        else               confirmCancel(conv);
    }

    std::map<std::string, Job> jobs_;
    std::uint64_t              next_job_ = 0;
};

} // namespace protocols
} // namespace gagent

#endif /* GAGENT_PROTOCOLS_PROXY_HPP_ */
