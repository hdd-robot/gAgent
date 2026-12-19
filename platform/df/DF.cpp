#include "DF.hpp"
#include "../common/process.hpp"
#include "../common/properties.hpp"
#include "../common/socket_utils.hpp"
#include <algorithm>

#include <sys/socket.h>
#include <sys/un.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <chrono>
#include <sstream>
#include <cstring>
#include <thread>

namespace gagent {
namespace platform {

static std::string svc_to_line(const Service& s)
{
    auto tok = [](const std::string& v) {
        return v.empty() ? "-" : v;
    };
    return tok(s.agentName) + " " + tok(s.type) + " " + tok(s.name)
         + " " + tok(s.language) + " " + tok(s.ontology)
         + " " + tok(s.interactionProtocol) + " " + tok(s.ownership)
         + " " + encode_properties(s.properties);
}

/* ------------------------------------------------------------------ */
/* Gestionnaire de connexion (partagé Unix + TCP)                      */
/* ------------------------------------------------------------------ */

void DF::handle_client(int fd, const std::string& peer_ip)
{
    std::string line = read_command(fd);
    std::istringstream ss(line);
    std::string cmd;
    ss >> cmd;

    if (cmd == "REGISTER") {
        Service svc;
        ss >> svc.agentName >> svc.pid >> svc.type >> svc.name
           >> svc.language >> svc.ontology
           >> svc.interactionProtocol >> svc.ownership;
        // Slave IP : explicitement dans la commande, ou via peer_ip
        ss >> svc.slave_ip;
        if (svc.slave_ip.empty() && !peer_ip.empty())
            svc.slave_ip = peer_ip;
        // "-" means empty
        if (svc.ontology            == "-") svc.ontology            = "";
        if (svc.interactionProtocol == "-") svc.interactionProtocol = "";
        if (svc.ownership           == "-") svc.ownership           = "";
        if (svc.slave_ip            == "-") svc.slave_ip            = "";
        // Facultatifs (clients depuis 3.4) : propriétés, durée de vie en ms
        std::string props;
        long ttl_ms = 0;
        if (ss >> props) svc.properties = decode_properties(props);
        if (ss >> ttl_ms && ttl_ms > 0)
            svc.expires = std::chrono::steady_clock::now() + std::chrono::milliseconds(ttl_ms);
        if (svc.slave_ip.empty() && svc.pid > 0) svc.start = read_process(svc.pid).start;
        registerService(svc);
        write_str(fd, "OK\n");

    } else if (cmd == "DEREGISTER") {
        std::string agentName;
        ss >> agentName;
        deregisterAgent(agentName);
        write_str(fd, "OK\n");

    } else if (cmd == "DEREGISTER_SERVICE") {
        std::string agentName, type, name;
        ss >> agentName >> type >> name;
        write_str(fd, deregisterService(agentName, type, name) ? "OK\n" : "ERROR not_found\n");

    } else if (cmd == "DEAD") {   // annoncé par la plateforme de la machine de l'agent
        std::string slave;
        int pid = 0;
        ss >> slave >> pid;
        deregisterProcess(slave, pid);
        write_str(fd, "OK\n");

    } else if (cmd == "SUBSCRIBE") {
        std::string type;
        ss >> type;
        if (type.empty()) type = "*";
        purge();
        std::shared_ptr<EventHub::Subscriber> sub;
        {
            std::lock_guard<std::mutex> lk(mutex_);
            std::deque<std::string> first{"OK"};
            for (auto& s : services_)
                if (type == "*" || s.type == type) first.push_back("EVENT present " + svc_to_line(s));
            sub = events_.add(type, std::move(first));
        }
        events_.serve(fd, sub);

    } else if (cmd == "SEARCH" || cmd == "SEARCH_ONT" || cmd == "SEARCH_PROP") {
        purge();
        std::string type, ontology;
        ss >> type;
        std::vector<Service> found;
        if (cmd == "SEARCH_ONT") {
            ss >> ontology;
            found = search(type, ontology);
        } else if (cmd == "SEARCH_PROP") {
            std::string filters = "-";
            ss >> filters;
            found = search(type, decode_properties(filters));
        } else if (type.empty() || type == "*") {
            std::lock_guard<std::mutex> lk(mutex_);
            found = services_;
        } else {
            found = search(type);
        }
        std::string resp = "OK " + std::to_string(found.size()) + "\n";
        for (auto& s : found) resp += svc_to_line(s) + "\n";
        write_str(fd, resp);

    } else {
        write_str(fd, "ERROR unknown_command\n");
    }
}

/* ------------------------------------------------------------------ */
/* Serveur Unix                                                         */
/* ------------------------------------------------------------------ */

void DF::serve(const std::string& socket_path)
{
    ::unlink(socket_path.c_str());

    int server_fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (server_fd < 0) {
        std::cerr << "[DF] impossible de créer le socket Unix\n";
        return;
    }

    struct sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, socket_path.c_str(),
                 sizeof(addr.sun_path) - 1);

    if (::bind(server_fd, reinterpret_cast<struct sockaddr*>(&addr),
               sizeof(addr)) < 0) {
        std::cerr << "[DF] bind Unix échoué : " << socket_path << "\n";
        ::close(server_fd);
        return;
    }

    ::listen(server_fd, 32);
    std::cout << "[DF] socket Unix prêt : " << socket_path << "\n";

    while (true) {
        int client_fd = ::accept(server_fd, nullptr, nullptr);
        if (client_fd < 0) continue;
        std::thread([this, client_fd]() {
            handle_client(client_fd, "");
            ::close(client_fd);
        }).detach();
    }
}

/* ------------------------------------------------------------------ */
/* Serveur TCP                                                          */
/* ------------------------------------------------------------------ */

void DF::serve_tcp(int port, const std::string& ip)
{
    int server_fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd < 0) {
        std::cerr << "[DF] impossible de créer le socket TCP\n";
        return;
    }

    int opt = 1;
    ::setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr{};
    addr.sin_family      = AF_INET;
    addr.sin_port        = htons(static_cast<uint16_t>(port));
    if (!set_ipv4(addr, ip)) {
        std::cerr << "[DF] adresse d'écoute invalide : " << ip << "\n";
        ::close(server_fd);
        return;
    }

    if (::bind(server_fd, reinterpret_cast<struct sockaddr*>(&addr),
               sizeof(addr)) < 0) {
        std::cerr << "[DF] bind TCP échoué sur " << (ip.empty() ? "*" : ip) << ":" << port << "\n";
        ::close(server_fd);
        return;
    }

    ::listen(server_fd, 32);
    std::cout << "[DF] socket TCP prêt sur " << (ip.empty() ? "*" : ip) << ":" << port << "\n";

    while (true) {
        struct sockaddr_in peer_addr{};
        socklen_t peer_len = sizeof(peer_addr);
        int client_fd = ::accept(server_fd,
                                  reinterpret_cast<struct sockaddr*>(&peer_addr),
                                  &peer_len);
        if (client_fd < 0) continue;

        char ip_buf[INET_ADDRSTRLEN];
        ::inet_ntop(AF_INET, &peer_addr.sin_addr, ip_buf, sizeof(ip_buf));
        std::string peer_ip = ip_buf;

        std::thread([this, client_fd, peer_ip]() {
            handle_client(client_fd, peer_ip);
            ::close(client_fd);
        }).detach();
    }
}

/* ------------------------------------------------------------------ */

void DF::registerService(const Service& svc)
{
    std::lock_guard<std::mutex> lk(mutex_);
    for (auto& s : services_) {
        if (s.agentName != svc.agentName || s.type != svc.type || s.name != svc.name ||
            s.language != svc.language || s.ontology != svc.ontology ||
            s.interactionProtocol != svc.interactionProtocol || s.ownership != svc.ownership ||
            s.slave_ip != svc.slave_ip) continue;
        const bool changed = s.properties != svc.properties;
        s = svc;
        if (changed) events_.publish(s.type, "EVENT updated " + svc_to_line(s));
        return;
    }
    services_.push_back(svc);
    events_.publish(svc.type, "EVENT added " + svc_to_line(svc));
    std::cout << "[DF] enregistré : " << svc.name
              << " (type=" << svc.type
              << ", agent=" << svc.agentName << ")\n";
}

void DF::deregisterAgent(const std::string& agentName)
{
    const std::size_t n = removeIf([&](const Service& s) { return s.agentName == agentName; });
    std::cout << "[DF] retiré " << n << " service(s) de " << agentName << "\n";
}

void DF::deregisterSlave(const std::string& slave_ip)
{
    const std::size_t n = removeIf([&](const Service& s) { return s.slave_ip == slave_ip; });
    std::cout << "[DF] purge esclave " << slave_ip << " : " << n << " service(s)\n";
}

bool DF::deregisterService(const std::string& agentName, const std::string& type,
                           const std::string& name)
{
    return removeIf([&](const Service& s) {
        return s.agentName == agentName && s.type == type && s.name == name;
    }) > 0;
}

void DF::deregisterProcess(const std::string& slave_ip, int pid)
{
    if (slave_ip.empty() || pid <= 0) return;
    removeIf([&](const Service& s) { return s.slave_ip == slave_ip && s.pid == pid; });
}

void DF::purge()
{
    const auto now = std::chrono::steady_clock::now();
    removeIf([&](const Service& s) {
        return (s.expires && *s.expires <= now)
            || (s.slave_ip.empty() && process_dead(s.pid, s.start));
    });
}

void DF::startMonitor()
{
    std::thread([this] {
        for (;;) {
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
            purge();
        }
    }).detach();
}

std::size_t DF::removeIf(const std::function<bool(const Service&)>& chosen)
{
    std::lock_guard<std::mutex> lk(mutex_);
    std::size_t n = 0;
    for (auto it = services_.begin(); it != services_.end(); ) {
        if (!chosen(*it)) { ++it; continue; }
        events_.publish(it->type, "EVENT removed " + svc_to_line(*it));
        it = services_.erase(it);
        ++n;
    }
    return n;
}

std::vector<Service> DF::search(const std::string& type,
                                const std::map<std::string, std::string>& filters) const
{
    std::lock_guard<std::mutex> lk(mutex_);
    std::vector<Service> result;
    for (auto& s : services_) {
        if (type != "*" && s.type != type) continue;
        bool all = true;
        for (auto& [k, v] : filters) {
            auto it = s.properties.find(k);
            if (it == s.properties.end() || it->second != v) { all = false; break; }
        }
        if (all) result.push_back(s);
    }
    return result;
}

std::vector<Service> DF::search(const std::string& type) const
{
    std::lock_guard<std::mutex> lk(mutex_);
    std::vector<Service> result;
    for (auto& s : services_)
        if (s.type == type) result.push_back(s);
    return result;
}

std::vector<Service> DF::search(const std::string& type,
                                const std::string& ontology) const
{
    std::lock_guard<std::mutex> lk(mutex_);
    std::vector<Service> result;
    for (auto& s : services_)
        if (s.type == type && s.ontology == ontology)
            result.push_back(s);
    return result;
}

void DF::dump() const
{
    std::lock_guard<std::mutex> lk(mutex_);
    std::cout << "[DF] annuaire (" << services_.size() << " service(s)) :\n";
    for (auto& s : services_)
        std::cout << "  " << s.name
                  << "  type=" << s.type
                  << "  agent=" << s.agentName
                  << "  ontologie=" << s.ontology << "\n";
}

} // namespace platform
} // namespace gagent
