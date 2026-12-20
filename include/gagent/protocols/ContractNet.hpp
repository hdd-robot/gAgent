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
 *  Contract Net itéré (IteratedContractNet.hpp) : au lieu de choisir, une
 *  nouvelle ronde de CFP part vers une partie de ceux qui ont proposé ; les
 *  autres reçoivent REJECT_PROPOSAL. Le participant ci-dessous répond aux
 *  rondes suivantes dans la même conversation.
 *
 *  Annulation par l'initiateur (cancel()), avant le résultat :
 *      |-- CANCEL --------->|
 *      |<-- INFORM ---------|   confirmée (:in-reply-to du CANCEL)
 *      |<-- FAILURE --------|   refusée : le résultat viendra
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
 *  Tâche longue : decide() rend Decision::Defer, handleDeferred() lance le
 *  travail, respond() donne le résultat depuis n'importe quel thread ;
 *  handleCancel() et confirmCancel() traitent l'annulation. Même contrat que
 *  RequestParticipant (voir Request.hpp).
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
#include <gagent/protocols/LanguageCheck.hpp>
#include <gagent/protocols/Reply.hpp>
#include <gagent/utils/Logger.hpp>
#include <gagent/protocols/SubConversations.hpp>
#include <gagent/protocols/DeferredReplies.hpp>

#include <algorithm>
#include <atomic>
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
    /**
     * Le CFP n'est pas parti vers un invité (envoi refusé par le transport) :
     * il n'est pas attendu. `failure` est un FAILURE fabriqué sur place,
     * contenu `(not-sent <invité>)`. Par défaut : handleRefuse(), comme pour un
     * invité qui ne fait pas d'offre.
     */
    virtual void handleNotSent(const ACLMessage& failure) { handleRefuse(failure); }

    /**
     * Le délai du résultat est passé sans réponse de ce gagnant. Un CANCEL
     * lui est envoyé ; sa réponse arrive par handleCancelConfirmed() ou
     * handleCancelRefused() (son résultat est alors attendu de nouveau).
     */
    virtual void handleResultTimeout(const std::string& /*participant*/) {}

    /** Un participant confirme l'annulation : pas de résultat de sa part. */
    virtual void handleCancelConfirmed(const ACLMessage& /*msg*/) {}
    /** Un participant refuse l'annulation : son résultat viendra. */
    virtual void handleCancelRefused  (const ACLMessage& /*msg*/) {}

    /**
     * Demande l'annulation : CANCEL part au prochain tour, vers tous les
     * participants qui n'ont pas refusé si les offres sont encore attendues,
     * sinon vers les gagnants dont le résultat manque. Thread-safe, tant que
     * le behaviour existe.
     * @return faux si le protocole est fini
     */
    bool cancel() {
        if (done_) return false;
        cancel_requested_ = true;
        restart();
        return true;
    }

    // -- Behaviour interface ---------------------------------------------------

    void action() override
    {
        for (;;) {
            switch (state_) {

            case State::SEND_CFP: {
                if (cancel_requested_) { state_ = State::DONE; continue; }   // rien n'est parti
                if (conv_id_.empty()) conv_id_ = makeConversationId(this_agent, "cnp", my_name_);
                cfp_.setConversationId(conv_id_);
                cfp_.setSender(AgentIdentifier{my_name_});
                cfp_.setReplyWith(cfpTag());
                cfp_.setProtocol(protocol_);

                // Réclamer la conversation avant d'envoyer le CFP : les
                // réponses (PROPOSE, REFUSE, INFORM...) nous sont aiguillées.
                claim(messaging::MessageTemplate::conversationReplies(conv_id_,
                    {ACLMessage::Performative::CFP, ACLMessage::Performative::ACCEPT_PROPOSAL, ACLMessage::Performative::REJECT_PROPOSAL}));

                responded_ = 0;
                for (auto& p : participants_) {
                    if (sendTraced(this_agent, p.name, cfp_)) continue;
                    // CFP pas parti : cet invité ne fera pas d'offre, il n'est
                    // pas attendu.
                    if (answered_.insert(p.name).second) ++responded_;
                    refused_.insert(p.name);
                    handleNotSent(notSentFailure(cfp_, p.name));
                }

                // :reply-by du CFP, s'il est donné, est le délai des offres.
                deadline_  = replyDeadline(cfp_, now()).value_or(
                    now() + std::chrono::milliseconds(proposal_timeout_ms_));
                state_ = State::WAIT_PROPOSALS;
                continue;
            }

            case State::WAIT_PROPOSALS: {
                while (responded_ < (int)participants_.size()) {
                    auto opt = receive();
                    if (!opt) break;
                    if (round_ > 1 && !answersThisRound(*opt)) continue;   // ronde passée
                    auto p = opt->getPerformative();
                    if (p != ACLMessage::Performative::PROPOSE &&
                        p != ACLMessage::Performative::REFUSE &&
                        p != ACLMessage::Performative::NOT_UNDERSTOOD) continue;
                    // Une réponse par invité : celle d'un agent qui n'est pas
                    // invité, ou une seconde réponse, est ignorée.
                    const std::string who = opt->getSender().name;
                    if (!invited(who) || !answered_.insert(who).second) {
                        LOG_JSON_WARNING("cnp_ignored", {"subject", my_name_}, {"from", who}, {"conv", conv_id_},
                                 {"perf", ACLMessage::performativeToString(p)});
                        continue;
                    }
                    if (p == ACLMessage::Performative::PROPOSE) {
                        proposals_.push_back(*opt);
                    } else {
                        refused_.insert(who);
                        handleRefuse(*opt);
                    }
                    ++responded_;
                }
                if (cancel_requested_.exchange(false)) {
                    for (auto& p : participants_)
                        if (!refused_.count(p.name)) sendCancel(p.name);
                    deadline_ = now() + std::chrono::milliseconds(proposal_timeout_ms_);
                    state_ = State::WAIT_CANCEL;
                    continue;
                }
                if (responded_ >= (int)participants_.size() || now() >= deadline_) {
                    state_ = State::HANDLE_PROPOSALS;
                    continue;
                }
                blockUntil(deadline_);
                return;
            }

            case State::WAIT_CANCEL: {   // annulé avant le choix d'une offre
                while (!cancelling_.empty()) {
                    auto opt = receive();
                    if (!opt) break;
                    const std::string who = opt->getSender().name;
                    const auto p = opt->getPerformative();
                    if (opt->getInReplyTo() == cancelTag()) {
                        if (!cancelling_.erase(who)) continue;
                        if (p == ACLMessage::Performative::INFORM) handleCancelConfirmed(*opt);
                        else                                       handleCancelRefused(*opt);
                    } else if (p == ACLMessage::Performative::REFUSE ||
                               p == ACLMessage::Performative::NOT_UNDERSTOOD) {
                        cancelling_.erase(who);
                        handleRefuse(*opt);
                    }
                    // une offre qui a croisé le CANCEL est ignorée
                }
                if (cancelling_.empty() || now() >= deadline_) {
                    state_ = State::DONE;
                    continue;
                }
                blockUntil(deadline_);
                return;
            }

            case State::HANDLE_PROPOSALS: {
                RoundChoice choice = chooseRound(proposals_);
                rejectSilent();
                if (choice.iterate && startNextRound(choice)) {
                    state_ = State::WAIT_PROPOSALS;
                    continue;
                }
                std::set<std::string> accept_set;
                if (!choice.iterate)
                    accept_set.insert(choice.accept.begin(), choice.accept.end());

                // Envoyer accept / reject aux participants qui ont proposé
                for (auto& prop : proposals_) {
                    std::string pname = prop.getSender().name;
                    if (accept_set.count(pname)) {
                        ACLMessage acc = prop.createReply(ACLMessage::Performative::ACCEPT_PROPOSAL);
                        acc.setSender(AgentIdentifier{my_name_});
                        sendReply(this_agent, prop, acc);
                        accepted_.push_back(pname);
                        running_.insert(pname);
                    } else {
                        ACLMessage rej = prop.createReply(ACLMessage::Performative::REJECT_PROPOSAL);
                        rej.setSender(AgentIdentifier{my_name_});
                        sendReply(this_agent, prop, rej);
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
                    const std::string who = opt->getSender().name;
                    if (cancelling_.count(who) && opt->getInReplyTo() == cancelTag()) {
                        cancelling_.erase(who);
                        if (p == ACLMessage::Performative::INFORM) {
                            running_.erase(who);
                            handleCancelConfirmed(*opt);
                            --results_pending_;
                        } else {
                            // Refusée : le résultat viendra peut-être. Il est
                            // attendu encore un délai de résultat ; après un
                            // abandon au délai (gave_up_), il n'y en a pas
                            // d'autre : la négociation finit à cette échéance.
                            result_deadline_ = now() + std::chrono::milliseconds(result_timeout_ms_);
                            handleCancelRefused(*opt);
                        }
                        continue;
                    }
                    if (p == ACLMessage::Performative::INFORM ||
                        p == ACLMessage::Performative::FAILURE) {
                        // Un résultat par gagnant : celui d'un autre agent, ou
                        // un second, est ignoré.
                        if (!running_.count(who)) {
                            LOG_JSON_WARNING("cnp_ignored", {"subject", my_name_}, {"from", who}, {"conv", conv_id_},
                                     {"perf", ACLMessage::performativeToString(p)});
                            continue;
                        }
                        running_.erase(who);
                        cancelling_.erase(who);   // résultat qui a croisé le CANCEL
                        if (p == ACLMessage::Performative::INFORM) handleInform(*opt);
                        else                                       handleFailure(*opt);
                        --results_pending_;
                    }
                }
                if (cancel_requested_.exchange(false) && results_pending_ > 0) {
                    for (const auto& who : running_)
                        if (!cancelling_.count(who)) sendCancel(who);
                    result_deadline_ = std::max(
                        result_deadline_, now() + std::chrono::milliseconds(proposal_timeout_ms_));
                }
                if (results_pending_ > 0 && now() >= result_deadline_ && !gave_up_) {
                    // Délai du résultat : les gagnants muets sont signalés, et
                    // reçoivent CANCEL - sans lui, ils finiraient la tâche pour
                    // rien. Leur réponse est attendue encore un délai d'offre.
                    gave_up_ = true;
                    const std::set<std::string> silent = running_;
                    for (const auto& who : silent) {
                        handleResultTimeout(who);
                        if (!cancelling_.count(who)) sendCancel(who);
                    }
                    result_deadline_ = now() + std::chrono::milliseconds(proposal_timeout_ms_);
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
                sub_.close();
                return;
            }
        }
    }

    bool done() override { return done_; }

    /** Vide avant l'envoi du CFP, sauf après setParentConversation(). */
    const std::string& conversationId() const { return conv_id_; }

    /**
     * Ouvre cette conversation au sein de 'parent' : elle sera annulée avec
     * elle (SubConversations.hpp). Une fois, avant addBehaviour().
     */
    void setParentConversation(const std::string& parent) {
        conv_id_ = sub_.open(this_agent->subConversations(), parent, makeConversationId(this_agent, "cnp", my_name_), !conv_id_.empty(),
                             [this] { cancel(); });
    }

protected:
    /** Issue d'une ronde : accepter des offres, ou relancer une ronde. */
    struct RoundChoice {
        std::vector<std::string> accept;    ///< offres acceptées (les autres sont rejetées)
        bool                     iterate = false;
        std::vector<std::string> again;     ///< ronde suivante : parmi ceux qui ont proposé
        ACLMessage               cfp;       ///< CFP de la ronde suivante
    };

    /**
     * Décide d'une ronde. Par défaut : selectProposals(), sans nouvelle
     * ronde. IteratedContractNetInitiator la remplace.
     */
    virtual RoundChoice chooseRound(const std::vector<ACLMessage>& proposals) {
        RoundChoice c;
        c.accept = selectProposals(proposals);
        return c;
    }

    /** Protocole écrit dans le CFP et le CANCEL ; avant l'envoi du CFP. */
    void setProtocolName(std::string protocol) { protocol_ = std::move(protocol); }

    /** Numéro de la ronde en cours, à partir de 1. */
    int currentRound() const { return round_; }

private:
    std::string cancelTag() const { return "cancel-" + conv_id_; }

    /** :reply-with du CFP de la ronde en cours ; la première garde "cfp-<conv>". */
    std::string cfpTag() const {
        return round_ == 1 ? "cfp-" + conv_id_ : "cfp-" + conv_id_ + "-" + std::to_string(round_);
    }

    /** Vrai si `who` a reçu le CFP de la ronde en cours. */
    bool invited(const std::string& who) const {
        for (const auto& p : participants_)
            if (p.name == who) return true;
        return false;
    }

    /** Vrai si `msg` répond au CFP de la ronde en cours. */
    bool answersThisRound(const ACLMessage& msg) const {
        if (!invited(msg.getSender().name)) return false;
        return msg.getInReplyTo().empty() || msg.getInReplyTo() == cfpTag();
    }

    /**
     * Ronde suivante : REJECT_PROPOSAL à ceux qui ont proposé sans être
     * retenus, nouveau CFP aux autres, dans la même conversation.
     * @return faux si personne n'est retenu (la négociation s'arrête)
     */
    bool startNextRound(const RoundChoice& choice) {
        std::set<std::string> keep;
        for (const auto& prop : proposals_)
            if (std::find(choice.again.begin(), choice.again.end(), prop.getSender().name)
                    != choice.again.end())
                keep.insert(prop.getSender().name);
        if (keep.empty()) return false;

        for (const auto& prop : proposals_) {
            if (keep.count(prop.getSender().name)) continue;
            ACLMessage rej = prop.createReply(ACLMessage::Performative::REJECT_PROPOSAL);
            rej.setSender(AgentIdentifier{my_name_});
            sendReply(this_agent, prop, rej);
        }

        // Leur offre tient jusqu'à la suivante : sans réponse à la nouvelle
        // ronde, c'est elle qui sera rejetée (rejectSilent()).
        for (const auto& prop : proposals_)
            if (keep.count(prop.getSender().name)) standing_.push_back(prop);

        ++round_;
        cfp_ = revised(choice.cfp);
        cfp_.setConversationId(conv_id_);
        cfp_.setSender(AgentIdentifier{my_name_});
        cfp_.setReplyWith(cfpTag());
        cfp_.setProtocol(protocol_);
        participants_.clear();
        for (const auto& name : keep) {
            participants_.push_back(AgentIdentifier{name});
            sendTraced(this_agent, name, cfp_);
        }
        proposals_.clear();
        answered_.clear();
        responded_ = 0;
        deadline_  = replyDeadline(cfp_, now()).value_or(
            now() + std::chrono::milliseconds(proposal_timeout_ms_));
        return true;
    }

    /**
     * Le CFP d'une nouvelle ronde : ce qu'il ne donne pas (langue, ontologie,
     * encodage, :reply-to, :reply-by, paramètres X-) est repris du précédent,
     * sauf un :reply-by absolu déjà passé.
     */
    ACLMessage revised(ACLMessage next) const {
        if (next.getLanguage().empty()) next.setLanguage(cfp_.getLanguage());
        if (next.getOntology().empty()) next.setOntology(cfp_.getOntology());
        if (next.getEncoding().empty()) next.setEncoding(cfp_.getEncoding());
        if (next.getReplyBy().empty()) {
            // Une date absolue déjà passée n'est pas reprise : la ronde
            // finirait avant d'avoir commencé. Elle a alors le délai des offres.
            const auto by = replyDeadline(cfp_, now());
            if (!by || now() < *by) next.setReplyBy(cfp_.getReplyBy());
        }
        if (next.getReplyTo().empty())
            for (const auto& a : cfp_.getReplyTo()) next.addReplyTo(a);
        for (const auto& [name, value] : cfp_.getUserParameters())
            if (!next.getUserParameter(name)) next.setUserParameter(name, value);
        return next;
    }

    /**
     * Fin d'une ronde : REJECT_PROPOSAL à ceux qui étaient retenus et n'ont
     * pas répondu à temps. Sans lui, ils attendraient une décision jusqu'à
     * leur propre délai.
     */
    void rejectSilent() {
        for (const auto& old : standing_) {
            const std::string who = old.getSender().name;
            bool answered = refused_.count(who) != 0;
            for (const auto& prop : proposals_) answered = answered || prop.getSender().name == who;
            if (answered) continue;
            ACLMessage rej = old.createReply(ACLMessage::Performative::REJECT_PROPOSAL);
            rej.setSender(AgentIdentifier{my_name_});
            sendReply(this_agent, old, rej);
        }
        standing_.clear();
    }

    void sendCancel(const std::string& who) {
        ACLMessage c(ACLMessage::Performative::CANCEL);
        c.setSender(AgentIdentifier{my_name_});
        c.addReceiver(AgentIdentifier{who});
        c.setConversationId(conv_id_);
        c.setReplyWith(cancelTag());
        c.setProtocol(protocol_);
        sendTraced(this_agent, who, c);
        cancelling_.insert(who);
    }

    enum class State { SEND_CFP, WAIT_PROPOSALS, WAIT_CANCEL, HANDLE_PROPOSALS, WAIT_RESULTS, DONE };

    std::string                  my_name_;
    ACLMessage                   cfp_;
    std::vector<AgentIdentifier> participants_;
    int                          proposal_timeout_ms_;
    int                          result_timeout_ms_;

    State             state_ = State::SEND_CFP;
    std::atomic<bool> done_{false};
    std::atomic<bool> cancel_requested_{false};
    std::string       conv_id_;
    SubConversation   sub_;
    std::string       protocol_ = "fipa-contract-net";
    int               round_    = 1;

    std::vector<ACLMessage> proposals_;
    std::vector<ACLMessage> standing_;      // offres de la ronde passée, de ceux qui sont retenus
    std::vector<std::string> accepted_;
    std::set<std::string>    answered_;     // invités qui ont répondu au CFP de la ronde
    bool                     gave_up_ = false;   // délai du résultat passé, CANCEL envoyé aux muets
    std::set<std::string>    refused_;      // participants qui ont refusé le CFP
    std::set<std::string>    running_;      // gagnants dont le résultat manque
    std::set<std::string>    cancelling_;   // CANCEL envoyé, réponse attendue
    int  responded_       = 0;
    int  results_pending_ = 0;

    time::TimePoint deadline_{};
    time::TimePoint result_deadline_{};
};


// -- ContractNetParticipant ---------------------------------------------------

class ContractNetParticipant : public Behaviour {
public:
    enum class Decision {
        Reply,   ///< executeTask() rend le résultat tout de suite
        Defer,   ///< résultat plus tard, par respond()
    };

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
     * S'exécute sur le thread de l'agent : une tâche longue doit être
     * différée (voir decide()) ; executeTask() n'est alors pas appelée.
     */
    virtual ACLMessage executeTask(const ACLMessage& accept) = 0;

    /** Offre acceptée : exécuter tout de suite (défaut) ou différer. */
    virtual Decision decide(const ACLMessage& /*accept*/) { return Decision::Reply; }

    /** Tâche différée : lancer le travail sans bloquer. */
    virtual void handleDeferred(const ACLMessage& /*accept*/) {}

    /**
     * L'échéance :reply-by de l'ACCEPT_PROPOSAL est passée avant le résultat
     * d'une tâche différée : arrêter le travail. L'initiateur reçoit FAILURE,
     * contenu (expired), et un respond() tardif rend faux.
     */
    virtual void handleExpired(const ACLMessage& /*accept*/) {}

    /**
     * CANCEL pendant une tâche différée. Vrai : le travail va s'arrêter,
     * confirmCancel() doit suivre (ou respond() s'il a fini entre-temps) ;
     * faux (défaut) : refusé (FAILURE), le travail continue.
     * Un CANCEL reçu avant l'attribution est confirmé sans appeler ceci.
     */
    virtual bool handleCancel(const ACLMessage& /*cancel*/) { return false; }

    // -- Résultat différé ------------------------------------------------------

    /**
     * Résultat d'une tâche différée (INFORM ou FAILURE) ; thread-safe, tant
     * que le behaviour existe. Voir RequestParticipant::respond().
     * @return faux si la tâche n'attend pas (ou plus) de résultat
     */
    bool respond(const std::string& conversation_id, ACLMessage result) {
        if (!deferred_.respond(conversation_id, std::move(result))) return false;
        restart();
        return true;
    }

    /** Confirme l'annulation demandée : le travail est arrêté ; thread-safe. */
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
                if (answeredNotUnderstood(this_agent, my_name_, msg)) continue;
                // Arrivé après son :reply-by : une offre ne compterait plus.
                if (arrivedTooLate(my_name_, msg, now())) continue;

                ACLMessage resp = prepareProposal(msg);
                resp.setSender(AgentIdentifier{my_name_});
                resp.setConversationId(msg.getConversationId());
                resp.setInReplyTo(msg.getReplyWith());

                if (resp.getPerformative() == ACLMessage::Performative::REFUSE) {
                    sendReply(this_agent, msg, resp);
                    finish();   // refus -> protocole terminé pour ce participant
                    return;
                }

                conv_id_   = msg.getConversationId();
                // L'initiateur, ou les agents que son :reply-to désigne : la
                // suite de la négociation se fait avec eux.
                initiator_ = replyNames(msg);
                // Réclamer la conversation avant d'envoyer l'offre, et libérer
                // les CFP : ce participant ne mène qu'une négociation ; un
                // autre CFP revient à un autre behaviour (ou à la file par défaut).
                if (conv_id_.empty()) {
                    // CFP sans conversation-id (la norme le permet) : la suite
                    // se reconnaît à son expéditeur et à l'étiquette de notre
                    // offre, que sa réponse reprend en :in-reply-to.
                    if (resp.getReplyWith().empty())
                        resp.setReplyWith(makeConversationId(this_agent, "prop", my_name_));
                    claim(messaging::MessageTemplate::withoutConversation(
                        msg.getSender().name, resp.getReplyWith(),
                        {ACLMessage::Performative::ACCEPT_PROPOSAL,
                         ACLMessage::Performative::REJECT_PROPOSAL,
                         ACLMessage::Performative::CANCEL}));
                }
                claim(messaging::MessageTemplate::conversation(conv_id_));
                unclaim(cfpRule());
                unclaim(iteratedCfpRule());
                unclaim(cfpFallbackRule());
                sendTo(this_agent, initiator_, resp);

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
                if (p == ACLMessage::Performative::CANCEL) {   // rien n'est commencé
                    ACLMessage ok = msg.createReply(ACLMessage::Performative::INFORM);
                    ok.setSender(AgentIdentifier{my_name_});
                    ok.setContent("cancelled");
                    sendReply(this_agent, msg, ok);   // à celui qui annule
                    finish();
                    return;
                }
                if (p == ACLMessage::Performative::ACCEPT_PROPOSAL) {
                    // Ouverte avant decide() : le travail peut finir avant son retour.
                    deferred_.open(msg);
                    if (decide(msg) == Decision::Defer) {
                        state_ = State::EXECUTING;
                        // :reply-by : passé cette échéance, plus personne n'attend le résultat.
                        accept_       = msg;
                        task_expires_ = replyDeadline(msg, now());
                        handleDeferred(msg);
                        return;   // pas de block() : résultat peut-être déjà prêt
                    }
                    deferred_.forget(conv_id_);
                    ACLMessage result = executeTask(msg);
                    result.setSender(AgentIdentifier{my_name_});
                    result.setConversationId(conv_id_);
                    result.setInReplyTo(msg.getReplyWith());
                    answer(msg, result);
                    finish();
                    return;
                }
                if (p == ACLMessage::Performative::REJECT_PROPOSAL) {
                    finish();
                    return;
                }
                if (p == ACLMessage::Performative::CFP) {   // nouvelle ronde (Contract Net itéré)
                    // Langue ou contenu incompris, comme au premier CFP :
                    // NOT_UNDERSTOOD est parti, la négociation finit ici.
                    if (answeredNotUnderstood(this_agent, my_name_, msg)) {
                        finish();
                        return;
                    }
                    if (arrivedTooLate(my_name_, msg, now())) continue;   // ronde déjà close
                    ACLMessage resp = prepareProposal(msg);
                    resp.setSender(AgentIdentifier{my_name_});
                    resp.setConversationId(conv_id_);
                    resp.setInReplyTo(msg.getReplyWith());
                    answer(msg, resp);
                    if (resp.getPerformative() == ACLMessage::Performative::REFUSE) {
                        finish();
                        return;
                    }
                    deadline_ = now() + std::chrono::milliseconds(timeout_ms_);
                }
            }
            if (now() >= *deadline_) { finish(); return; }   // pas de décision
            blockUntil(*deadline_);
            return;
        }

        case State::EXECUTING: {
            auto ready = deferred_.takeReady();
            if (!ready.empty()) {
                ACLMessage& result = ready.front().reply;
                result.setSender(AgentIdentifier{my_name_});
                result.setConversationId(conv_id_);
                if (result.getInReplyTo().empty())
                    result.setInReplyTo(ready.front().request.getReplyWith());
                // Une annulation confirmée revient à celui qui a envoyé le CANCEL.
                if (ready.front().cancelled) sendReply(this_agent, ready.front().to, result);
                else                         answer(ready.front().request, result);
                finish();
                return;
            }
            while (auto opt = receive()) {
                if (opt->getPerformative() != ACLMessage::Performative::CANCEL) continue;
                if (!deferred_.noteCancel(*opt)) continue;   // résultat déjà déposé
                if (handleCancel(*opt) || !deferred_.waiting(conv_id_)) continue;
                ACLMessage no = opt->createReply(ACLMessage::Performative::FAILURE);
                no.setSender(AgentIdentifier{my_name_});
                sendReply(this_agent, *opt, no);   // à celui qui annule
            }
            if (task_expires_ && now() >= *task_expires_ && deferred_.expire(conv_id_)) {
                LOG_JSON_WARNING("request_expired", {"subject", my_name_},
                         {"from", accept_.getSender().name}, {"conv", conv_id_});
                sendExpired(this_agent, my_name_, accept_);
                handleExpired(accept_);
                finish();
                return;
            }
            // respond() et confirmCancel() réveillent ; sinon l'échéance.
            if (task_expires_) blockUntil(*task_expires_);
            else               block();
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
    static messaging::MessageTemplate iteratedCfpRule() {
        return messaging::MessageTemplate::forProtocol(
            "fipa-iterated-contract-net", {ACLMessage::Performative::CFP});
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
        claim(iteratedCfpRule());
        claim(cfpFallbackRule());
    }

    void finish() {
        done_ = true;
        releaseInbox();
    }

    /** Réponse à `msg` : aux agents de son :reply-to, sinon à l'initiateur. */
    void answer(const ACLMessage& msg, const ACLMessage& reply) {
        if (msg.getReplyTo().empty()) sendTo(this_agent, initiator_, reply);
        else                          sendReply(this_agent, msg, reply);
    }

    enum class State { WAIT_CFP, WAIT_DECISION, EXECUTING };

    std::string my_name_;
    int         timeout_ms_;
    State       state_    = State::WAIT_CFP;
    bool        done_     = false;
    bool        claimed_  = false;
    std::string conv_id_;
    std::vector<std::string> initiator_;
    std::optional<time::TimePoint> deadline_;
    DeferredReplies deferred_;
    ACLMessage      accept_;                         // l'attribution d'une tâche différée
    std::optional<time::TimePoint> task_expires_;    // son :reply-by
};

} // namespace protocols
} // namespace gagent

#endif /* GAGENT_PROTOCOLS_CONTRACTNET_HPP_ */
