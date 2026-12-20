/*
 * Brokering.hpp - Protocole FIPA Brokering (FIPA SC00033H)
 *
 * Un initiateur confie un acte à un courtier : le courtier trouve les agents
 * qui conviennent, leur transmet l'acte, et relaie leurs réponses.
 *
 * -- Flux ---------------------------------------------------------------------
 *
 *  Initiateur            Courtier                DF            Agents
 *      |-- PROXY ----------->|                    |               |
 *      |<-- REFUSE ----------|   (ou NOT_UNDERSTOOD)              |
 *      |<-- AGREE -----------|                    |               |
 *      |                     |-- REQUEST search ->|               |
 *      |                     |<-- INFORM ---------|               |
 *      |<-- FAILURE ---------|   failure-no-match, ou failure-proxy
 *      |<-- INFORM ----------|   l'acte part vers ces agents      |
 *      |                     |-- l'acte (REQUEST, QUERY_REF...) ->|
 *      |                     |<-- INFORM, REFUSE, FAILURE... -----|
 *      |<-- la réponse ------|   relayée, avec :X-origin <agent>  |
 *      |<-- FAILURE ---------|   (failure-brokering <agent> ...) : pas de réponse
 *
 * La conversation finit quand chaque agent a sa réponse relayée, ou son
 * failure-brokering. Un acte qui n'appelle pas de réponse (INFORM, CONFIRM...)
 * est transmis, et la conversation finit à l'INFORM du courtier.
 *
 * Avec chaque agent, le courtier ouvre une conversation fille de celle du
 * PROXY (SubConversations.hpp), sur le déroulement de fipa-request : il sait
 * transmettre REQUEST, QUERY_IF, QUERY_REF et les actes sans réponse ; il
 * refuse les autres (unsupported-act). Les AGREE des agents ne sont pas
 * relayés.
 *
 * REQUEST_WHEN et REQUEST_WHENEVER suivent fipa-request-when (RequestWhen.hpp) :
 * pas de limite au résultat par défaut (Options::sub_condition_timeout_ms),
 * chaque INFORM d'un REQUEST_WHENEVER est relayé, et la conversation dure
 * jusqu'au CANCEL de l'initiateur, un FAILURE, ou le délai. Si le courtier
 * abandonne (délai), il envoie CANCEL à l'agent, qui ne garde pas la demande.
 *
 * Annulation : cancel() envoie CANCEL au courtier, qui annule ses
 * conversations filles. Si toutes confirment, il confirme (INFORM). Si un
 * agent refuse d'annuler, ne répond pas, ou a déjà rendu son résultat, le
 * courtier refuse le CANCEL (FAILURE) et la conversation continue : le
 * résultat de cet agent est relayé, et chaque agent qui a annulé est signalé
 * par (failure-brokering <agent> cancelled).
 *
 * -- Usage ----------------------------------------------------------------------
 *
 *  // Initiateur : demander "ouvre" à tous les agents qui savent "porte"
 *  class Demande : public BrokeringInitiator {
 *  public:
 *      Demande(Agent* ag, ACLMessage acte)
 *          : BrokeringInitiator(ag, "alice", "courtier",
 *                registeredAgents(fipa::DfAgentDescription().skill("porte")),
 *                std::move(acte)) {}
 *      void handleReply(const std::string& agent, const ACLMessage& r) override {
 *          std::cout << agent << " : " << r.getContent() << "\n";
 *      }
 *      void handleNoMatch(const ACLMessage&) override { std::cout << "personne\n"; }
 *  };
 *
 *  ACLMessage acte(ACLMessage::Performative::REQUEST);
 *  acte.setContent("ouvre");
 *  acte.setProtocol("fipa-request");
 *  addBehaviour(new Demande(this, acte));
 *
 *  // Courtier : dans setup()
 *  languages().add(sl::language());
 *  addBehaviour(new BrokeringParticipant(this, "courtier"));
 *
 * Contenus et raisons : voir Proxy.hpp.
 */

#ifndef GAGENT_PROTOCOLS_BROKERING_HPP_
#define GAGENT_PROTOCOLS_BROKERING_HPP_

#include <gagent/protocols/Proxy.hpp>
#include <gagent/protocols/Request.hpp>
#include <gagent/protocols/RequestWhen.hpp>

#include <cstdint>
#include <optional>

#include <string>
#include <utility>
#include <vector>

namespace gagent {
namespace protocols {

inline const char* const FIPA_BROKERING = "fipa-brokering";

// -----------------------------------------------------------------------------
// BrokeringInitiator
// -----------------------------------------------------------------------------

/** @brief Côté initiateur du protocole FIPA Brokering. */
class BrokeringInitiator : public ProxyInitiator {
public:
    /**
     * @param ag          Agent propriétaire
     * @param my_name     Nom de cet agent (pour recevoir les réponses)
     * @param broker      Nom du courtier
     * @param targets     Les agents visés : registeredAgents(), namedAgents()
     * @param act         L'acte à transmettre (performative, contenu, langue,
     *                    ontologie, protocole) ; son expéditeur sera le courtier
     * @param timeout_ms  Délai de la réponse du courtier au PROXY (défaut : 10 s)
     * @param result_timeout_ms  Délai de la suite, compté depuis l'AGREE puis
     *                    depuis la transmission ; négatif (défaut) : timeout_ms
     * @throws std::invalid_argument si `targets` n'est pas une désignation lisible
     */
    BrokeringInitiator(Agent* ag,
                       const std::string& my_name,
                       const std::string& broker,
                       sl::Node           targets,
                       ACLMessage         act,
                       int                timeout_ms = 10000,
                       int                result_timeout_ms = -1)
        : ProxyInitiator(ag, my_name, broker, std::move(targets), std::move(act), timeout_ms,
                         result_timeout_ms, Exchange{FIPA_BROKERING, "brk", false})
    {}
};

// -----------------------------------------------------------------------------
// BrokeringParticipant
// -----------------------------------------------------------------------------

/**
 * @brief Le courtier : côté participant du protocole FIPA Brokering.
 *
 * Voir ProxyParticipant pour les callbacks (acceptProxy(), findAgents(),
 * selectTargets()) et les options.
 */
class BrokeringParticipant : public ProxyParticipant {
public:
    BrokeringParticipant(Agent* ag, const std::string& my_name, Options options = Options())
        : ProxyParticipant(ag, my_name, FIPA_BROKERING, std::move(options))
    {}

protected:
    void dispatch(const std::string& conv, Job& job,
                  const std::vector<AgentIdentifier>& targets) override
    {
        answer(job.proxy, P::INFORM, proxyDoneContent(my_name_, targets));
        const ACLMessage& act = job.content.act;
        const P p = act.getPerformative();
        // REQUEST_WHEN, REQUEST_WHENEVER : la conversation fille suit leur
        // protocole. Un contenu que le courtier ne lit pas part tel quel,
        // comme un REQUEST : à l'agent de répondre NOT_UNDERSTOOD.
        std::optional<RequestWhen> when;
        if (p == P::REQUEST_WHEN || p == P::REQUEST_WHENEVER)
            when = readRequestWhenContent(act.getContent());
        const std::uint64_t id = job.id;
        for (const auto& t : targets) {
            if (!actExpectsReply(p)) {
                ACLMessage m = actFor(act, t);
                m.clearReplyTo();   // rien ne revient : la conversation fille s'arrête là
                m.setConversationId(childConversationId(conv, makeConversationId(this_agent, "fwd", my_name_)));
                sendTraced(this_agent, t.name, m);
                continue;
            }
            job.pending.insert(t.name);
            if (when && p == P::REQUEST_WHEN)
                start(new Guarded<RequestWhenInitiator>(this, conv, id, t.name, act, *when), conv);
            else if (when)
                start(new Guarded<RequestWheneverInitiator>(this, conv, id, t.name, act, *when), conv);
            else
                start(new Forward(this, conv, id, t.name, act), conv);
        }
        if (job.pending.empty()) close(conv);
    }

    void cancelDispatched(const std::string& conv, Job& job) override {
        // Annule les conversations filles ; quand elles sont toutes finies,
        // confirme, sauf si l'une d'elles n'a pas annulé.
        const std::uint64_t id = job.id;
        this_agent->subConversations()->cancel(conv, [this, conv, id] { cancelEnded(conv, id); });
    }

private:
    template <class Initiator>
    void start(Initiator* child, const std::string& conv) {
        child->setParentConversation(conv);
        // À l'agent : libéré dès que la conversation avec cet agent est finie.
        this_agent->addBehaviour(std::unique_ptr<Behaviour>(child));
    }

    /** Recopie dans `req` les champs de l'acte que l'initiateur ne remplit pas. */
    static void complete(ACLMessage& req, const ACLMessage& act) {
        req.setLanguage(act.getLanguage());
        req.setEncoding(act.getEncoding());
        req.setReplyWith(act.getReplyWith());
        req.setReplyBy(act.getReplyBy());
        for (const auto& [name, value] : act.getUserParameters()) req.setUserParameter(name, value);
    }

    /** La conversation du courtier avec un agent : l'acte, puis sa réponse. */
    class Forward : public RequestInitiator {
    public:
        Forward(BrokeringParticipant* owner, std::string parent, std::uint64_t job,
                const std::string& target, const ACLMessage& act)
            : RequestInitiator(owner->this_agent, owner->my_name_, target, act.getContent(),
                               act.getOntology(), owner->options_.sub_timeout_ms,
                               owner->options_.sub_result_timeout_ms,
                               Exchange{act.getPerformative(), act.getProtocol(), "fwd"})
            , owner_(owner), parent_(std::move(parent)), job_(job), act_(act)
        {}

        void prepareRequest(ACLMessage& req) override          { complete(req, act_); }
        void handleInform(const ACLMessage& m) override        { owner_->relay(parent_, job_, target_, &m); }
        void handleRefuse(const ACLMessage& m) override        { owner_->relay(parent_, job_, target_, &m); }
        void handleFailure(const ACLMessage& m) override       { owner_->relay(parent_, job_, target_, &m); }
        void handleNotUnderstood(const ACLMessage& m) override { owner_->relay(parent_, job_, target_, &m); }
        void handleTimeout() override                          { owner_->relay(parent_, job_, target_, nullptr); }
        void handleCancelConfirmed(const ACLMessage&) override { owner_->cancelled(parent_, job_, target_); }
        void handleCancelRefused(const ACLMessage&) override   { owner_->cancelNotConfirmed(parent_, job_); }
        // L'agent ne connaît pas la demande : il ne fera rien, c'est annulé.
        void handleCancelUnknown(const ACLMessage&) override   { owner_->cancelled(parent_, job_, target_); }

    private:
        BrokeringParticipant* owner_;
        std::string           parent_;
        std::uint64_t         job_;
        ACLMessage            act_;
    };

    /**
     * La même pour un REQUEST_WHEN (Initiator = RequestWhenInitiator) ou un
     * REQUEST_WHENEVER (RequestWheneverInitiator) : la demande reste gardée
     * par l'agent, sans limite par défaut ; chaque INFORM d'un
     * REQUEST_WHENEVER est relayé ; si le courtier abandonne (délai), il
     * envoie CANCEL à l'agent.
     */
    template <class Initiator>
    class Guarded : public Initiator {
    public:
        Guarded(BrokeringParticipant* owner, std::string parent, std::uint64_t job,
                const std::string& target, const ACLMessage& act, const RequestWhen& content)
            : Initiator(owner->this_agent, owner->my_name_, target, content.action, content.condition,
                        act.getOntology(), owner->options_.sub_timeout_ms,
                        owner->options_.sub_condition_timeout_ms)
            , owner_(owner), parent_(std::move(parent)), job_(job), act_(act)
            , repeats_(act.getPerformative() == P::REQUEST_WHENEVER)
        {
            this->setCancelOnTimeout(true);
        }

        void prepareRequest(ACLMessage& req) override {
            req.setContent(act_.getContent());   // tel que l'initiateur l'a écrit
            req.setProtocol(act_.getProtocol());
            complete(req, act_);
        }
        void handleInform(const ACLMessage& m) override {
            owner_->relay(parent_, job_, this->target_, &m, !repeats_);
        }
        void handleRefuse(const ACLMessage& m) override        { owner_->relay(parent_, job_, this->target_, &m); }
        void handleFailure(const ACLMessage& m) override       { owner_->relay(parent_, job_, this->target_, &m); }
        void handleNotUnderstood(const ACLMessage& m) override { owner_->relay(parent_, job_, this->target_, &m); }
        void handleTimeout() override                          { owner_->relay(parent_, job_, this->target_, nullptr); }
        void handleCancelConfirmed(const ACLMessage&) override { owner_->cancelled(parent_, job_, this->target_); }
        void handleCancelRefused(const ACLMessage&) override   { owner_->cancelNotConfirmed(parent_, job_); }
        // L'agent ne connaît pas la demande : il ne garde rien, c'est annulé.
        void handleCancelUnknown(const ACLMessage&) override   { owner_->cancelled(parent_, job_, this->target_); }

    private:
        BrokeringParticipant* owner_;
        std::string           parent_;
        std::uint64_t         job_;
        ACLMessage            act_;
        bool                  repeats_;
    };

    /**
     * Réponse de `target`, ou son absence (`reply` nul) : relayée à
     * l'initiateur, même après un CANCEL - l'action est faite, il doit le
     * savoir. `last` faux : d'autres réponses suivront (REQUEST_WHENEVER).
     */
    void relay(const std::string& conv, std::uint64_t id, const std::string& target,
               const ACLMessage* reply, bool last = true)
    {
        Job* j = job(conv);
        if (!j || j->id != id) return;
        // Une dernière réponse après un CANCEL : cet agent n'a pas annulé.
        // Le refus du CANCEL part d'abord, la réponse suit.
        if (last) cancelNotConfirmed(conv, id);
        if (reply) {
            ACLMessage r = j->proxy.createReply(reply->getPerformative());
            r.setSender(AgentIdentifier{my_name_});
            r.setProtocol(FIPA_BROKERING);
            r.setContent(reply->getContent());
            r.setLanguage(reply->getLanguage());
            r.setEncoding(reply->getEncoding());
            r.setOntology(reply->getOntology());
            r.setUserParameter(PROXY_ORIGIN, target);
            sendReply(this_agent, j->proxy, r);
        } else {
            answerError(j->proxy, fipa::Error::failure(FAILURE_BROKERING, {target, "timeout"}));
        }
        if (last) ended(conv, id, target);
    }

    /** `target` a confirmé l'annulation de sa conversation. */
    void cancelled(const std::string& conv, std::uint64_t id, const std::string& target) {
        Job* j = job(conv);
        if (!j || j->id != id) return;
        // Le CANCEL de l'initiateur est déjà refusé : il attend encore cet
        // agent, autant lui dire qu'il n'y aura pas de réponse.
        if (j->cancel_refused) answerCancelled(*j, target);
        else                   j->cancelled.insert(target);
        ended(conv, id, target);
    }

    /**
     * Un agent n'a pas annulé (refus, résultat, silence) : le CANCEL de
     * l'initiateur est refusé (FAILURE), une fois. La conversation continue ;
     * les agents qui avaient déjà annulé sont signalés un par un.
     */
    void cancelNotConfirmed(const std::string& conv, std::uint64_t id) {
        Job* j = job(conv);
        if (!j || j->id != id || !j->cancel || j->cancel_refused) return;
        refuseCancel(*j);
        for (const auto& t : j->cancelled) answerCancelled(*j, t);
        j->cancelled.clear();
    }

    void answerCancelled(const Job& j, const std::string& target) {
        answerError(j.proxy, fipa::Error::failure(FAILURE_BROKERING, {target, "cancelled"}));
    }

    /** Toutes les conversations filles annulées sont finies. */
    void cancelEnded(const std::string& conv, std::uint64_t id) {
        Job* j = job(conv);
        if (!j || j->id != id) return;
        if (j->cancel && !j->cancel_refused) confirmCancel(conv);   // toutes ont confirmé
        else if (j->pending.empty())         close(conv);
    }

    void ended(const std::string& conv, std::uint64_t id, const std::string& target) {
        Job* j = job(conv);
        if (!j || j->id != id) return;
        j->pending.erase(target);
        // Annulée : cancelEnded() la fermera, quand les filles seront finies.
        if (j->pending.empty() && !j->cancel) close(conv);
    }
};

} // namespace protocols
} // namespace gagent

#endif /* GAGENT_PROTOCOLS_BROKERING_HPP_ */
