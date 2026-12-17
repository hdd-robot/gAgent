/*
 * DFClient.hpp - Client du Directory Facilitator
 *
 * Permet à un agent d'annoncer ses services et de chercher
 * des agents offrant un service donné.
 *
 * Usage type dans Agent::setup() :
 *   DFClient df;
 *   df.registerService("alice", "planning", "my-planner",
 *                      "fipa-sl", "logistics");
 */

#ifndef GAGENT_PLATFORM_DFCLIENT_HPP_
#define GAGENT_PLATFORM_DFCLIENT_HPP_

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace gagent {
namespace platform {

struct ServiceInfo {
    std::string agentName;
    std::string type;
    std::string serviceName;
    std::string language;
    std::string ontology;
    std::string interactionProtocol;
    std::string ownership;
    /** Propriétés libres ; clés et valeurs quelconques (espaces compris). */
    std::map<std::string, std::string> properties;
};

/** Interne : un service lu dans une ligne du protocole du DF. */
ServiceInfo parseServiceLine(const std::string& line);

class DFClient {
public:
    // Enregistre un service pour cet agent
    bool registerService(const std::string& agentName,
                         const std::string& type,
                         const std::string& serviceName,
                         const std::string& language            = "fipa-sl",
                         const std::string& ontology            = "-",
                         const std::string& interactionProtocol = "fipa-request",
                         const std::string& ownership           = "-");

    /**
     * Enregistre un service avec ses propriétés. Réenregistrer le même service
     * (mêmes champs, propriétés à part) remplace ses propriétés et relance sa
     * durée de vie.
     * @param ttl_ms  durée de vie ; 0 : jusqu'au retrait ou à la mort de l'agent
     */
    bool registerService(const ServiceInfo& service, int ttl_ms = 0);

    // Retire un service de cet agent ; faux s'il n'existe pas
    bool deregisterService(const std::string& agentName,
                           const std::string& type,
                           const std::string& serviceName);

    // Retire tous les services de cet agent
    bool deregisterAgent(const std::string& agentName);

    // Cherche par type de service
    std::vector<ServiceInfo> search(const std::string& type);

    // Cherche par type ET ontologie
    std::vector<ServiceInfo> search(const std::string& type,
                                    const std::string& ontology);

    /**
     * Cherche par type ("*" : tous) et propriétés : chaque filtre doit être
     * présent avec la même valeur. Pour être prévenu des changements :
     * DFWatchBehaviour (PlatformWatch.hpp).
     */
    std::vector<ServiceInfo> searchByProperties(
        const std::string& type, const std::map<std::string, std::string>& filters);

    /**
     * Cherche par type ("*" : tous) et par un test libre, exécuté ici sur
     * chaque service : par exemple unifier un effet porté par une propriété.
     */
    std::vector<ServiceInfo> searchIf(
        const std::string& type, const std::function<bool(const ServiceInfo&)>& accept);

    /**
     * Annonce les langues de contenu d'un agent : un service de type
     * "content-language" par langue. Fait tout seul pour celles ajoutées à
     * Agent::languages() dans setup().
     */
    bool registerLanguages(const std::string& agentName,
                           const std::vector<std::string>& languages);

    /** Première langue de <preferred> que <agentName> a annoncée. */
    std::optional<std::string> commonLanguage(const std::string& agentName,
                                              const std::vector<std::string>& preferred);

private:
    std::string request(const std::string& cmd);
    std::vector<ServiceInfo> parse_results(const std::string& response);
};

} // namespace platform
} // namespace gagent

#endif
