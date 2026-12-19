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
 * transmettre REQUEST, REQUEST_WHEN, REQUEST_WHENEVER, QUERY_IF, QUERY_REF et
 * les actes sans réponse ; il refuse les autres (unsupported-act). Les AGREE
 * des agents ne sont pas relayés.
 *
 * Annulation : cancel() envoie CANCEL au courtier, qui annule ses
 * conversations filles puis confirme (INFORM).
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
    bool canForward(ACLMessage::Performative p) const override {
        return !actExpectsReply(p) || p == P::REQUEST || p == P::REQUEST_WHEN ||
               p == P::REQUEST_WHENEVER || p == P::QUERY_IF || p == P::QUERY_REF;
    }

    void dispatch(const std::string& conv, Job& job,
                  const std::vector<AgentIdentifier>& targets) override
    {
        answer(job.proxy, P::INFORM, proxyDoneContent(my_name_, targets));
        const ACLMessage& act = job.content.act;
        for (const auto& t : targets) {
            if (!actExpectsReply(act.getPerformative())) {
                ACLMessage m = actFor(act, t);
                m.clearReplyTo();   // rien ne revient : la conversation fille s'arrête là
                m.setConversationId(childConversationId(conv, makeConversationId(this_agent, "fwd", my_name_)));
                this_agent->transport().send(t.name, m);
                continue;
            }
            auto* f = new Forward(this, conv, job.id, t.name, act);
            f->setParentConversation(conv);
            job.pending.insert(t.name);
            this_agent->addBehaviour(f);
        }
        if (job.pending.empty()) close(conv);
    }

    void cancelDispatched(const std::string& conv, Job&) override {
        // Annule les conversations filles, puis confirme quand elles sont finies.
        this_agent->subConversations()->cancel(conv, [this, conv] { confirmCancel(conv); });
    }

private:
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

        void prepareRequest(ACLMessage& req) override {
            req.setLanguage(act_.getLanguage());
            req.setEncoding(act_.getEncoding());
            req.setReplyWith(act_.getReplyWith());
            req.setReplyBy(act_.getReplyBy());
            for (const auto& [name, value] : act_.getUserParameters()) req.setUserParameter(name, value);
        }
        void handleInform(const ACLMessage& m) override        { owner_->relay(parent_, job_, target_, &m); }
        void handleRefuse(const ACLMessage& m) override        { owner_->relay(parent_, job_, target_, &m); }
        void handleFailure(const ACLMessage& m) override       { owner_->relay(parent_, job_, target_, &m); }
        void handleNotUnderstood(const ACLMessage& m) override { owner_->relay(parent_, job_, target_, &m); }
        void handleTimeout() override                          { owner_->relay(parent_, job_, target_, nullptr); }
        void handleCancelConfirmed(const ACLMessage&) override { owner_->ended(parent_, job_, target_); }

    private:
        BrokeringParticipant* owner_;
        std::string           parent_;
        std::uint64_t         job_;
        ACLMessage            act_;
    };

    /** Réponse de `target`, ou son absence (`reply` nul) : relayée à l'initiateur. */
    void relay(const std::string& conv, std::uint64_t id, const std::string& target,
               const ACLMessage* reply)
    {
        Job* j = job(conv);
        if (!j || j->id != id) return;
        if (!j->cancel) {   // après un CANCEL, plus rien n'est relayé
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
        }
        ended(conv, id, target);
    }

    void ended(const std::string& conv, std::uint64_t id, const std::string& target) {
        Job* j = job(conv);
        if (!j || j->id != id) return;
        j->pending.erase(target);
        // Annulée : confirmCancel() la fermera, quand les filles seront finies.
        if (j->pending.empty() && !j->cancel) close(conv);
    }
};

} // namespace protocols
} // namespace gagent

#endif /* GAGENT_PROTOCOLS_BROKERING_HPP_ */
