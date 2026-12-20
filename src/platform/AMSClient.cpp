#include <gagent/platform/AMSClient.hpp>
#include <gagent/platform/PlatformConfig.hpp>

#include <sys/socket.h>
#include <unistd.h>

#include <sstream>
#include <iostream>

// readline_fd partagé avec le reste de la plateforme
#include "../../platform/common/socket_utils.hpp"
#include "../../platform/common/process.hpp"
#include "PlatformSocket.hpp"

namespace gagent {
namespace platform {

int AMSClient::open_connection()
{
    return open_platform_socket(PlatformService::AMS);
}

std::string AMSClient::request(const std::string& cmd)
{
    int fd = open_connection();
    if (fd < 0) return "";

    std::string msg = cmd + "\n";
    ssize_t written = ::write(fd, msg.c_str(), msg.size());
    if (written < 0 || static_cast<size_t>(written) < msg.size()) {
        ::close(fd);
        return "";
    }
    std::string response = readline_fd(fd);
    ::close(fd);
    return response;
}

/* ------------------------------------------------------------------ */

bool AMSClient::registerAgent(const std::string& name,
                               int               pid,
                               const std::string& endpoint)
{
    return tryRegisterAgent(name, pid, endpoint) == RegisterResult::Ok;
}

AMSClient::RegisterResult AMSClient::tryRegisterAgent(const std::string& name,
                                                      int               pid,
                                                      const std::string& endpoint)
{
    auto& cfg  = PlatformConfig::instance();
    std::string cmd = "REGISTER " + name + " "
                    + std::to_string(pid) + " " + endpoint;
    // En cluster, inclure explicitement l'IP esclave
    if (cfg.isCluster() && !cfg.slaveIP().empty())
        cmd += " " + cfg.slaveIP() + " " + std::to_string(read_process(pid).start);

    std::string resp = request(cmd);
    if (resp.empty()) {
        std::cerr << "[AMSClient] plateforme non disponible,"
                     " agent " << name << " non enregistré\n";
        return RegisterResult::Unavailable;
    }
    return resp.substr(0, 2) == "OK" ? RegisterResult::Ok : RegisterResult::Refused;
}

void AMSClient::registerEndpoint(const std::string& name,
                                  int               pid,
                                  const std::string& endpoint)
{
    auto& cfg  = PlatformConfig::instance();
    std::string cmd = "REGISTER_ENDPOINT " + name + " "
                    + std::to_string(pid) + " " + endpoint;
    if (cfg.isCluster() && !cfg.slaveIP().empty())
        cmd += " " + cfg.slaveIP() + " " + std::to_string(read_process(pid).start);
    request(cmd);   // résultat ignoré
}

bool AMSClient::deregisterAgent(const std::string& name)
{
    std::string resp = request("DEREGISTER " + name);
    return !resp.empty() && resp.substr(0, 2) == "OK";
}

bool AMSClient::deregisterFailed(const std::string& name, const std::string& reason)
{
    // Une ligne, de longueur bornée : la commande tient sur une ligne.
    std::string why = reason.substr(0, 200);
    for (char& c : why)
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) c = ' ';
    std::string resp = request("DEREGISTER " + name + " failed " + why);
    return !resp.empty() && resp.substr(0, 2) == "OK";
}

std::optional<AgentInfo> AMSClient::lookup(const std::string& name)
{
    std::string resp = request("LOOKUP " + name);
    if (resp.size() < 2 || resp.substr(0, 2) != "OK") return std::nullopt;

    // OK <name> <pid> <address> <state> <slave_ip>
    std::istringstream ss(resp.substr(3));
    AgentInfo info;
    std::string slave;
    ss >> info.name >> info.pid >> info.address >> info.state >> slave;
    if (slave != "-") info.slave_ip = slave;
    if (!(ss >> info.start)) info.start = 0;   // AMS d'une version précédente
    return info;
}

bool AMSClient::setState(const std::string& name,
                          const std::string& state)
{
    std::string resp = request("SETSTATE " + name + " " + state);
    return !resp.empty() && resp.substr(0, 2) == "OK";
}

std::vector<AgentInfo> AMSClient::list()
{
    std::vector<AgentInfo> result;

    int fd = open_connection();
    if (fd < 0) return result;

    // Demande pas partie : comme une plateforme qui ne répond pas.
    if (!write_str(fd, "LIST\n")) { ::close(fd); return result; }

    std::string first = readline_fd(fd);
    if (first.size() < 2 || first.substr(0, 2) != "OK") {
        ::close(fd); return result;
    }

    int count = std::stoi(first.substr(3));
    for (int i = 0; i < count; ++i) {
        std::string line = readline_fd(fd);
        std::istringstream ss(line);
        AgentInfo info;
        std::string slave;
        ss >> info.name >> info.pid >> info.address >> info.state >> slave;
        if (slave != "-") info.slave_ip = slave;
        if (!(ss >> info.start)) info.start = 0;   // AMS d'une version précédente
        result.push_back(info);
    }
    ::close(fd);
    return result;
}

std::vector<std::pair<std::string, int>> AMSClient::listSlaves()
{
    std::vector<std::pair<std::string, int>> result;

    int fd = open_connection();
    if (fd < 0) return result;

    if (!write_str(fd, "LIST_SLAVES\n")) { ::close(fd); return result; }

    std::string first = readline_fd(fd);
    if (first.size() < 2 || first.substr(0, 2) != "OK") {
        ::close(fd); return result;
    }

    int count = std::stoi(first.substr(3));
    for (int i = 0; i < count; ++i) {
        std::string line = readline_fd(fd);
        std::istringstream ss(line);
        std::string ip;
        int port = 0;
        ss >> ip >> port;
        result.emplace_back(ip, port);
    }
    ::close(fd);
    return result;
}

} // namespace platform
} // namespace gagent
