/*
 * AgentManagement.hpp - Ontologie fipa-agent-management (FIPA SC00023K)
 *
 * Les objets que les agents échangent avec le DF et l'AMS, chacun avec sa
 * lecture et son écriture en FIPA-SL :
 *
 *   #include <gagent/fipa/AgentManagement.hpp>
 *   using namespace gagent;
 *
 *   auto moi = fipa::DfAgentDescription::of("alice")
 *                  .skill("aller-vers", {{"effet", "(pres ?x)"}})
 *                  .language("fipa-sl")
 *                  .lease(std::chrono::minutes(5));
 *   std::string texte = sl::print(fipa::toSl(moi));
 *
 * Une description d'agent porte des LISTES de langues, d'ontologies et de
 * protocoles, pour l'agent entier et pour chacun de ses services. Les
 * compétences d'un agent sont ses services, avec leurs propriétés.
 *
 * Les erreurs sont celles de la norme, avec leur nom et leurs arguments :
 *   NOT_UNDERSTOOD  unsupported-act, unexpected-act, unsupported-value,
 *                   unrecognised-value
 *   REFUSE          unauthorised, unsupported-function, missing-argument,
 *                   unexpected-argument, unexpected-argument-count,
 *                   missing-parameter, unexpected-parameter,
 *                   unrecognised-parameter-value
 *   FAILURE         already-registered, not-registered, internal-error
 *
 * Voir DfAgent, AmsAgent (Agents.hpp) pour le côté plateforme, FipaDF et
 * FipaAMS (Client.hpp) pour le côté agent.
 */

#ifndef GAGENT_FIPA_AGENTMANAGEMENT_HPP_
#define GAGENT_FIPA_AGENTMANAGEMENT_HPP_

#include <gagent/content/SL.hpp>
#include <gagent/messaging/ACLMessage.hpp>
#include <gagent/messaging/AgentIdentifier.hpp>

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace gagent {
namespace fipa {

/** Nom de l'ontologie, tel qu'il figure dans :ontology. */
inline const char* const ONTOLOGY = "fipa-agent-management";
/** Noms des agents d'accueil. */
inline const char* const DF_NAME  = "df";
inline const char* const AMS_NAME = "ams";
/** Type de service donné par skill(). */
inline const char* const SKILL_TYPE = "skill";

// -- Nom de la plateforme et noms d'agents ---------------------------------------------
//
// Dans les messages du df et de l'ams, un agent porte son nom global FIPA,
// nom@plateforme : "bras1@essai1". Partout ailleurs dans gAgent (ACL,
// DFClient, AMSClient, files de messages), il garde son nom court, "bras1".

/**
 * Nom de la plateforme : celui de l'instance (GAGENT_INSTANCE) ; sans
 * instance, le nom de la machine ; à défaut, "localhost".
 */
std::string platformName();
/** "bras1" -> "bras1@essai1" ; un nom qui porte déjà une plateforme est rendu tel quel. */
std::string globalName(const std::string& name, const std::string& platform = platformName());
/** "bras1@essai1" -> "bras1" ; un nom court est rendu tel quel. */
std::string localName(const std::string& name);
/** "bras1@essai1" -> "essai1" ; "" pour un nom court. */
std::string platformOf(const std::string& name);

// -- Erreurs -----------------------------------------------------------------------

/** Une erreur de la norme (SC00023K, 6.3), ou l'absence de réponse. */
struct Error {
    enum class Kind {
        None,            ///< pas d'erreur
        NotUnderstood,   ///< réponse NOT_UNDERSTOOD
        Refuse,          ///< réponse REFUSE
        Failure,         ///< réponse FAILURE
        Timeout          ///< aucune réponse dans le délai (côté agent seulement)
    };

    Kind                     kind = Kind::None;
    std::string              name;        ///< "already-registered", "missing-parameter"...
    std::vector<std::string> arguments;   ///< ex. {"df-agent-description", "name"}

    explicit operator bool() const { return kind != Kind::None; }

    /** La proposition SL : already-registered, (missing-parameter x y)... */
    sl::Node toSl() const;
    /** Son texte : "(missing-parameter df-agent-description name)". */
    std::string toString() const;

    static Error notUnderstood(std::string name, std::string what);
    static Error refuse(std::string name, std::vector<std::string> arguments = {});
    static Error failure(std::string name, std::vector<std::string> arguments = {});
};

// -- Objets de l'ontologie ---------------------------------------------------------

/** (property :name n :value v) ; la valeur est un terme SL quelconque. */
struct Property {
    std::string name;
    sl::Node    value;
};

/**
 * Texte d'une valeur de propriété : celui d'un mot ou d'une chaîne, sinon le
 * terme imprimé. Deux valeurs sont égales quand leurs textes le sont.
 */
std::string propertyText(const sl::Node& value);

/** (service-description ...) : un service, donc une compétence, d'un agent. */
struct ServiceDescription {
    std::string              name;
    std::string              type;
    std::vector<std::string> protocols;
    std::vector<std::string> ontologies;
    std::vector<std::string> languages;
    std::string              ownership;
    std::vector<Property>    properties;

    /** Texte de la propriété `name`, ou nullopt. */
    std::optional<std::string> property(const std::string& name) const;
    /** Ajoute ou remplace une propriété dont la valeur est une chaîne. */
    ServiceDescription& set(const std::string& name, const std::string& value);
};

/** (df-agent-description ...) : ce que le DF sait d'un agent. */
struct DfAgentDescription {
    AgentIdentifier                 name;
    std::vector<ServiceDescription> services;
    std::vector<std::string>        protocols;
    std::vector<std::string>        ontologies;
    std::vector<std::string>        languages;
    /** Date FIPA : absolue "20261219T101500000Z", ou relative "+00000000T000010000". Vide : sans limite. */
    std::string                     lease_time;
    std::vector<std::string>        scope;

    // -- Déclarer ses compétences -----------------------------------------------

    static DfAgentDescription of(const std::string& agent_name);
    /** Ajoute un service de type `type` (défaut "skill") avec ses propriétés. */
    DfAgentDescription& skill(const std::string& skill_name,
                              const std::map<std::string, std::string>& properties = {},
                              const std::string& type = SKILL_TYPE);
    DfAgentDescription& service(ServiceDescription s);
    DfAgentDescription& language(const std::string& l);
    DfAgentDescription& ontology(const std::string& o);
    DfAgentDescription& protocol(const std::string& p);
    /** Durée de vie de l'inscription, comptée à partir de sa réception par le DF. */
    DfAgentDescription& lease(std::chrono::milliseconds d);

    /** Le service de ce nom, ou nullptr. */
    const ServiceDescription* find(const std::string& service_name) const;
};

/** (ams-agent-description ...) : ce que l'AMS sait d'un agent. */
struct AmsAgentDescription {
    AgentIdentifier name;
    std::string     ownership;
    /** initiated, active, suspended, waiting ou transit. Vide : non précisé. */
    std::string     state;
};

/** (search-constraints ...). */
struct SearchConstraints {
    std::optional<long long> max_depth;
    /** Négatif : tous les résultats. Absent : un seul, comme le veut la norme. */
    std::optional<long long> max_results;
    std::string              search_id;

    /** Tous les résultats. */
    static SearchConstraints all() { SearchConstraints c; c.max_results = -1; return c; }
};

/** (ap-service ...) : un service de transport de la plateforme. */
struct ApService {
    std::string              name;
    std::string              type;
    std::vector<std::string> addresses;
};

/** (ap-description ...) : la plateforme, rendue par get-description. */
struct ApDescription {
    std::string            name;
    std::vector<ApService> services;
};

// -- Écrire en SL ------------------------------------------------------------------

sl::Node toSl(const Property& p);
sl::Node toSl(const ServiceDescription& s);
sl::Node toSl(const DfAgentDescription& d);
sl::Node toSl(const AmsAgentDescription& d);
sl::Node toSl(const SearchConstraints& c);
sl::Node toSl(const ApService& s);
sl::Node toSl(const ApDescription& d);

// -- Lire du SL --------------------------------------------------------------------
//
// Faux si le terme n'est pas l'objet attendu ; `why`, s'il est donné, reçoit
// l'erreur de la norme (unexpected-parameter, unrecognised-parameter-value).

bool read(const sl::Node& term, Property& out, Error* why = nullptr);
bool read(const sl::Node& term, ServiceDescription& out, Error* why = nullptr);
bool read(const sl::Node& term, DfAgentDescription& out, Error* why = nullptr);
bool read(const sl::Node& term, AmsAgentDescription& out, Error* why = nullptr);
bool read(const sl::Node& term, SearchConstraints& out, Error* why = nullptr);
bool read(const sl::Node& term, ApDescription& out, Error* why = nullptr);

// -- Comparer à un modèle (SC00023K, 6.2.4) ------------------------------------------
//
// Chaque champ renseigné du modèle doit se retrouver : un nom égal, une liste
// contenue dans celle de l'agent, chaque service du modèle couvert par un
// service de l'agent, chaque propriété présente avec la même valeur.
// lease-time, scope et les adresses ne sont pas comparés.

bool matches(const ServiceDescription& model, const ServiceDescription& s);
bool matches(const DfAgentDescription& model, const DfAgentDescription& d);
bool matches(const AmsAgentDescription& model, const AmsAgentDescription& d);

// -- Durée de vie (lease-time) -------------------------------------------------------

/** Date relative : leaseIn(10 s) = "+00000000T000010000". */
std::string leaseIn(std::chrono::milliseconds d);
/** Date absolue UTC, à partir de millisecondes depuis 1970. */
std::string leaseAt(std::int64_t unix_ms);
/**
 * Heure courante, en millisecondes depuis 1970 : l'heure du système, ou le
 * temps virtuel d'une simulation (qui commence en 1970).
 */
std::int64_t wallNowMs();
/**
 * Échéance d'une date FIPA, en millisecondes depuis 1970 ; une date relative
 * part de wallNowMs(). nullopt si le texte n'est pas une date.
 */
std::optional<std::int64_t> leaseDeadlineMs(const std::string& datetime);

// -- Demandes et réponses --------------------------------------------------------------

/** (action agent (fonction arguments...)). */
sl::Node action(const std::string& actor, const std::string& function,
                std::vector<sl::Node> arguments = {});

/** Une demande lue. */
struct Request {
    sl::Node              action;      ///< (action agent terme), repris dans les réponses
    std::string           function;    ///< register, deregister, modify, search, get-description
    std::vector<sl::Node> arguments;
};

/** Lit "((action agent (fonction ...)))" ; sinon nullopt et `why` (unrecognised-value content). */
std::optional<Request> readRequest(const std::string& content, Error* why = nullptr);

/** Contenus des réponses, selon SC00023K et SC00026H. */
std::string agreeContent(const sl::Node& action);                       ///< "((action ...) true)"
std::string doneContent(const sl::Node& action);                        ///< "((done (action ...)))"
std::string resultContent(const sl::Node& action, const sl::Node& value); ///< "((result (action ...) valeur))"
/** "((action ...) raison)" ; `subject` nul : "(raison)". */
std::string errorContent(const sl::Node* subject, const Error& error);

/** Une réponse lue. */
struct Reply {
    Error                   error;    ///< kind None : la demande a abouti
    std::optional<sl::Node> result;   ///< la valeur de (result action valeur)
    bool ok() const { return !error; }
};

/** Lit INFORM, REFUSE, FAILURE ou NOT_UNDERSTOOD. */
Reply readReply(const ACLMessage& msg);

/** Les descriptions d'un résultat de recherche : (sequence ...) ou (set ...). */
std::vector<DfAgentDescription>  readDfResult(const sl::Node& value);
std::vector<AmsAgentDescription> readAmsResult(const sl::Node& value);

/** Contenu d'un SUBSCRIBE au DF : "((iota ?x (result (action df (search ...)) ?x)))". */
std::string subscribeContent(const sl::Node& search_action);

} // namespace fipa
} // namespace gagent

#endif /* GAGENT_FIPA_AGENTMANAGEMENT_HPP_ */
