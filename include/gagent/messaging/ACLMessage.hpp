/*
 * ACLMessage.hpp
 *
 * FIPA ACL Message - refonte complète avec parser Flex/Bison
 */

#ifndef GAGENT_ACLMESSAGE_HPP_
#define GAGENT_ACLMESSAGE_HPP_

#include <chrono>
#include <cstddef>
#include <map>
#include <string>
#include <vector>
#include <optional>
#include <gagent/messaging/AgentIdentifier.hpp>

namespace gagent {

class ACLMessage {
public:
    enum class Performative {
        ACCEPT_PROPOSAL,
        AGREE,
        CANCEL,
        CFP,
        CONFIRM,
        DISCONFIRM,
        FAILURE,
        INFORM,
        INFORM_IF,
        INFORM_REF,
        NOT_UNDERSTOOD,
        PROPAGATE,
        PROPOSE,
        PROXY,
        QUERY_IF,
        QUERY_REF,
        REFUSE,
        REJECT_PROPOSAL,
        REQUEST,
        REQUEST_WHEN,
        REQUEST_WHENEVER,
        SUBSCRIBE,
        UNKNOWN
    };

    ACLMessage() = default;
    explicit ACLMessage(Performative p) : performative_(p) {}

    // Parse depuis une chaîne FIPA ACL
    static std::optional<ACLMessage> parse(const std::string& input);
    /** Comme parse() ; en cas d'échec, `*error` dit pourquoi. */
    static std::optional<ACLMessage> parse(const std::string& input, std::string* error);
    /** Nom du paramètre X- qui porte l'identifiant unique du message. */
    static constexpr const char* MESSAGE_ID_PARAMETER = "X-gagent-msg-id";
    /** Taille maximale d'un message lu : au-delà, parse() le refuse sans le lire. */
    static constexpr std::size_t MAX_TEXT_SIZE = 16u * 1024u * 1024u;

    // Sérialise vers une chaîne FIPA ACL
    std::string toString() const;

    /**
     * Crée une réponse à ce message : même conversation, langue, ontologie et
     * protocole, :in-reply-to repris de :reply-with. Elle est adressée aux
     * agents de :reply-to s'il y en a, sinon à l'expéditeur (FIPA SC00061).
     * :reply-to, :reply-by et les paramètres X- ne sont pas repris.
     */
    ACLMessage createReply(Performative p) const;

    /** Les agents à qui répondre : ceux de :reply-to, sinon l'expéditeur. */
    std::vector<AgentIdentifier> replyDestinations() const;

    // Setters
    void setPerformative(Performative p)       { performative_ = p; }
    void setSender(AgentIdentifier aid)        { sender_ = std::move(aid); }
    void addReceiver(AgentIdentifier aid)      { receivers_.push_back(std::move(aid)); }
    void setContent(std::string c)             { content_ = std::move(c); }
    void setLanguage(std::string l)            { language_ = std::move(l); }
    void setEncoding(std::string e)            { encoding_ = std::move(e); }
    void setOntology(std::string o)            { ontology_ = std::move(o); }
    void setProtocol(std::string p)            { protocol_ = std::move(p); }
    void setConversationId(std::string id)     { conversationId_ = std::move(id); }
    void setReplyWith(std::string rw)          { replyWith_ = std::move(rw); }
    void setInReplyTo(std::string irt)         { inReplyTo_ = std::move(irt); }
    /**
     * Date limite de la réponse (:reply-by), transportée telle quelle : un
     * texte libre, ou une date FIPA (voir setReplyByTime()). createReply()
     * ne la reprend pas, et les protocoles ne l'appliquent pas d'eux-mêmes.
     */
    void setReplyBy(std::string date)          { replyBy_ = std::move(date); }
    /**
     * :reply-by en date FIPA (SC00070), absolue et UTC, à la milliseconde :
     * "20261219T104000000Z".
     */
    void setReplyByTime(std::chrono::system_clock::time_point t) { replyBy_ = dateTimeToString(t); }
    /** Agents à qui les réponses doivent être envoyées (:reply-to), à la place de l'expéditeur. */
    void addReplyTo(AgentIdentifier aid)       { replyTo_.push_back(std::move(aid)); }
    void clearReplyTo()                        { replyTo_.clear(); }
    /**
     * Paramètre défini par l'utilisateur (SC00061) : son nom entier commence
     * par "X-" ("X-priorite") et s'écrit avec des lettres, chiffres, '_',
     * '-' ou '.'. Une valeur vide retire le paramètre.
     * @throws std::invalid_argument si le nom n'a pas cette forme
     */
    void setUserParameter(const std::string& name, std::string value);
    /** Retire un paramètre X- ; faux s'il n'existait pas. */
    bool removeUserParameter(const std::string& name) { return userParameters_.erase(name) > 0; }

    // Getters
    Performative                         getPerformative()   const { return performative_; }
    const AgentIdentifier&               getSender()         const { return sender_; }
    const std::vector<AgentIdentifier>&  getReceivers()      const { return receivers_; }
    const std::string&                   getContent()        const { return content_; }
    const std::string&                   getLanguage()       const { return language_; }
    const std::string&                   getEncoding()       const { return encoding_; }
    const std::string&                   getOntology()       const { return ontology_; }
    const std::string&                   getProtocol()       const { return protocol_; }
    const std::string&                   getConversationId() const { return conversationId_; }
    const std::string&                   getReplyWith()      const { return replyWith_; }
    const std::string&                   getInReplyTo()      const { return inReplyTo_; }
    const std::string&                   getReplyBy()        const { return replyBy_; }
    /**
     * L'échéance de :reply-by, s'il porte une date FIPA (SC00070) : absolue
     * "20261219T104000000Z", ou relative "+00000000T000010000" (ici dix
     * secondes), comptée à partir de `now`. nullopt pour tout autre texte.
     * Une date absolue est lue en UTC, quelle que soit sa lettre finale.
     */
    std::optional<std::chrono::system_clock::time_point> getReplyByTime(
        std::chrono::system_clock::time_point now = std::chrono::system_clock::now()) const
    { return dateTimeFromString(replyBy_, now); }
    const std::vector<AgentIdentifier>&  getReplyTo()        const { return replyTo_; }
    /** Valeur du paramètre X- de ce nom, ou nullopt. */
    std::optional<std::string>           getUserParameter(const std::string& name) const;
    /**
     * Identifiant unique du message : le paramètre X-gagent-msg-id, posé par
     * le transport à l'envoi s'il est absent. Vide tant que le message n'est
     * pas parti, ou s'il vient d'une plateforme qui ne le pose pas.
     */
    std::string                          getMessageId() const;
    /** Tous les paramètres X-, triés par nom : l'ordre dans lequel ils sont écrits. */
    const std::map<std::string, std::string>& getUserParameters() const { return userParameters_; }

    // Utilitaires
    static std::string    performativeToString(Performative p);
    static Performative   stringToPerformative(const std::string& s);
    /** Vrai si `name` est un nom de paramètre défini par l'utilisateur ("X-..."). */
    static bool           isUserParameterName(const std::string& name);
    /** Date FIPA absolue, UTC : "20261219T104000000Z". */
    static std::string    dateTimeToString(std::chrono::system_clock::time_point t);
    /** Lit une date FIPA, absolue ou relative à `now` ; nullopt si `text` n'en est pas une. */
    static std::optional<std::chrono::system_clock::time_point> dateTimeFromString(
        const std::string& text,
        std::chrono::system_clock::time_point now = std::chrono::system_clock::now());

private:
    Performative               performative_{Performative::UNKNOWN};
    AgentIdentifier            sender_;
    std::vector<AgentIdentifier> receivers_;
    std::string                content_;
    std::string                language_;
    std::string                encoding_;
    std::string                ontology_;
    std::string                protocol_;
    std::string                conversationId_;
    std::string                replyWith_;
    std::string                inReplyTo_;
    std::string                replyBy_;
    std::vector<AgentIdentifier> replyTo_;
    std::map<std::string, std::string> userParameters_;
};

} // namespace gagent

#endif /* GAGENT_ACLMESSAGE_HPP_ */
