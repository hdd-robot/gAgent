/*
 * Mailbox.hpp - Boîte aux lettres d'une file : un seul lecteur + aiguillage
 *
 * Problème corrigé
 * ----------------
 * Avant la boîte aux lettres, chaque behaviour appelait directement
 * transport().receive(nom) : plusieurs threads lisaient le même socket ZMQ
 * PULL (comportement indéfini), et le premier réveillé emportait le message,
 * qu'il le concerne ou non. Un message lu par le mauvais behaviour était
 * écarté, donc perdu.
 *
 * Principe
 * --------
 *  - Une Mailbox par nom de file (Agent::mailbox(nom)). Elle est seule à
 *    recevoir les messages de ce nom :
 *      - livraison poussée (ITransport::bindPush) : le transport dépose
 *        chaque message par push() - lecteur ZMQ unique du processus,
 *        MockTransport synchrone, simulation ;
 *      - repli pour un transport sans livraison poussée : un thread propre à
 *        la boîte appelle transport.receive(nom).
 *  - Chaque behaviour ouvre une Inbox et y attache des règles
 *    (MessageTemplate). Un message est aiguillé vers une seule Inbox :
 *
 *      1. règle portant un conversation-id égal à celui du message ;
 *      2. sinon, règle portant le protocole du message ;
 *      3. sinon, règle portant une conversation mère du message (la plus
 *         proche d'abord) ;
 *      4. sinon, règle sans conversation-id ni protocole (performative...) ;
 *      5. sinon, file par défaut ('non réclamés').
 *
 *    À rang égal, la règle enregistrée la première l'emporte.
 *  - L'aiguillage suit les règles courantes : un
 *    message arrivé avant qu'une règle ne le réclame lui revient dès que la
 *    règle est posée ; les messages restants d'une Inbox fermée sont
 *    réaiguillés. La route de chaque message est gardée avec lui, et revue
 *    seulement quand une règle change. La boîte ne jette jamais un message
 *    réclamé.
 *  - La file par défaut est bornée (1000 messages, setUnclaimedLimit()) :
 *    pleine, elle perd son plus ancien message, avec une trace "acl_drop".
 *  - Réveil : chaque Inbox fournit un rappel (waker), appelé hors verrou
 *    quand un message lui revient. Les Inbox qui écoutent la file par défaut
 *    (listenUnclaimed) sont réveillées à chaque message non réclamé.
 *
 * Sûreté des threads : toutes les méthodes peuvent être appelées depuis
 * n'importe quel thread.
 */

#ifndef GAGENT_MAILBOX_HPP_
#define GAGENT_MAILBOX_HPP_

#include <gagent/messaging/ACLMessage.hpp>
#include <gagent/messaging/ITransport.hpp>

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>
#include <sys/types.h>

namespace gagent {
namespace messaging {

// -- MessageTemplate ----------------------------------------------------------

/**
 * @brief Critère de sélection d'un message (équivalent du MessageTemplate JADE).
 *
 * Un champ vide signifie 'indifférent'. Le rang d'aiguillage d'une règle
 * dépend des champs renseignés (voir tier()).
 */
struct MessageTemplate {
    std::string                            conversation_id;
    std::string                            protocol;
    std::vector<ACLMessage::Performative>  performatives;
    std::string                            sender;
    std::string                            conversation_root;   // elle et ses filles
    bool                                   nothing = false;     // n'accepte aucun message
    bool                                   no_conversation = false;   // seulement sans conversation-id
    std::string                            in_reply_to;         // avec no_conversation : voir withoutConversation()

    /** Vrai si tous les champs renseignés correspondent au message. */
    bool matches(const ACLMessage& msg) const;

    /**
     * 1 = conversation-id (ou suite d'un échange sans conversation-id),
     * 2 = protocole, 3 = conversation mère, 4 = autre critère.
     */
    int tier() const;

    bool operator==(const MessageTemplate& o) const;

    /**
     * Les messages de cette conversation. Un identifiant vide ne désigne
     * aucune conversation : la règle n'accepte alors rien (et non tout).
     */
    static MessageTemplate conversation(std::string conv_id);
    /**
     * Les réponses de la conversation : tous ses messages, sauf CANCEL et les
     * performatives de 'openers' (celles qui ouvrent la conversation : REQUEST,
     * CFP...). Règle d'un initiateur : quand un agent s'écrit à lui-même, sa
     * demande et son CANCEL vont à son participant, les réponses lui
     * reviennent.
     */
    static MessageTemplate conversationReplies(std::string conv_id,
                                               const std::vector<ACLMessage::Performative>& openers);
    /**
     * La conversation 'root' et toutes ses filles, sauf les messages qu'une
     * règle de conversation ou de protocole réclame : une REQUEST reçue au
     * sein de 'root' va donc toujours au RequestParticipant.
     */
    static MessageTemplate conversationTree(std::string root);
    /**
     * La suite d'un échange ouvert sans conversation-id, comme le permet la
     * norme : les messages de `sender` qui n'ont pas de conversation-id, de
     * l'une des performatives données, et dont :in-reply-to vaut
     * `in_reply_to` ou manque. Elle a le rang d'une règle de conversation.
     * Sans expéditeur, la règle n'accepte rien.
     */
    static MessageTemplate withoutConversation(std::string sender, std::string in_reply_to,
                                               std::vector<ACLMessage::Performative> perfs);
    static MessageTemplate forProtocol(std::string proto,
                                       std::vector<ACLMessage::Performative> perfs = {});
    static MessageTemplate forPerformatives(std::vector<ACLMessage::Performative> perfs);
    static MessageTemplate any() { return {}; }
};

// -- Mailbox ------------------------------------------------------------------

class Mailbox : public std::enable_shared_from_this<Mailbox> {
public:
    using InboxId = std::uint64_t;
    using Waker   = std::function<void()>;

    /** Identifiant réservé de la file par défaut (messages non réclamés). */
    static constexpr InboxId UNCLAIMED = 0;

    Mailbox(std::shared_ptr<ITransport> transport, std::string name);
    ~Mailbox();

    Mailbox(const Mailbox&)            = delete;
    Mailbox& operator=(const Mailbox&) = delete;

    /**
     * Branche la boîte sur le transport (livraison poussée si possible, sinon
     * thread de lecture). Appelé par Agent::mailbox() juste après la
     * construction.
     */
    void start();

    /**
     * Débranche la boîte du transport. Les messages déjà reçus restent
     * lisibles ; aucun nouveau message n'arrive. Idempotent.
     */
    void stop();

    const std::string& name() const { return name_; }

    /** Dépose un message entrant (appelé par le transport). */
    void push(ACLMessage msg);

    // Inbox et règles
    InboxId openInbox(Waker waker = nullptr);
    void    addRule   (InboxId id, MessageTemplate tpl);
    void    removeRule(InboxId id, const MessageTemplate& tpl);
    /** L'Inbox est aussi réveillée à chaque message non réclamé. */
    void    listenUnclaimed(InboxId id, bool on);
    /** Retire l'Inbox ; ses messages en attente sont réaiguillés. */
    void    closeInbox(InboxId id);

    /** Retire sans attendre le premier message aiguillé vers <id> (et accepté par <filter>). */
    std::optional<ACLMessage> tryTake(InboxId id, const MessageTemplate* filter = nullptr);

    /**
     * Idem, en attendant au plus timeout_ms (temps réel). Pour le code
     * bloquant (ThreadedBehaviour, ancien acl_receive redirigé) uniquement.
     */
    std::optional<ACLMessage> take(InboxId id, int timeout_ms,
                                   const MessageTemplate* filter = nullptr);

    /** Messages en attente aiguillés vers <id> (UNCLAIMED inclus). */
    std::size_t pending(InboxId id) const;
    std::size_t pendingTotal() const;

    /**
     * Taille maximale de la file par défaut (messages non réclamés) ; 1000
     * au départ. Au-delà, le plus ancien message non réclamé est jeté, avec
     * une trace "acl_drop". Les messages réclamés par une règle ne comptent
     * pas et ne sont jamais jetés. Zéro est refusé (trace), la limite reste.
     * Un agent règle toutes ses boîtes par Agent::setUnclaimedLimit().
     */
    void        setUnclaimedLimit(std::size_t limit);
    std::size_t unclaimedLimit() const;
    /** Nombre de messages non réclamés jetés depuis le début. */
    std::size_t dropped() const;

    /** Reçoit chaque message non réclamé jeté par la limite. */
    using DropHandler = std::function<void(const ACLMessage&)>;
    /**
     * Fonction appelée pour chaque message non réclamé jeté (facultative ;
     * vide : aucune). Elle est appelée hors verrou, par le fil qui a causé le
     * rejet (souvent celui qui livre les messages) : elle doit être courte et
     * sûre entre fils. Un agent la règle par Agent::setDroppedHandler(), qui
     * la remplace : son rappel à lui s'exécute sur le fil des behaviours.
     */
    void setDropHandler(DropHandler handler);

    static constexpr std::size_t DEFAULT_UNCLAIMED_LIMIT = 1000;

    /** Vrai si la boîte reçoit par livraison poussée. */
    bool pushMode() const { return push_mode_; }

private:
    struct Rule {
        InboxId         inbox;
        MessageTemplate tpl;
    };

    /** Un message en attente, et l'Inbox à laquelle les règles courantes l'aiguillent. */
    struct Item {
        ACLMessage msg;
        InboxId    route;
    };

    InboxId route_locked(const ACLMessage& msg) const;
    void    reroute_locked(Item& item, std::vector<Waker>& ws);
    void    trim_locked();
    void    report_dropped();
    std::optional<ACLMessage> take_locked(InboxId id, const MessageTemplate* filter);
    std::vector<Waker> wakers_for_locked(InboxId routed) const;
    void receiver_loop();

    std::shared_ptr<ITransport> transport_;
    std::string                 name_;
    bool                        push_mode_ = false;
    bool                        started_   = false;

    mutable std::mutex          mtx_;
    std::condition_variable     cv_;
    std::deque<Item>            pending_;
    std::size_t                 unclaimed_ = 0;      // messages de pending_ sans preneur
    std::size_t                 limit_     = DEFAULT_UNCLAIMED_LIMIT;
    std::size_t                 dropped_   = 0;
    DropHandler                 on_drop_;        // sous mtx_
    std::vector<ACLMessage>     dropped_now_;    // jetés, pas encore signalés ; sous mtx_
    std::vector<Rule>           rules_;              // ordre d'enregistrement
    std::map<InboxId, Waker>    wakers_;
    std::vector<InboxId>        unclaimed_listeners_;
    InboxId                     next_id_ = 1;

    // Repli 'transport sans livraison poussée'
    std::unique_ptr<std::thread> receiver_;
    pid_t                        receiver_pid_ = 0;
    bool                         stopping_     = false;
};

// -- Inbox --------------------------------------------------------------------

/**
 * @brief Poignée RAII sur une Inbox d'une Mailbox.
 *
 * La destruction (ou close()) retire les règles ; les messages encore en
 * attente sont réaiguillés, jamais jetés.
 */
class Inbox {
public:
    Inbox() = default;
    Inbox(std::shared_ptr<Mailbox> mb, Mailbox::Waker waker = nullptr);
    ~Inbox() { close(); }

    Inbox(const Inbox&)            = delete;
    Inbox& operator=(const Inbox&) = delete;
    Inbox(Inbox&& o) noexcept;
    Inbox& operator=(Inbox&& o) noexcept;

    explicit operator bool() const { return mb_ != nullptr; }

    void addRule(MessageTemplate tpl)            { if (mb_) mb_->addRule(id_, std::move(tpl)); }
    void removeRule(const MessageTemplate& tpl)  { if (mb_) mb_->removeRule(id_, tpl); }
    void listenUnclaimed(bool on)                { if (mb_) mb_->listenUnclaimed(id_, on); }

    std::optional<ACLMessage> tryTake(const MessageTemplate* filter = nullptr) {
        return mb_ ? mb_->tryTake(id_, filter) : std::nullopt;
    }
    std::optional<ACLMessage> take(int timeout_ms, const MessageTemplate* filter = nullptr) {
        return mb_ ? mb_->take(id_, timeout_ms, filter) : std::nullopt;
    }

    std::size_t pending() const { return mb_ ? mb_->pending(id_) : 0; }

    void close();

    Mailbox::InboxId id() const { return id_; }
    Mailbox*         mailbox() const { return mb_.get(); }

private:
    std::shared_ptr<Mailbox> mb_;
    Mailbox::InboxId         id_ = Mailbox::UNCLAIMED;
};

} // namespace messaging
} // namespace gagent

#endif /* GAGENT_MAILBOX_HPP_ */
