#include <gagent/platform/DFClient.hpp>
#include <gagent/platform/PlatformConfig.hpp>

#include <sys/socket.h>
#include <unistd.h>

#include <sstream>
#include <iostream>

#include "../../platform/common/properties.hpp"
#include "../../platform/common/socket_utils.hpp"
#include "PlatformSocket.hpp"

namespace gagent {
namespace platform {

std::string DFClient::request(const std::string& cmd)
{
    int fd = open_platform_socket(PlatformService::DF);
    if (fd < 0) return "";

    // Demande pas partie : réponse vide, comme un DF qui ne répond pas.
    if (!write_str(fd, cmd + "\n")) { ::close(fd); return ""; }

    std::string response = readline_fd(fd);
    ::close(fd);
    return response;
}

ServiceInfo parseServiceLine(const std::string& line)
{
    ServiceInfo s;
    std::string props = "-";
    std::istringstream ls(line);
    ls >> s.agentName >> s.type >> s.serviceName
       >> s.language >> s.ontology
       >> s.interactionProtocol >> s.ownership >> props;
    s.properties = decode_properties(props);
    return s;
}

std::vector<ServiceInfo> DFClient::parse_results(const std::string& response)
{
    std::vector<ServiceInfo> result;
    std::istringstream ss(response);
    std::string line;
    while (std::getline(ss, line))
        if (!line.empty()) result.push_back(parseServiceLine(line));
    return result;
}

/* ------------------------------------------------------------------ */

bool DFClient::registerService(const std::string& agentName,
                                const std::string& type,
                                const std::string& serviceName,
                                const std::string& language,
                                const std::string& ontology,
                                const std::string& interactionProtocol,
                                const std::string& ownership)
{
    return registerService(ServiceInfo{agentName, type, serviceName, language,
                                       ontology, interactionProtocol, ownership, {}});
}

bool DFClient::registerService(const ServiceInfo& s, int ttl_ms)
{
    auto& cfg = PlatformConfig::instance();
    // Slave IP explicite en mode cluster (sinon "-")
    std::string slave = cfg.isCluster() ? cfg.slaveIP() : "-";

    auto tok = [](const std::string& v) { return v.empty() ? std::string("-") : v; };
    std::string cmd = "REGISTER " + s.agentName
                    + " " + std::to_string(::getpid())
                    + " " + s.type
                    + " " + s.serviceName
                    + " " + tok(s.language)
                    + " " + tok(s.ontology)
                    + " " + tok(s.interactionProtocol)
                    + " " + tok(s.ownership)
                    + " " + slave
                    + " " + encode_properties(s.properties)
                    + " " + std::to_string(ttl_ms > 0 ? ttl_ms : 0);

    std::string resp = request(cmd);
    if (resp.empty()) {
        std::cerr << "[DFClient] plateforme non disponible,"
                     " service non enregistré\n";
        return false;
    }
    return resp.substr(0, 2) == "OK";
}

bool DFClient::deregisterAgent(const std::string& agentName)
{
    std::string resp = request("DEREGISTER " + agentName);
    return !resp.empty() && resp.substr(0, 2) == "OK";
}

bool DFClient::deregisterService(const std::string& agentName,
                                 const std::string& type,
                                 const std::string& serviceName)
{
    std::string resp = request("DEREGISTER_SERVICE " + agentName + " " + type + " " + serviceName);
    return resp.substr(0, 2) == "OK";
}

/* Pour SEARCH, la réponse est multi-lignes : on ouvre la connexion manuellement. */
static std::vector<ServiceInfo> search_impl(const std::string& cmd)
{
    std::vector<ServiceInfo> result;

    int fd = open_platform_socket(PlatformService::DF);
    if (fd < 0) return result;

    if (!write_str(fd, cmd + "\n")) { ::close(fd); return result; }

    std::string first = readline_fd(fd);
    if (first.size() < 2 || first.substr(0, 2) != "OK") {
        ::close(fd); return result;
    }

    int count = std::stoi(first.substr(3));
    for (int i = 0; i < count; ++i) {
        std::string line = readline_fd(fd);
        if (line.empty()) break;   // connexion coupée
        result.push_back(parseServiceLine(line));
    }
    ::close(fd);
    return result;
}

std::vector<ServiceInfo> DFClient::search(const std::string& type)
{
    return search_impl("SEARCH " + type);
}

std::vector<ServiceInfo> DFClient::search(const std::string& type,
                                           const std::string& ontology)
{
    return search_impl("SEARCH_ONT " + type + " " + ontology);
}

std::vector<ServiceInfo> DFClient::searchByProperties(
    const std::string& type, const std::map<std::string, std::string>& filters)
{
    return search_impl("SEARCH_PROP " + (type.empty() ? std::string("*") : type)
                       + " " + encode_properties(filters));
}

std::vector<ServiceInfo> DFClient::searchIf(
    const std::string& type, const std::function<bool(const ServiceInfo&)>& accept)
{
    std::vector<ServiceInfo> out;
    for (auto& s : search(type.empty() ? std::string("*") : type))
        if (accept(s)) out.push_back(std::move(s));
    return out;
}

static const char* const LANGUAGE_SERVICE = "content-language";

bool DFClient::registerLanguages(const std::string& agentName,
                                 const std::vector<std::string>& languages)
{
    bool ok = true;
    for (const auto& l : languages)
        ok = registerService(agentName, LANGUAGE_SERVICE, l, l, "-", "-") && ok;
    return ok;
}

std::optional<std::string> DFClient::commonLanguage(
    const std::string& agentName, const std::vector<std::string>& preferred)
{
    const auto known = searchIf(LANGUAGE_SERVICE,
        [&](const ServiceInfo& s) { return s.agentName == agentName; });
    for (const auto& p : preferred)
        for (const auto& s : known)
            if (s.serviceName == p) return p;
    return std::nullopt;
}

} // namespace platform
} // namespace gagent
