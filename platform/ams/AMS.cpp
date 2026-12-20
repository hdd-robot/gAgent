#include "AMS.hpp"
#include "../SlaveRegistry.hpp"
#include "../common/process.hpp"
#include "../common/socket_utils.hpp"

#include <sys/socket.h>
#include <sys/un.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>

#include <chrono>
#include <cstring>
#include <sstream>
#include <thread>

namespace gagent {
namespace platform {

namespace {

// Complète un enregistrement local avec la date de démarrage du processus.
AgentRecord with_start(AgentRecord rec)
{
    if (rec.slave_ip.empty() && rec.pid > 0) rec.start = read_process(rec.pid).start;
    return rec;
}

// Ligne d'un événement ; les champs sont ceux de LIST.
std::string event_line(const std::string& kind, const AgentRecord& r)
{
    return "EVENT " + kind + " " + r.name + " " + std::to_string(r.pid)
         + " " + r.address + " " + r.state
         + " " + (r.slave_ip.empty() ? "-" : r.slave_ip);
}

} // namespace

bool AMS::isDead(const AgentRecord& rec)
{
    return rec.slave_ip.empty() && process_dead(rec.pid, rec.start);
}

/* ------------------------------------------------------------------ */
/* Gestionnaire de connexion (partagé Unix + TCP)                      */
/* ------------------------------------------------------------------ */

void AMS::handle_client(int fd, const std::string& peer_ip)
{
    std::string line = read_command(fd);
    std::istringstream ss(line);
    std::string cmd;
    ss >> cmd;

    if (cmd == "REGISTER") {
        std::string name, address;
        int pid = -1;
        ss >> name >> pid >> address;
        // slave_ip optionnel dans la commande (priorité sur peer_ip)
        std::string slave_ip;
        ss >> slave_ip;
        // Après slave_ip, facultative : la date de démarrage du processus,
        // lue par l'agent sur sa machine (ici, /proc n'est pas le sien).
        unsigned long long start = 0;
        ss >> start;
        if (slave_ip.empty() && !peer_ip.empty()) slave_ip = peer_ip;
        AgentRecord rec{name, address, pid, "active", slave_ip, start};
        write_str(fd, registerAgent(rec) ? "OK\n" : "ERROR already_registered\n");

    } else if (cmd == "DEREGISTER") {
        // DEREGISTER <nom> [failed <raison...>] : avec "failed", l'agent
        // s'arrête sur une erreur ; ses abonnés reçoivent "dead" et la raison.
        std::string name, how, why;
        ss >> name >> how;
        if (how == "failed") {
            std::getline(ss >> std::ws, why);
            if (why.empty()) why = "failed";
        }
        write_str(fd, deregisterAgent(name, why) ? "OK\n" : "ERROR not_found\n");

    } else if (cmd == "LOOKUP") {
        std::string name;
        ss >> name;
        // Un agent local mort est retiré au passage.
        auto rec = lookupAlive(name);
        if (rec) {
            std::string slave = rec->slave_ip.empty() ? "-" : rec->slave_ip;
            write_str(fd, "OK " + rec->name + " "
                      + std::to_string(rec->pid) + " "
                      + rec->address + " " + rec->state
                      + " " + slave + " " + std::to_string(rec->start) + "\n");
        } else {
            write_str(fd, "ERROR not_found\n");
        }

    } else if (cmd == "SETSTATE") {
        std::string name, state;
        ss >> name >> state;
        write_str(fd, setState(name, state) ? "OK\n" : "ERROR not_found\n");

    } else if (cmd == "LIST") {
        // Purge les agents locaux morts
        purgeDead();
        std::lock_guard<std::mutex> lk(mutex_);
        std::string resp = "OK " + std::to_string(registry_.size()) + "\n";
        for (auto& [n, r] : registry_) {
            std::string slave = r.slave_ip.empty() ? "-" : r.slave_ip;
            resp += r.name + " " + std::to_string(r.pid)
                  + " " + r.address + " " + r.state
                  + " " + slave + " " + std::to_string(r.start) + "\n";
        }
        write_str(fd, resp);

    } else if (cmd == "SUBSCRIBE") {
        std::string name;
        ss >> name;
        if (name.empty()) name = "*";
        purgeDead();
        std::shared_ptr<EventHub::Subscriber> sub;
        {
            std::lock_guard<std::mutex> lk(mutex_);
            std::deque<std::string> first{"OK"};
            for (auto& [n, r] : registry_)
                if (name == "*" || n == name) first.push_back(event_line("present", r));
            sub = events_.add(name, std::move(first));
        }
        events_.serve(fd, sub);

    } else if (cmd == "DEAD") {   // annoncé par la plateforme de la machine de l'agent
        std::string slave;
        int pid = 0;
        ss >> slave >> pid;
        deregisterProcess(slave, pid);
        write_str(fd, "OK\n");

    } else if (cmd == "REGISTER_ENDPOINT") {
        // Upsert : crée ou met à jour l'endpoint de routage pour un nom visible
        std::string name, address;
        int pid = -1;
        ss >> name >> pid >> address;
        std::string slave_ip;
        ss >> slave_ip;
        // Après slave_ip, facultative : la date de démarrage du processus,
        // lue par l'agent sur sa machine (ici, /proc n'est pas le sien).
        unsigned long long start = 0;
        ss >> start;
        if (slave_ip.empty() && !peer_ip.empty()) slave_ip = peer_ip;
        AgentRecord rec{name, address, pid, "active", slave_ip, start};
        write_str(fd, registerEndpoint(rec) ? "OK\n" : "ERROR name_taken\n");

    } else if (cmd == "REGISTER_SLAVE") {
        // REGISTER_SLAVE <control_port>
        // peer_ip est l'IP de l'esclave (détectée via getpeername)
        int control_port = 40015;
        ss >> control_port;
        if (peer_ip.empty()) {
            write_str(fd, "ERROR no_peer_ip\n");
            return;
        }
        // Purge les anciens agents de cet esclave (reconnexion après crash)
        deregisterSlave(peer_ip);
        if (slave_gone_) slave_gone_(peer_ip);
        if (slave_registry_)
            slave_registry_->registerSlave(peer_ip, control_port);
        write_str(fd, "OK " + peer_ip + "\n");

    } else if (cmd == "HEARTBEAT") {
        std::string slave_ip;
        ss >> slave_ip;
        if (slave_registry_)
            slave_registry_->heartbeat(slave_ip);
        write_str(fd, "OK\n");

    } else if (cmd == "DEREGISTER_SLAVE") {
        std::string slave_ip;
        ss >> slave_ip;
        deregisterSlave(slave_ip);
        if (slave_gone_) slave_gone_(slave_ip);
        if (slave_registry_)
            slave_registry_->deregisterSlave(slave_ip);
        write_str(fd, "OK\n");

    } else if (cmd == "LIST_SLAVES") {
        if (!slave_registry_) {
            write_str(fd, "OK 0\n");
            return;
        }
        auto slaves = slave_registry_->list();
        std::string resp = "OK " + std::to_string(slaves.size()) + "\n";
        for (auto& [ip, port] : slaves)
            resp += ip + " " + std::to_string(port) + "\n";
        write_str(fd, resp);

    } else {
        write_str(fd, "ERROR unknown_command\n");
    }
}

/* ------------------------------------------------------------------ */
/* Serveur Unix                                                         */
/* ------------------------------------------------------------------ */

void AMS::serve(const std::string& socket_path)
{
    ::unlink(socket_path.c_str());

    int server_fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (server_fd < 0) {
        std::cerr << "[AMS] impossible de créer le socket Unix\n";
        return;
    }

    struct sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, socket_path.c_str(),
                 sizeof(addr.sun_path) - 1);

    if (::bind(server_fd, reinterpret_cast<struct sockaddr*>(&addr),
               sizeof(addr)) < 0) {
        std::cerr << "[AMS] bind Unix échoué : " << socket_path << "\n";
        ::close(server_fd);
        return;
    }

    ::listen(server_fd, 32);
    std::cout << "[AMS] socket Unix prêt : " << socket_path << "\n";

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

void AMS::serve_tcp(int port, const std::string& ip)
{
    int server_fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd < 0) {
        std::cerr << "[AMS] impossible de créer le socket TCP\n";
        return;
    }

    int opt = 1;
    ::setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr{};
    addr.sin_family      = AF_INET;
    addr.sin_port        = htons(static_cast<uint16_t>(port));
    if (!set_ipv4(addr, ip)) {
        std::cerr << "[AMS] adresse d'écoute invalide : " << ip << "\n";
        ::close(server_fd);
        return;
    }

    if (!bind_or_any(server_fd, addr, ip, "[AMS]")) {
        std::cerr << "[AMS] bind TCP échoué sur " << (ip.empty() ? "*" : ip) << ":" << port << "\n";
        ::close(server_fd);
        return;
    }

    ::listen(server_fd, 32);
    std::cout << "[AMS] socket TCP prêt sur " << (ip.empty() ? "*" : ip) << ":" << port << "\n";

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

bool AMS::registerAgent(const AgentRecord& rec_in)
{
    AgentRecord rec = with_start(rec_in);
    std::lock_guard<std::mutex> lk(mutex_);
    auto it = registry_.find(rec.name);
    if (it != registry_.end()) {
        // Nom tenu par un agent mort (crash, kill -9) : repris, sinon
        // l'agent relancé sous ce nom serait refusé.
        if (!isDead(it->second)) {
            std::cerr << "[AMS] nom déjà enregistré : " << rec.name << "\n";
            return false;
        }
        std::cout << "[AMS] nom repris (ancien agent mort, pid="
                  << it->second.pid << ") : " << rec.name << "\n";
        emit("dead", it->second);
    }
    registry_[rec.name] = rec;
    emit("born", rec);
    std::cout << "[AMS] enregistré : " << rec.name
              << " (pid=" << rec.pid;
    if (!rec.slave_ip.empty())
        std::cout << ", slave=" << rec.slave_ip;
    std::cout << ")\n";
    return true;
}

bool AMS::registerEndpoint(const AgentRecord& rec_in)
{
    AgentRecord rec = with_start(rec_in);
    std::lock_guard<std::mutex> lk(mutex_);
    auto it = registry_.find(rec.name);
    const bool same = it != registry_.end() && it->second.pid == rec.pid
                   && it->second.slave_ip == rec.slave_ip;
    // Le nom d'un agent local en vie ne se prend pas : ses messages iraient
    // à un autre processus. Un agent mort, ou d'une autre machine (dont la
    // vie ne se vérifie pas d'ici), peut être remplacé.
    if (it != registry_.end() && !same && it->second.pid > 0 && it->second.slave_ip.empty()
        && !isDead(it->second)) {
        std::cerr << "[AMS] endpoint refusé : " << rec.name << " est tenu par le pid "
                  << it->second.pid << "\n";
        return false;
    }
    const std::string before = same ? it->second.state : "";
    if (it != registry_.end() && !same) emit(isDead(it->second) ? "dead" : "gone", it->second);
    registry_[rec.name] = rec;   // crée ou écrase l'entrée
    if (!same)                    emit("born", rec);
    else if (before != rec.state) emit("state", rec);
    std::cout << "[AMS] endpoint enregistré : " << rec.name
              << " -> " << rec.address << "\n";
    return true;
}

bool AMS::deregisterAgent(const std::string& name, const std::string& failure)
{
    std::lock_guard<std::mutex> lk(mutex_);
    auto it = registry_.find(name);
    if (it == registry_.end()) return false;
    if (failure.empty()) {
        emit("gone", it->second);
        std::cout << "[AMS] désenregistré : " << name << "\n";
    } else {
        // Arrêt sur une erreur : pour qui surveille, l'agent est mort.
        events_.publish(name, event_line("dead", it->second) + " " + failure);
        std::cout << "[AMS] arrêté sur une erreur : " << name << " (" << failure << ")\n";
    }
    registry_.erase(it);
    return true;
}

void AMS::deregisterSlave(const std::string& slave_ip)
{
    std::lock_guard<std::mutex> lk(mutex_);
    for (auto it = registry_.begin(); it != registry_.end(); ) {
        if (it->second.slave_ip == slave_ip) {
            std::cout << "[AMS] purge esclave " << slave_ip
                      << " : " << it->second.name << "\n";
            emit("dead", it->second);
            it = registry_.erase(it);
        } else {
            ++it;
        }
    }
}

std::optional<AgentRecord> AMS::lookupAlive(const std::string& name)
{
    std::lock_guard<std::mutex> lk(mutex_);
    auto it = registry_.find(name);
    if (it == registry_.end()) return std::nullopt;
    if (isDead(it->second)) {
        std::cout << "[AMS] purge (mort) : " << name
                  << " (pid=" << it->second.pid << ")\n";
        emit("dead", it->second);
        registry_.erase(it);
        return std::nullopt;
    }
    return it->second;
}

std::size_t AMS::purgeDead()
{
    std::lock_guard<std::mutex> lk(mutex_);
    std::size_t n = 0;
    for (auto it = registry_.begin(); it != registry_.end(); ) {
        if (isDead(it->second)) {
            std::cout << "[AMS] purge (mort) : " << it->second.name
                      << " (pid=" << it->second.pid << ")\n";
            emit("dead", it->second);
            it = registry_.erase(it);
            ++n;
        } else {
            ++it;
        }
    }
    return n;
}

void AMS::emit(const std::string& kind, const AgentRecord& rec)
{
    events_.publish(rec.name, event_line(kind, rec));
}

void AMS::deregisterProcess(const std::string& slave_ip, int pid)
{
    if (slave_ip.empty() || pid <= 0) return;
    std::lock_guard<std::mutex> lk(mutex_);
    for (auto it = registry_.begin(); it != registry_.end(); ) {
        if (it->second.slave_ip == slave_ip && it->second.pid == pid) {
            std::cout << "[AMS] mort sur " << slave_ip << " : " << it->second.name
                      << " [pid=" << pid << "]\n";
            emit("dead", it->second);
            it = registry_.erase(it);
        } else {
            ++it;
        }
    }
}

void AMS::startMonitor()
{
    std::thread([this] {
        for (;;) {
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
            purgeDead();
        }
    }).detach();
}

std::optional<AgentRecord> AMS::lookup(const std::string& name) const
{
    std::lock_guard<std::mutex> lk(mutex_);
    auto it = registry_.find(name);
    if (it == registry_.end()) return std::nullopt;
    return it->second;
}

bool AMS::setState(const std::string& name, const std::string& state)
{
    std::lock_guard<std::mutex> lk(mutex_);
    auto it = registry_.find(name);
    if (it == registry_.end()) return false;
    if (it->second.state == state) return true;
    it->second.state = state;
    emit("state", it->second);
    return true;
}

void AMS::dump() const
{
    std::lock_guard<std::mutex> lk(mutex_);
    std::cout << "[AMS] registre (" << registry_.size() << " agents) :\n";
    for (auto& [name, rec] : registry_)
        std::cout << "  " << name
                  << "  pid=" << rec.pid
                  << "  addr=" << rec.address
                  << "  état=" << rec.state
                  << (rec.slave_ip.empty() ? "" : "  slave=" + rec.slave_ip)
                  << "\n";
}

std::size_t AMS::size() const
{
    std::lock_guard<std::mutex> lk(mutex_);
    return registry_.size();
}

} // namespace platform
} // namespace gagent
