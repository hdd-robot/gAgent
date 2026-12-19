/*
 * Recruiting.hpp - Protocole FIPA Recruiting (FIPA SC00034H)
 *
 * Comme Brokering (Brokering.hpp), mais le recruteur ne relaie rien : il
 * transmet l'acte avec un :reply-to, et les agents répondent directement à
 * l'initiateur, ou aux agents que l'initiateur a désignés.
 *
 * -- Flux ---------------------------------------------------------------------
 *
 *  Initiateur            Recruteur               DF            Agents
 *      |-- PROXY ----------->|                    |               |
 *      |<-- REFUSE ----------|   (ou NOT_UNDERSTOOD)              |
 *      |<-- AGREE -----------|                    |               |
 *      |                     |-- REQUEST search ->|               |
 *      |                     |<-- INFORM ---------|               |
 *      |<-- FAILURE ---------|   failure-no-match, ou failure-proxy
 *      |                     |-- l'acte, :reply-to initiateur --->|
 *      |<-- INFORM ----------|   l'acte est parti vers ces agents |
 *      |<-- INFORM, REFUSE, FAILURE... ---------------------------|
 *
 * L'acte transmis garde le conversation-id du PROXY : les réponses des
 * agents reviennent au behaviour de l'initiateur. La conversation finit
 * quand chaque agent a répondu.
 *
 * Désigner d'autres destinataires : donner un :reply-to à l'acte
 * (act.addReplyTo()). Les réponses vont alors à ces agents, et la
 * conversation de l'initiateur finit à l'INFORM du recruteur, sauf s'il
 * figure lui-même dans ce :reply-to.
 *
 * Annulation : avant la transmission, CANCEL va au recruteur ; après, à
 * chaque agent qui n'a pas encore répondu.
 *
 * -- Usage ----------------------------------------------------------------------
 *
 *  class Demande : public RecruitingInitiator {
 *  public:
 *      Demande(Agent* ag, ACLMessage acte)
 *          : RecruitingInitiator(ag, "alice", "recruteur",
 *                registeredAgents(fipa::DfAgentDescription().skill("porte"), Which::Any),
 *                std::move(acte)) {}
 *      void handleReply(const std::string& agent, const ACLMessage& r) override { ... }
 *  };
 *
 *  // Recruteur : dans setup()
 *  languages().add(sl::language());
 *  addBehaviour(new RecruitingParticipant(this, "recruteur"));
 *
 * Contenus et raisons : voir Proxy.hpp.
 */

#ifndef GAGENT_PROTOCOLS_RECRUITING_HPP_
#define GAGENT_PROTOCOLS_RECRUITING_HPP_

#include <gagent/protocols/Proxy.hpp>

#include <string>
#include <utility>
#include <vector>

namespace gagent {
namespace protocols {

inline const char* const FIPA_RECRUITING = "fipa-recruiting";

/** @brief Côté initiateur du protocole FIPA Recruiting. Paramètres : voir BrokeringInitiator. */
class RecruitingInitiator : public ProxyInitiator {
public:
    RecruitingInitiator(Agent* ag,
                        const std::string& my_name,
                        const std::string& recruiter,
                        sl::Node           targets,
                        ACLMessage         act,
                        int                timeout_ms = 10000,
                        int                result_timeout_ms = -1)
        : ProxyInitiator(ag, my_name, recruiter, std::move(targets), std::move(act), timeout_ms,
                         result_timeout_ms, Exchange{FIPA_RECRUITING, "rec", true})
    {}
};

/**
 * @brief Le recruteur : côté participant du protocole FIPA Recruiting.
 *
 * Voir ProxyParticipant pour les callbacks (acceptProxy(), findAgents(),
 * selectTargets()) et les options.
 */
class RecruitingParticipant : public ProxyParticipant {
public:
    RecruitingParticipant(Agent* ag, const std::string& my_name, Options options = Options())
        : ProxyParticipant(ag, my_name, FIPA_RECRUITING, std::move(options))
    {}

protected:
    void dispatch(const std::string& conv, Job& job,
                  const std::vector<AgentIdentifier>& targets) override
    {
        for (const auto& t : targets) {
            ACLMessage m = actFor(job.content.act, t);
            m.setConversationId(conv);
            // Les réponses vont aux agents désignés par l'acte ; à défaut, à
            // l'initiateur (ou à ceux que son PROXY désigne).
            if (m.getReplyTo().empty())
                for (auto& a : job.proxy.replyDestinations()) m.addReplyTo(std::move(a));
            this_agent->transport().send(t.name, m);
        }
        answer(job.proxy, P::INFORM, proxyDoneContent(my_name_, targets));
        close(conv);
    }
};

} // namespace protocols
} // namespace gagent

#endif /* GAGENT_PROTOCOLS_RECRUITING_HPP_ */
