/*
 * IteratedContractNet.hpp - Protocole FIPA Iterated Contract Net (FIPA SC00030H)
 *
 * Le Contract Net (ContractNet.hpp), avec des rondes : au vu des offres,
 * l'initiateur en accepte, ou relance un CFP révisé vers une partie de ceux
 * qui ont proposé, ou s'arrête. Les offres non retenues reçoivent
 * REJECT_PROPOSAL. Toutes les rondes ont lieu dans la même conversation.
 *
 * -- Flux FIPA --------------------------------------------------------------
 *
 *  Initiateur          Participants
 *      |-- CFP ------------>|   ronde 1
 *      |<-- PROPOSE --------|
 *      |<-- REFUSE ---------|
 *      |
 *      |  [decideRound() : accepter, relancer ou arrêter]
 *      |
 *      |-- REJECT_PROPOSAL >|   offres non retenues pour la ronde 2
 *      |-- CFP ------------>|   ronde 2, CFP révisé, même conversation
 *      |<-- PROPOSE --------|
 *      |   ...
 *      |-- ACCEPT_PROPOSAL >|   au(x) gagnant(s), REJECT_PROPOSAL aux autres
 *      |<-- INFORM ---------|   résultat (ou FAILURE)
 *
 * -- Usage ------------------------------------------------------------------
 *
 *  class Acheteur : public IteratedContractNetInitiator {
 *  public:
 *      using IteratedContractNetInitiator::IteratedContractNetInitiator;
 *
 *      Round decideRound(int round, const std::vector<ACLMessage>& offres) override {
 *          // la moins chère, si elle tient dans le budget
 *          ...
 *          if (prix <= 100) return Round::accept({gagnant});
 *          if (round < 3) {
 *              ACLMessage cfp(ACLMessage::Performative::CFP);
 *              cfp.setContent("budget 100");
 *              return Round::iterate({gagnant, second}, cfp);
 *          }
 *          return Round::stop();
 *      }
 *      void handleInform(const ACLMessage& m) override { ... }
 *  };
 *
 *  Côté participant : ContractNetParticipant, sans changement ;
 *  prepareProposal() est appelée à chaque ronde (le CFP révisé en argument).
 *
 * L'annulation (cancel()), les délais, :reply-to et setParentConversation()
 * sont ceux de ContractNetInitiator ; le délai des offres repart à chaque
 * ronde.
 */

#ifndef GAGENT_PROTOCOLS_ITERATEDCONTRACTNET_HPP_
#define GAGENT_PROTOCOLS_ITERATEDCONTRACTNET_HPP_

#include <gagent/protocols/ContractNet.hpp>

#include <string>
#include <utility>
#include <vector>

namespace gagent {
namespace protocols {

inline const char* const FIPA_ITERATED_CONTRACT_NET = "fipa-iterated-contract-net";

class IteratedContractNetInitiator : public ContractNetInitiator {
public:
    /** Décision prise à la fin d'une ronde. */
    class Round {
    public:
        /** Accepter ces offres ; les autres sont rejetées. Vide : tout rejeter. */
        static Round accept(std::vector<std::string> names) {
            Round r; r.choice_.accept = std::move(names); return r;
        }
        /**
         * Nouvelle ronde avec `cfp` (contenu révisé), vers ceux de `names`
         * qui ont proposé ; les autres offres sont rejetées. Si aucun nom
         * n'a proposé, la négociation s'arrête.
         */
        static Round iterate(std::vector<std::string> names, ACLMessage cfp) {
            Round r;
            r.choice_.iterate = true;
            r.choice_.again   = std::move(names);
            r.choice_.cfp     = std::move(cfp);
            r.choice_.cfp.setPerformative(ACLMessage::Performative::CFP);
            return r;
        }
        /** Arrêter sans accord : toutes les offres sont rejetées. */
        static Round stop() { return Round{}; }

    private:
        friend class IteratedContractNetInitiator;
        RoundChoice choice_;
    };

    /**
     * Paramètres de ContractNetInitiator, plus :
     * @param max_rounds  nombre maximal de rondes ; une relance au-delà
     *                    arrête la négociation sans accord
     */
    IteratedContractNetInitiator(Agent*                       ag,
                                 std::string                  my_name,
                                 ACLMessage                   cfp,
                                 std::vector<AgentIdentifier> participants,
                                 int proposal_timeout_ms = 5000,
                                 int result_timeout_ms   = 10000,
                                 int max_rounds          = 10)
        : ContractNetInitiator(ag, std::move(my_name), std::move(cfp), std::move(participants),
                               proposal_timeout_ms, result_timeout_ms)
        , max_rounds_(max_rounds)
    {
        setProtocolName(FIPA_ITERATED_CONTRACT_NET);
    }

    // -- À surcharger ---------------------------------------------------------

    /**
     * Fin d'une ronde : toutes les réponses sont là, ou le délai est passé.
     * @param round      numéro de la ronde, à partir de 1
     * @param proposals  offres (PROPOSE) de cette ronde ; peut être vide
     */
    virtual Round decideRound(int round, const std::vector<ACLMessage>& proposals) = 0;

    /**
     * La négociation finit sans offre acceptée : stop(), accept({}), relance
     * sans personne, ou max_rounds atteint.
     */
    virtual void handleNoAgreement(int /*round*/) {}

    /** Numéro de la ronde en cours, à partir de 1. */
    int round() const { return currentRound(); }
    int maxRounds() const { return max_rounds_; }

protected:
    RoundChoice chooseRound(const std::vector<ACLMessage>& proposals) final {
        const int r = currentRound();
        RoundChoice c = decideRound(r, proposals).choice_;
        if (c.iterate && r >= max_rounds_) c = RoundChoice{};   // plus de ronde
        if (c.iterate) {
            bool someone = false;
            for (const auto& p : proposals)
                for (const auto& n : c.again) someone = someone || p.getSender().name == n;
            if (!someone) c = RoundChoice{};
        }
        if (!c.iterate && c.accept.empty()) handleNoAgreement(r);
        return c;
    }

    /** Jamais appelée : decideRound() la remplace. */
    std::vector<std::string> selectProposals(const std::vector<ACLMessage>&) final { return {}; }

private:
    int max_rounds_;
};

} // namespace protocols
} // namespace gagent

#endif
