/*
 * ContractNet.hpp - Protocole FIPA Contract Net (FIPA SC00029H)
 *
 * Deux classes Behaviour réutilisables :
 *
 *   ContractNetInitiator  - envoie un CFP, collecte les offres, sélectionne,
 *                           envoie accept/reject, attend le résultat
 *
 *   ContractNetParticipant - reçoit les CFP, propose ou refuse,
 *                            exécute si accepté, rapporte le résultat
 *
 * -- Flux FIPA --------------------------------------------------------------
 *
 *  Initiateur          Participants
 *      |                    |
 *      |-- CFP ------------>|   "qui peut faire X ?"
 *      |                    |
 *      |<-- PROPOSE --------|   offre avec contenu libre
 *      |<-- REFUSE ---------|   (optionnel)
 *      |
 *      |  [selectProposals() choisit le(s) gagnant(s)]
 *      |
 *      |-- ACCEPT_PROPOSAL >|   au(x) gagnant(s)
 *      |-- REJECT_PROPOSAL >|   aux autres
 *      |
 *      |<-- INFORM ---------|   résultat de l'exécution
 *      |<-- FAILURE --------|   (si la tâche a échoué)
 *
 * -- Usage ------------------------------------------------------------------
 *
 *  // Initiateur
 *  class MyInitiator : public ContractNetInitiator {
 *  public:
 *      MyInitiator(Agent* ag, std::string my_name, ACLMessage cfp,
 *                  std::vector<AgentIdentifier> participants)
 *          : ContractNetInitiator(ag, my_name, cfp, participants) {}
 *
 *      std::vector<std::string> selectProposals(
 *              const std::vector<ACLMessage>& proposals) override {
 *          // Retourner les noms des agents à accepter
 *          return { proposals[0].getSender().name }; // ex: prendre le premier
 *      }
 *
 *      void handleInform(const ACLMessage& msg) override {
 *          std::cout << "Résultat : " << msg.getContent() << "\n";
 *      }
 *  };
 *
 *  // Participant
 *  class MyParticipant : public ContractNetParticipant {
 *  public:
 *      MyParticipant(Agent* ag, std::string my_name)
 *          : ContractNetParticipant(ag, my_name) {}
 *
 *      ACLMessage prepareProposal(const ACLMessage& cfp) override {
 *          ACLMessage prop(ACLMessage::Performative::PROPOSE);
 *          prop.setContent("coût : 42");
 *          return prop;
 *      }
 *      ACLMessage executeTask(const ACLMessage& accept) override {
 *          ACLMessage result(ACLMessage::Performative::INFORM);
 *          result.setContent("tâche exécutée");
 *          return result;
 *      }
 *  };
 *
 * -- Exécution --------------------------------------------------------------
 *
 *  Behaviours coopératifs : les délais (offres, résultats, CFP) sont des
 *  échéances en temps de l'exécuteur (réel ou virtuel), jamais une attente
 *  dans action(). Les réponses sont aiguillées par conversation-id ; les CFP
 *  vers le participant par protocole (voir Mailbox.hpp).
 */

#ifndef GAGENT_PROTOCOLS_CONTRACTNET_HPP_
#define GAGENT_PROTOCOLS_CONTRACTNET_HPP_

#include <gagent/core/Behaviour.hpp>
#include <gagent/messaging/ACLMessage.hpp>
#include <gagent/messaging/AgentIdentifier.hpp>
#include <gagent/messaging/Mailbox.hpp>
#include <gagent/protocols/ConversationId.hpp>

#include <string>
#include <vector>
#include <set>
#include <chrono>
#include <iostream>

namespace gagent {
namespace protocols {

// -- ContractNetInitiator -----------------------------------------------------

class ContractNetInitiator : public Behaviour {
public:
    /**
     * @param ag                  pointeur vers l'agent
     * @param my_name             nom de l'initiateur (= nom de sa file)
     * @param cfp                 message CFP à envoyer (content déjà rempli)
     * @param participants        liste des agents destinataires
     * @param proposal_timeout_ms délai max pour recevoir toutes les offres (ms)
     * @param result_timeout_ms   délai max pour recevoir le résultat (ms)
     */
    ContractNetInitiator(Agent*                          ag,
                         std::string                     my_name,
                         ACLMessage                      cfp,
                         std::vector<AgentIdentifier>    participants,
                         int proposal_timeout_ms = 5000,
                         int result_timeout_ms   = 10000)
        : Behaviour(ag)
        , my_name_(std::move(my_name))
        , cfp_(std::move(cfp))
        , participants_(std::move(participants))
        , proposal_timeout_ms_(proposal_timeout_ms)
        , result_timeout_ms_(result_timeout_ms)
    {
        listen(my_name_);
    }

    // -- À surcharger ---------------------------------------------------------

    /**
     * Appelé quand toutes les offres sont reçues (ou timeout).
     * @param proposals  messages PROPOSE reçus
     * @return noms des agents dont l'offre est acceptée (vide = tout rejeter)
     */
    virtual std::vector<std::string> selectProposals(
            const std::vector<ACLMessage>& proposals) = 0;

    virtual void handleInform (const ACLMessage& /*msg*/) {}
    virtual void handleFailure(const ACLMessage& /*msg*/) {}
    virtual void handleRefuse (const ACLMessage& /*msg*/) {}

    // -- Behaviour interface ---------------------------------------------------

    void action() override
    {
        for (;;) {
            switch (state_) {

            case State::SEND_CFP: {
                conv_id_ = makeConversationId(this_agent, "cnp", my_name_);
                cfp_.setConversationId(conv_id_);
                cfp_.setSender(AgentIdentifier{my_name_});
                cfp_.setReplyWith("cfp-" + conv_id_);
                cfp_.setProtocol("fipa-contract-net");

                // Réclamer la conversation avant d'envoyer le CFP : les
                // réponses (PROPOSE, REFUSE, INFORM...) nous sont aiguillées.
                claim(messaging::MessageTemplate::conversation(conv_id_));

                for (auto& p : participants_)
                    this_agent->transport().send(p.name, cfp_);

                deadline_  = now() + std::chrono::milliseconds(proposal_timeout_ms_);
                responded_ = 0;
                state_ = State::WAIT_PROPOSALS;
                continue;
            }

            case State::WAIT_PROPOSALS: {
                while (responded_ < (int)participants_.size()) {
                    auto opt = receive();
                    if (!opt) break;
                    auto p = opt->getPerformative();
                    if (p == ACLMessage::Performative::PROPOSE) {
                        proposals_.push_back(*opt);
                        ++responded_;
                    } else if (p == ACLMessage::Performative::REFUSE ||
                               p == ACLMessage::Performative::NOT_UNDERSTOOD) {
                        handleRefuse(*opt);
                        ++responded_;
                    }
                }
                if (responded_ >= (int)participants_.size() || now() >= deadline_) {
                    state_ = State::HANDLE_PROPOSALS;
                    continue;
                }
                blockUntil(deadline_);
                return;
            }

            case State::HANDLE_PROPOSALS: {
                auto accepted_names = selectProposals(proposals_);
                std::set<std::string> accept_set(accepted_names.begin(), accepted_names.end());

                // Envoyer accept / reject aux participants qui ont proposé
                for (auto& prop : proposals_) {
                    std::string pname = prop.getSender().name;
                    if (accept_set.count(pname)) {
                        ACLMessage acc = prop.createReply(ACLMessage::Performative::ACCEPT_PROPOSAL);
                        acc.setSender(AgentIdentifier{my_name_});
                        this_agent->transport().send(pname, acc);
                        accepted_.push_back(pname);
                    } else {
                        ACLMessage rej = prop.createReply(ACLMessage::Performative::REJECT_PROPOSAL);
                        rej.setSender(AgentIdentifier{my_name_});
                        this_agent->transport().send(pname, rej);
                    }
                }

                if (accepted_.empty()) {
                    state_ = State::DONE;
                } else {
                    result_deadline_ = now() + std::chrono::milliseconds(result_timeout_ms_);
                    results_pending_ = static_cast<int>(accepted_.size());
                    state_ = State::WAIT_RESULTS;
                }
                continue;
            }

            case State::WAIT_RESULTS: {
                while (results_pending_ > 0) {
                    auto opt = receive();
                    if (!opt) break;
                    auto p = opt->getPerformative();
                    if (p == ACLMessage::Performative::INFORM) {
                        handleInform(*opt);
                        --results_pending_;
                    } else if (p == ACLMessage::Performative::FAILURE) {
                        handleFailure(*opt);
                        --results_pending_;
                    }
                }
                if (results_pending_ <= 0 || now() >= result_deadline_) {
                    state_ = State::DONE;
                    continue;
                }
                blockUntil(result_deadline_);
                return;
            }

            case State::DONE:
                done_ = true;
                releaseInbox();   // réponses tardives -> file par défaut (tracées)
                return;
            }
        }
    }

    bool done() override { return done_; }

private:
    enum class State { SEND_CFP, WAIT_PROPOSALS, HANDLE_PROPOSALS, WAIT_RESULTS, DONE };

    std::string                  my_name_;
    ACLMessage                   cfp_;
    std::vector<AgentIdentifier> participants_;
    int                          proposal_timeout_ms_;
    int                          result_timeout_ms_;

    State       state_    = State::SEND_CFP;
    bool        done_     = false;
    std::string conv_id_;

    std::vector<ACLMessage> proposals_;
    std::vector<std::string> accepted_;
    int  responded_       = 0;
    int  results_pending_ = 0;

    time::TimePoint deadline_{};
    time::TimePoint result_deadline_{};
};


// -- ContractNetParticipant ---------------------------------------------------

class ContractNetParticipant : public Behaviour {
public:
    /**
     * @param ag          pointeur vers l'agent
     * @param my_name     nom du participant (= nom de sa file)
     * @param timeout_ms  délai d'attente max du CFP, puis de la décision (ms)
     */
    ContractNetParticipant(Agent*       ag,
                           std::string  my_name,
                           int          timeout_ms = 8000)
        : Behaviour(ag)
        , my_name_(std::move(my_name))
        , timeout_ms_(timeout_ms)
    {
        listen(my_name_);
    }

    // -- À surcharger ---------------------------------------------------------

    /**
     * Évaluer le CFP et retourner une réponse.
     * @param cfp  message CFP reçu
     * @return ACLMessage avec performatif PROPOSE (content = offre)
     *         ou REFUSE (content = raison du refus)
     */
    virtual ACLMessage prepareProposal(const ACLMessage& cfp) = 0;

    /**
     * Exécuter la tâche assignée par l'ACCEPT_PROPOSAL.
     * @param accept  message ACCEPT_PROPOSAL reçu
     * @return ACLMessage avec performatif INFORM (content = résultat)
     *         ou FAILURE (content = raison de l'échec)
     */
    virtual ACLMessage executeTask(const ACLMessage& accept) = 0;

    // -- Behaviour interface ---------------------------------------------------

    void onStart() override { ensureClaimed(); }

    void action() override
    {
        ensureClaimed();
        if (!deadline_) deadline_ = now() + std::chrono::milliseconds(timeout_ms_);

        switch (state_) {

        case State::WAIT_CFP: {
            while (auto opt = receive()) {
                const ACLMessage& msg = *opt;
                if (msg.getPerformative() != ACLMessage::Performative::CFP) continue;

                ACLMessage resp = prepareProposal(msg);
                resp.setSender(AgentIdentifier{my_name_});
                resp.setConversationId(msg.getConversationId());
                resp.setInReplyTo(msg.getReplyWith());

                if (resp.getPerformative() == ACLMessage::Performative::REFUSE) {
                    this_agent->transport().send(msg.getSender().name, resp);
                    finish();   // refus -> protocole terminé pour ce participant
                    return;
                }

                conv_id_   = msg.getConversationId();
                initiator_ = msg.getSender().name;
                // Réclamer la conversation avant d'envoyer l'offre, et libérer
                // les CFP : ce participant ne mène qu'une négociation ; un
                // autre CFP revient à un autre behaviour (ou à la file par défaut).
                claim(messaging::MessageTemplate::conversation(conv_id_));
                unclaim(cfpRule());
                unclaim(cfpFallbackRule());
                this_agent->transport().send(initiator_, resp);

                state_    = State::WAIT_DECISION;
                deadline_ = now() + std::chrono::milliseconds(timeout_ms_);
                break;
            }
            if (state_ == State::WAIT_CFP) {
                if (now() >= *deadline_) { finish(); return; }   // pas de CFP
                blockUntil(*deadline_);
                return;
            }
            [[fallthrough]];
        }

        case State::WAIT_DECISION: {
            while (auto opt = receive()) {
                const ACLMessage& msg = *opt;
                auto p = msg.getPerformative();
                if (p == ACLMessage::Performative::ACCEPT_PROPOSAL) {
                    ACLMessage result = executeTask(msg);
                    result.setSender(AgentIdentifier{my_name_});
                    result.setConversationId(conv_id_);
                    result.setInReplyTo(msg.getReplyWith());
                    this_agent->transport().send(initiator_, result);
                    finish();
                    return;
                }
                if (p == ACLMessage::Performative::REJECT_PROPOSAL) {
                    finish();
                    return;
                }
            }
            if (now() >= *deadline_) { finish(); return; }   // pas de décision
            blockUntil(*deadline_);
            return;
        }
        }
    }

    bool done() override { return done_; }

private:
    static messaging::MessageTemplate cfpRule() {
        return messaging::MessageTemplate::forProtocol(
            "fipa-contract-net", {ACLMessage::Performative::CFP});
    }
    // Compatibilité : CFP envoyé sans champ :protocol.
    static messaging::MessageTemplate cfpFallbackRule() {
        return messaging::MessageTemplate::forPerformatives(
            {ACLMessage::Performative::CFP});
    }

    void ensureClaimed() {
        if (claimed_) return;
        claimed_ = true;
        claim(cfpRule());
        claim(cfpFallbackRule());
    }

    void finish() {
        done_ = true;
        releaseInbox();
    }

    enum class State { WAIT_CFP, WAIT_DECISION };

    std::string my_name_;
    int         timeout_ms_;
    State       state_    = State::WAIT_CFP;
    bool        done_     = false;
    bool        claimed_  = false;
    std::string conv_id_;
    std::string initiator_;
    std::optional<time::TimePoint> deadline_;
};

} // namespace protocols
} // namespace gagent

#endif /* GAGENT_PROTOCOLS_CONTRACTNET_HPP_ */
