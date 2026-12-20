/*
 * AgentFactory.cpp - Fabrique d'agents et serveur de migration
 */

#include "AgentFactory.hpp"
#include "Agent.hpp"
#include <gagent/platform/PlatformConfig.hpp>
#include <gagent/utils/Logger.hpp>

#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <iostream>
#include <mutex>
#include <sstream>
#include <system_error>
#include <thread>

namespace gagent {

// -- Singleton -----------------------------------------------------------------

AgentFactory& AgentFactory::instance() {
    static AgentFactory inst;
    return inst;
}

void AgentFactory::registerType(const std::string& type_name, Creator creator) {
    registry_[type_name] = std::move(creator);
}

Agent* AgentFactory::create(const std::string& type_name) const {
    auto it = registry_.find(type_name);
    if (it == registry_.end()) return nullptr;
    return it->second();
}

// -- Sockets du serveur, à fermer dans les agents forkés ------------------------
//
// Un agent naît par fork() depuis un thread du serveur : il hérite du socket
// d'écoute et des connexions en cours. Il doit les fermer, sinon le port
// reste pris après la fin du serveur et les clients des autres connexions
// n'ont jamais leur fin de fichier. Tableau sans verrou : lu juste après
// fork(), où un mutex tenu par un autre thread du parent resterait pris.

namespace {

constexpr int kMaxServerFds = 256;
// fd + 1, 0 = case libre : un tableau statique de zéros est déjà prêt.
std::atomic<int> g_server_fds[kMaxServerFds];

void track_fd(int fd)
{
    for (auto& f : g_server_fds) {
        int expected = 0;
        if (f.compare_exchange_strong(expected, fd + 1)) return;
    }
    // Tableau plein : l'agent héritera de ce descripteur, comme avant.
}

void untrack_fd(int fd)
{
    for (auto& f : g_server_fds) {
        int expected = fd + 1;
        if (f.compare_exchange_strong(expected, 0)) return;
    }
}

/** Envoie tout <s>, sans SIGPIPE si le client a coupé. */
void send_all(int fd, const std::string& s)
{
    size_t off = 0;
    while (off < s.size()) {
        ssize_t n = ::send(fd, s.data() + off, s.size() - off, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return;
        off += static_cast<size_t>(n);
    }
}

/**
 * Lit une ligne (sans le '\n'). Rend faux si le client coupe, se tait plus
 * de MIGRATION_READ_TIMEOUT_S secondes (SO_RCVTIMEO), ou envoie une ligne
 * de plus de MIGRATION_MAX_LINE octets.
 */
bool mig_readline(int fd, std::string& line)
{
    line.clear();
    char c;
    while (true) {
        ssize_t n = ::recv(fd, &c, 1, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        if (c == '\n') return true;
        if (line.size() >= AgentFactory::MIGRATION_MAX_LINE) return false;
        line.push_back(c);
    }
}

// Création des agents : une à la fois (fork depuis un seul thread à la fois).
std::mutex g_create_mtx;

} // namespace

void AgentFactory::closeInheritedSockets()
{
    for (auto& f : g_server_fds) {
        int v = f.exchange(0);
        if (v > 0) ::close(v - 1);
    }
}

// -- Serveur de migration ------------------------------------------------------

static void handle_migration(int cli_fd, AgentFactory& factory)
{
    struct timeval tv { AgentFactory::MIGRATION_READ_TIMEOUT_S, 0 };
    ::setsockopt(cli_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(cli_fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    auto finish = [cli_fd](const std::string& reply) {
        if (!reply.empty()) send_all(cli_fd, reply);
        untrack_fd(cli_fd);
        ::close(cli_fd);
    };

    std::string line;
    if (!mig_readline(cli_fd, line)) {
        finish("ERR bad format\n");
        return;
    }
    if (!line.empty() && line.back() == '\r') line.pop_back();

    // Format : ARRIVE <type> <name> <attrs>
    std::istringstream ss(line);
    std::string cmd, type_name, agent_name, attrs_str;
    ss >> cmd >> type_name >> agent_name >> attrs_str;

    if (cmd != "ARRIVE" || type_name.empty() || agent_name.empty()) {
        finish("ERR bad format\n");
        return;
    }

    std::lock_guard<std::mutex> lk(g_create_mtx);

    Agent* ag = factory.create(type_name);
    if (!ag) {
        finish("ERR unknown type " + type_name + "\n");
        return;
    }

    ag->setAgentName(agent_name);

    // Restaurer les attributs (format: key:val;key:val;)
    if (attrs_str != "-") {
        std::istringstream as(attrs_str);
        std::string token;
        while (std::getline(as, token, ';')) {
            auto sep = token.find(':');
            if (sep == std::string::npos) continue;
            std::string k = token.substr(0, sep);
            std::string v = token.substr(sep + 1);
            ag->addAttribut(k);
            ag->setAttribut(k, v);
        }
    }

    finish("OK\n");

    LOG_JSON("agent_arrived",
        {"subject", agent_name},
        {"type",  type_name}
    );

    // Démarre l'agent (fork interne)
    ag->init();
}

void AgentFactory::startMigrationServer(int port)
{
    if (port < 0)
        port = gagent::platform::PlatformConfig::instance().migrationPort();

    int srv = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (srv < 0) { perror("migration socket"); return; }

    int opt = 1;
    ::setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr{};
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port        = htons(static_cast<uint16_t>(port));

    if (::bind(srv, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0) {
        perror("migration bind"); ::close(srv); return;
    }
    if (::listen(srv, 8) < 0) {
        perror("migration listen"); ::close(srv); return;
    }
    track_fd(srv);
    std::cout << "[AgentFactory] serveur de migration prêt sur port " << port << "\n";

    while (true) {
        int cli = ::accept4(srv, nullptr, nullptr, SOCK_CLOEXEC);
        if (cli < 0) {
            if (errno == EINTR || errno == ECONNABORTED) continue;
            if (errno == EMFILE || errno == ENFILE || errno == ENOBUFS || errno == ENOMEM) {
                // Plus de descripteurs : laisser les connexions en cours finir.
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                continue;
            }
            perror("migration accept");
            break;
        }
        track_fd(cli);
        try {
            std::thread(handle_migration, cli, std::ref(*this)).detach();
        } catch (const std::system_error&) {
            // Pas de thread disponible : refuser cette connexion.
            send_all(cli, "ERR busy\n");
            untrack_fd(cli);
            ::close(cli);
        }
    }
    untrack_fd(srv);
    ::close(srv);
}

} // namespace gagent
