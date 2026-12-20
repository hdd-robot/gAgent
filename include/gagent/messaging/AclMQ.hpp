/*
 * AclMQ.hpp - Transport ZeroMQ pour la messagerie FIPA ACL
 *
 * Mode local  : ipc:///tmp/acl_<nom>
 * Mode cluster: tcp://<slave_ip>:<port> (port dérivé du nom de l'agent)
 *
 * Usage :
 *   #include <gagent/messaging/AclMQ.hpp>
 *   using namespace gagent::messaging;
 *
 *   std::string ep = acl_bind("alice");   // retourne l'endpoint à passer à l'AMS
 *   acl_send("bob", msg);
 *   auto opt = acl_receive("alice", 5000);
 */

#ifndef GAGENT_ACLMQ_HPP_
#define GAGENT_ACLMQ_HPP_

#include <gagent/messaging/ACLMessage.hpp>
#include <gagent/messaging/ITransport.hpp>
#include <gagent/platform/PlatformConfig.hpp>
#include <gagent/platform/AMSClient.hpp>
#include <gagent/utils/Logger.hpp>
#include <zmq.h>
#include <optional>
#include <string>
#include <map>
#include <mutex>
#include <memory>
#include <functional>
#include <vector>
#include <cstdlib>
#include <cctype>
#include <chrono>
#include <unistd.h>

namespace gagent {
namespace messaging {

// -- Helper log erreurs ZMQ ----------------------------------------------------

inline void zmq_log_error(const char* op, const std::string& detail = "")
{
    std::string msg = std::string("[AclMQ] ") + op
                    + " failed: " + zmq_strerror(zmq_errno());
    if (!detail.empty()) msg += " (" + detail + ")";
    LOG_JSON_ERROR("acl_error", {"op", op}, {"reason", zmq_strerror(zmq_errno())},
             {"detail", detail});
}

// -- Endpoint local (IPC) ------------------------------------------------------

/**
 * Retourne l'endpoint IPC local pour un agent.
 * En mode cluster, l'endpoint réel est négocié par acl_bind().
 *
 * Priorité :
 *   1. Variable d'environnement GAGENT_ENDPOINT_<NOM>
 *   2. IPC local : ipc:///tmp/acl_<nom>, ou ipc:///tmp/acl.<instance>.<nom>
 *      avec GAGENT_INSTANCE
 */
inline std::string acl_endpoint_ipc(const std::string& name)
{
    std::string var = "GAGENT_ENDPOINT_";
    for (char c : name) var += static_cast<char>(std::toupper(c));
    const char* ep = std::getenv(var.c_str());
    if (ep && ep[0] != '\0') return ep;
    std::string inst = gagent::platform::instance_name();
    // Le point ne figure pas dans un nom d'instance : acl.<instance>.<nom>
    // ne peut se confondre ni avec acl_<nom> ni avec une autre instance.
    return inst.empty() ? "ipc:///tmp/acl_" + name
                        : "ipc:///tmp/acl." + inst + "." + name;
}

/**
 * Vrai si la file locale de <name> (ipc://, mode local) a déjà un lecteur
 * vivant, dans ce processus ou un autre. Un fichier resté d'un processus
 * terminé ne compte pas. Toujours faux pour un endpoint autre qu'ipc://.
 */
bool acl_endpoint_in_use(const std::string& name);

// -- Contexte ZMQ (un par processus, lazy init) --------------------------------
// Défini dans AclMQ.cpp (libgagent.so) pour éviter d'avoir un contexte
// différent dans la bibliothèque et dans le binaire appelant.

void* zmq_ctx();

/**
 * Termine le contexte ZMQ du processus (zmq_ctx_term) : bloque jusqu'à ce que
 * les messages en attente sur les sockets fermés soient transmis, ou que leur
 * linger expire. Tous les sockets doivent être fermés avant l'appel. Le
 * prochain zmq_ctx() recrée un contexte.
 */
void zmq_ctx_terminate();

// -- Cache des sockets PULL ----------------------------------------------------

class PullCache {
public:
    static PullCache& instance(); // défini dans AclMQ.cpp

    /**
     * Retourne le socket PULL pour cet agent (crée + bind si 1ère fois).
     * @param[out] out_endpoint  Endpoint public (pour enregistrement AMS)
     */
    void* get(const std::string& name, std::string* out_endpoint = nullptr) {
        std::lock_guard<std::mutex> lock(mtx_);

        pid_t cur = ::getpid();
        if (pid_ != cur) {
            for (auto& [n, s] : sockets_) zmq_close(s);
            sockets_.clear();
            endpoints_.clear();
            recv_mtx_.clear();
            pid_ = cur;
        }

        auto it = sockets_.find(name);
        if (it != sockets_.end()) {
            if (out_endpoint) *out_endpoint = endpoints_[name];
            return it->second;
        }

        void* sock = zmq_socket(zmq_ctx(), ZMQ_PULL);
        if (!sock) { zmq_log_error("zmq_socket/PULL", name); return nullptr; }

        int linger = 0;
        zmq_setsockopt(sock, ZMQ_LINGER, &linger, sizeof(linger));

        auto& cfg = gagent::platform::PlatformConfig::instance();
        std::string ep;

        if (cfg.isCluster()) {
            // Mode cluster : bind TCP
            int base_port = cfg.basePort();
            uint16_t h    = static_cast<uint16_t>(
                                std::hash<std::string>{}(name) % 15000);
            bool bound = false;
            for (int attempt = 0; attempt < 100; ++attempt) {
                uint16_t port = static_cast<uint16_t>(base_port) + h
                                + static_cast<uint16_t>(attempt);
                std::string bind_ep = "tcp://*:" + std::to_string(port);
                if (zmq_bind(sock, bind_ep.c_str()) == 0) {
                    ep    = "tcp://" + cfg.slaveIP() + ":"
                          + std::to_string(port);
                    bound = true;
                    break;
                }
            }
            if (!bound) {
                zmq_log_error("zmq_bind/TCP", name);
                zmq_close(sock);
                return nullptr;
            }
        } else {
            // Mode local : bind IPC
            ep = acl_endpoint_ipc(name);
            // Un fichier resté d'un processus terminé est retiré ; une file
            // qu'un autre processus lit encore ne l'est jamais : la lier
            // ici lui volerait ses messages.
            if (acl_endpoint_in_use(name)) {
                LOG_JSON_ERROR("acl_error", {"op", "zmq_bind/IPC"},
                         {"reason", "queue already read by a live process"},
                         {"detail", name});
                zmq_close(sock);
                return nullptr;
            }
            if (ep.rfind("ipc://", 0) == 0)
                ::unlink(ep.substr(6).c_str());
            if (zmq_bind(sock, ep.c_str()) != 0) {
                zmq_close(sock);
                return nullptr;
            }
        }

        sockets_[name]   = sock;
        endpoints_[name] = ep;
        if (out_endpoint) *out_endpoint = ep;
        return sock;
    }

    /**
     * Verrou de lecture du socket <name>. Un socket ZMQ n'est pas thread-safe :
     * acl_receive() le tient pendant toute la lecture, remove() avant de
     * fermer le socket.
     */
    std::shared_ptr<std::mutex> recvMutex(const std::string& name) {
        std::lock_guard<std::mutex> lock(mtx_);
        auto& m = recv_mtx_[name];
        if (!m) m = std::make_shared<std::mutex>();
        return m;
    }

    /** Socket existant pour <name>, sans création (nullptr sinon). */
    void* find(const std::string& name) {
        std::lock_guard<std::mutex> lock(mtx_);
        auto it = sockets_.find(name);
        return it == sockets_.end() ? nullptr : it->second;
    }

    /** Ferme tous les sockets PULL de ce processus (voir remove()). */
    void closeAll() {
        std::vector<std::string> names;
        {
            std::lock_guard<std::mutex> lock(mtx_);
            if (forgetInherited_locked()) return;
            for (auto& [n, s] : sockets_) names.push_back(n);
        }
        for (auto& n : names) remove(n);
    }

    /** Ferme le socket et nettoie le fichier IPC si applicable. */
    void remove(const std::string& name) {
        // Attendre qu'aucune lecture ne soit en cours sur ce socket.
        auto rm = recvMutex(name);
        std::lock_guard<std::mutex> rlock(*rm);
        std::lock_guard<std::mutex> lock(mtx_);
        if (forgetInherited_locked()) return;
        auto it = sockets_.find(name);
        if (it == sockets_.end()) return;
        zmq_close(it->second);
        sockets_.erase(it);

        auto eit = endpoints_.find(name);
        if (eit != endpoints_.end()) {
            if (eit->second.rfind("ipc://", 0) == 0)
                ::unlink(eit->second.substr(6).c_str());
            endpoints_.erase(eit);
        }
    }

private:
    PullCache() : pid_(::getpid()) {}

    /**
     * Après un fork(), les entrées appartiennent au processus parent : le
     * fils ne doit ni fermer ces sockets ni, surtout, supprimer leurs
     * fichiers IPC (le parent écoute encore dessus). On les oublie.
     * @return vrai si des entrées héritées ont été oubliées.
     */
    bool forgetInherited_locked() {
        if (pid_ == ::getpid()) return false;
        sockets_.clear();
        endpoints_.clear();
        recv_mtx_.clear();
        pid_ = ::getpid();
        return true;
    }

    std::mutex mtx_;
    std::map<std::string, void*>       sockets_;
    std::map<std::string, std::string> endpoints_;
    std::map<std::string, std::shared_ptr<std::mutex>> recv_mtx_;
    pid_t pid_;
};

// -- Cache des sockets PUSH ----------------------------------------------------

/**
 * Vrai si l'AMS a rendu pour un agent une adresse `fresh` autre que celle,
 * `current`, de son socket. Un AMS muet (`fresh` absent ou vide) ne dit rien :
 * le socket est gardé, avec les messages qu'il a en file.
 */
inline bool acl_address_changed(const std::optional<std::string>& fresh, const std::string& current)
{
    return fresh && !fresh->empty() && *fresh != current;
}

/**
 * Un socket PUSH par destinataire. Quand la file du socket est pleine
 * (destinataire mort ou trop lent), l'envoi attend une fois, SEND_WAIT_MS au
 * plus ; ensuite, tant que la file ne se vide pas, chaque message est perdu
 * sans attendre, avec une trace acl_drop. Le verrou global ne sert qu'à
 * trouver le socket : un envoi vers un agent ne retient pas les envois vers
 * les autres.
 */
class PushCache {
public:
    static PushCache& instance(); // défini dans AclMQ.cpp

    /**
     * Envoie <len> octets à <to>. Quand la file d'envoi est pleine, le
     * message est perdu : la trace acl_drop est écrite ici, sauf si
     * <queue_full> est donné - il reçoit alors le nombre de messages perdus
     * vers ce destinataire, et l'appelant écrit lui-même la trace (acl_send,
     * qui connaît le message).
     */
    bool send(const std::string& to, const char* data, size_t len,
              std::uint64_t* queue_full = nullptr) {
        std::shared_ptr<Entry> e = entry(to);
        std::lock_guard<std::mutex> lock(e->mtx);
        if (!e->sock && !connect(to, *e, resolve(to))) return false;
        if (zmq_send(e->sock, data, len, e->stalled ? ZMQ_DONTWAIT : 0) >= 0) {
            e->stalled = false;
            return true;
        }
        if (zmq_errno() != EAGAIN) { zmq_log_error("zmq_send", to); return false; }
        e->stalled = true;

        // File pleine. L'agent est peut-être reparti à une autre adresse
        // (cluster) : un nouveau socket, une fois par seconde au plus.
        if (const auto fresh = moved(to, *e); fresh && connect(to, *e, *fresh)
            && zmq_send(e->sock, data, len, ZMQ_DONTWAIT) >= 0) {
            e->stalled = false;
            return true;
        }
        ++e->dropped;
        if (queue_full) {
            *queue_full = e->dropped;
            return false;
        }
        LOG_JSON_WARNING("acl_drop", {"to", to}, {"reason", "send-queue-full"},
                 {"dropped", e->dropped});
        return false;
    }

    void flush() {
        std::map<std::string, std::shared_ptr<Entry>> all;
        {
            std::lock_guard<std::mutex> lock(mtx_);
            all.swap(sockets_);
        }
        for (auto& [n, e] : all) {
            std::lock_guard<std::mutex> lock(e->mtx);
            if (e->sock) zmq_close(e->sock);
            e->sock = nullptr;
        }
    }

private:
    struct Entry {
        std::mutex  mtx;
        void*       sock = nullptr;
        std::string endpoint;
        std::chrono::steady_clock::time_point checked{};   // dernière résolution
        unsigned long dropped = 0;
        bool        stalled = false;   // file pleine au dernier envoi : ne plus attendre
    };

    /** Attente d'un envoi quand la file est pleine, la première fois. */
    static constexpr int SEND_WAIT_MS = 2000;

    PushCache() : pid_(::getpid()) {}

    std::shared_ptr<Entry> entry(const std::string& to) {
        std::lock_guard<std::mutex> lock(mtx_);
        pid_t cur = ::getpid();
        if (pid_ != cur) {
            // Après un fork : les sockets du parent ne sont pas à ce processus.
            for (auto& [n, e] : sockets_)
                if (e->sock) zmq_close(e->sock);
            sockets_.clear();
            pid_ = cur;
        }
        auto& e = sockets_[to];
        if (!e) e = std::make_shared<Entry>();
        return e;
    }

    /** L'adresse que l'AMS donne à `to` (cluster), ou rien s'il ne répond pas. */
    static std::optional<std::string> lookup(const std::string& to) {
        if (!gagent::platform::PlatformConfig::instance().isCluster()) return std::nullopt;
        gagent::platform::AMSClient ams;
        auto info = ams.lookup(to);
        if (info && !info->address.empty()) return info->address;
        return std::nullopt;
    }

    static std::string resolve(const std::string& to) {
        // Sans réponse de l'AMS : local, ou repli (agent local)
        return lookup(to).value_or(acl_endpoint_ipc(to));
    }

    /**
     * La nouvelle adresse de `to`, si l'AMS en rend réellement une autre : le
     * socket est alors fermé. Un AMS muet ne fait pas refaire le socket.
     * Sous e.mtx.
     */
    std::optional<std::string> moved(const std::string& to, Entry& e) {
        if (!gagent::platform::PlatformConfig::instance().isCluster()) return std::nullopt;
        const auto now = std::chrono::steady_clock::now();
        if (now - e.checked < std::chrono::seconds(1)) return std::nullopt;
        e.checked = now;
        const auto fresh = lookup(to);
        if (!acl_address_changed(fresh, e.endpoint)) return std::nullopt;
        zmq_close(e.sock);
        e.sock = nullptr;
        return fresh;
    }

    /** Crée le socket de `to`. Sous e.mtx, pas sous le verrou global. */
    bool connect(const std::string& to, Entry& e, const std::string& ep) {
        e.checked = std::chrono::steady_clock::now();

        void* sock = zmq_socket(zmq_ctx(), ZMQ_PUSH);
        if (!sock) { zmq_log_error("zmq_socket/PUSH", to); return false; }

        int linger = 2000;
        zmq_setsockopt(sock, ZMQ_LINGER, &linger, sizeof(linger));

        int sndtmo = SEND_WAIT_MS;
        zmq_setsockopt(sock, ZMQ_SNDTIMEO, &sndtmo, sizeof(sndtmo));

        if (zmq_connect(sock, ep.c_str()) != 0) {
            zmq_log_error("zmq_connect", ep);
            zmq_close(sock);
            return false;
        }

        // Slow-joiner : laisser la connexion s'établir
        usleep(1000);

        e.sock     = sock;
        e.endpoint = ep;
        return true;
    }

    std::mutex mtx_;
    std::map<std::string, std::shared_ptr<Entry>> sockets_;
    pid_t pid_;
};

// -- Lecteur unique du processus et redirection --------------------------------

/**
 * @brief Seul thread du processus à lire les sockets PULL qu'il gère.
 *
 * Un socket ZMQ n'est pas thread-safe : dans un processus d'agent, les noms
 * de file sont confiés à ce lecteur (ZmqTransport::bindPush), qui les
 * surveille tous par un même zmq_poll et remet chaque message à sa
 * Delivery. Défini dans AclMQ.cpp (une instance par processus).
 */
class ZmqReader {
public:
    static ZmqReader& instance();

    /** Lie <name> (socket PULL + endpoint AMS) et livre ses messages à <d>. */
    std::string add(const std::string& name, Delivery d);

    /** Cesse de lire <name> ; attend la fin du tour de lecture en cours. */
    void remove(const std::string& name);

    /** Vrai si <name> est lu par ce lecteur dans ce processus. */
    bool owns(const std::string& name);

    /** Arrête le thread (avant acl_flush / zmq_ctx_term). Idempotent. */
    void stop();

private:
    ZmqReader() = default;
    void loop();

    struct Impl;
    Impl* impl();
};

/**
 * @brief Redirection de l'API libre acl_* dans un processus d'agent.
 *
 * Installée par l'agent au démarrage de son processus : acl_bind,
 * acl_receive et acl_unlink passent alors par la boîte aux lettres de
 * l'agent au lieu de toucher au socket, qui n'a qu'un lecteur. L'ancien
 * code qui appelle acl_receive() dans un behaviour continue de fonctionner.
 */
struct AclRedirect {
    std::function<std::string(const std::string&)>                    bind;
    std::function<std::optional<ACLMessage>(const std::string&, int)>  receive;
    std::function<void(const std::string&)>                            unlink;
};

/** Installe (ou retire, avec nullptr) la redirection pour ce processus. */
void setAclRedirect(std::shared_ptr<AclRedirect> r);

/** Redirection active dans ce processus (nullptr sinon ; jamais héritée d'un fork). */
std::shared_ptr<AclRedirect> aclRedirect();

// -- API publique --------------------------------------------------------------

/**
 * Pré-bind le socket PULL pour <name> et enregistre l'endpoint dans l'AMS.
 *
 * En mode local : endpoint = "ipc:///tmp/acl_<name>"
 * En mode cluster : endpoint = "tcp://<slave_ip>:<port>"
 *
 * L'appel AMS est un upsert (REGISTER_ENDPOINT) : il crée ou met à jour
 * l'entrée pour ce nom visible, ce qui permet à acl_send() de résoudre
 * l'endpoint même si le nom ne correspond pas au nom interne de l'agent.
 *
 * Peut être appelé plusieurs fois avec le même nom : no-op après le 1er appel.
 */
inline std::string acl_bind_direct(const std::string& name)
{
    std::string ep;
    void* sock = PullCache::instance().get(name, &ep);
    if (sock && !ep.empty()) {
        // Enregistrer/mettre à jour dans l'AMS pour le routage en cluster
        gagent::platform::AMSClient ams;
        ams.registerEndpoint(name, ::getpid(), ep);
    }
    return ep;
}

/**
 * Identifiant neuf pour un message de <sender>, unique d'un processus et
 * d'une machine à l'autre : "<sender>-<pid>-<aléa>-<numéro>".
 */
std::string acl_new_message_id(const std::string& sender);   // défini dans AclMQ.cpp

/**
 * Envoie un ACLMessage à l'agent <to>.
 *
 * Le message part avec un identifiant unique (paramètre X-gagent-msg-id) :
 * celui qu'il porte déjà, sinon un identifiant neuf, posé sur la copie
 * envoyée. Les traces acl_send et acl_recv le donnent dans le champ "msg".
 */
inline bool acl_send(const std::string& to, const ACLMessage& original)
{
    ACLMessage        stamped;
    const ACLMessage* out = &original;
    if (original.getMessageId().empty()) {
        stamped = original;
        stamped.setUserParameter(ACLMessage::MESSAGE_ID_PARAMETER,
                                 acl_new_message_id(original.getSender().name));
        out = &stamped;
    }
    const ACLMessage& msg = *out;
    std::string raw = msg.toString();

    // Un message que le destinataire refuserait de lire n'est pas envoyé.
    if (raw.size() > ACLMessage::MAX_TEXT_SIZE) {
        LOG_JSON_WARNING("acl_drop", {"to", to}, {"reason", "acl_too_large"},
                 {"size", raw.size()}, {"conv", msg.getConversationId()},
                 {"from", msg.getSender().name},
                 {"perf", ACLMessage::performativeToString(msg.getPerformative())},
                 {"msg", msg.getMessageId()});
        return false;
    }

    std::uint64_t queue_full = 0;   // file pleine : messages perdus vers <to>
    bool ok = PushCache::instance().send(to, raw.c_str(), raw.size(), &queue_full);
    if (ok) {
        std::string recv_name = msg.getReceivers().empty()
                              ? to : msg.getReceivers()[0].name;
        LOG_JSON("acl_send",
            {"from",    msg.getSender().name},
            {"to",      recv_name},
            {"perf",    ACLMessage::performativeToString(msg.getPerformative())},
            {"conv",    msg.getConversationId()},
            {"msg",     msg.getMessageId()},
            LogField::ifSet("reply_with",  msg.getReplyWith()),
            LogField::ifSet("in_reply_to", msg.getInReplyTo()),
            {"content", msg.getContent()}
        );
    } else {
        // Le message n'est pas parti : une seule trace, qui dit lequel.
        if (queue_full) {
            LOG_JSON_WARNING("acl_drop",
                {"from",    msg.getSender().name},
                {"to",      to},
                {"perf",    ACLMessage::performativeToString(msg.getPerformative())},
                {"conv",    msg.getConversationId()},
                {"msg",     msg.getMessageId()},
                {"reason",  "send-queue-full"},
                {"dropped", queue_full}
            );
        } else {
            LOG_JSON_WARNING("acl_drop",
                {"from",   msg.getSender().name},
                {"to",     to},
                {"perf",   ACLMessage::performativeToString(msg.getPerformative())},
                {"conv",   msg.getConversationId()},
                {"msg",    msg.getMessageId()},
                {"reason", "not-sent"}
            );
        }
    }
    return ok;
}

/**
 * Reçoit un ACLMessage depuis la queue de <my_name>.
 *
 * Les lectures concurrentes d'un même nom sont sérialisées (un socket ZMQ
 * n'est pas thread-safe) ; acl_unlink() attend la fin d'une lecture en cours
 * avant de fermer le socket.
 */
inline std::optional<ACLMessage> acl_receive_direct(const std::string& my_name,
                                                     int timeout_ms = 5000)
{
    if (!PullCache::instance().get(my_name)) return std::nullopt;

    auto rm = PullCache::instance().recvMutex(my_name);
    std::lock_guard<std::mutex> rlock(*rm);

    // Revalider sous le verrou : acl_unlink() a pu fermer le socket entre-temps.
    void* sock = PullCache::instance().find(my_name);
    if (!sock) return std::nullopt;

    // Boucle pour ignorer les réveils spurieux de zmq_poll (ex: handshake ZMTP
    // lors de la connexion d'un PUSH) et attendre la durée effective demandée.
    auto deadline = std::chrono::steady_clock::now()
                  + std::chrono::milliseconds(timeout_ms);

    while (true) {
        auto now  = std::chrono::steady_clock::now();
        if (now >= deadline) return std::nullopt;

        long long left = std::chrono::duration_cast<std::chrono::milliseconds>(
                             deadline - now).count();
        long long tmo  = std::min<long long>(500, left);

        zmq_pollitem_t items[] = { { sock, 0, ZMQ_POLLIN, 0 } };
        int rc = zmq_poll(items, 1, tmo);
        if (rc < 0) {
            if (zmq_errno() == EINTR) continue;  // signal reçu, retry
            return std::nullopt;                  // erreur ZMQ réelle
        }
        if (rc == 0) continue;             // sous-timeout -> re-vérifier deadline

        // zmq_poll indique ZMQ_POLLIN : essayer de recevoir sans bloquer
        zmq_msg_t zmsg;
        zmq_msg_init(&zmsg);
        int n = zmq_msg_recv(&zmsg, sock, ZMQ_DONTWAIT);
        if (n < 0) {
            zmq_msg_close(&zmsg);
            if (zmq_errno() == EAGAIN) continue;  // réveil spurieux, retry
            return std::nullopt;                   // erreur réelle
        }

        std::string raw(static_cast<char*>(zmq_msg_data(&zmsg)),
                        zmq_msg_size(&zmsg));
        zmq_msg_close(&zmsg);

        std::string error;
        auto result = ACLMessage::parse(raw, &error);
        if (!result) {
            // Un message illisible est perdu : il laisse au moins une trace.
            LOG_JSON_ERROR("acl_parse_error",
                {"to",    my_name},
                {"size",  raw.size()},
                {"error", error}
            );
        }
        if (result) {
            LOG_JSON("acl_recv",
                {"to",      my_name},
                {"from",    result->getSender().name},
                {"perf",    ACLMessage::performativeToString(result->getPerformative())},
                {"conv",    result->getConversationId()},
                {"msg",     result->getMessageId()},
                LogField::ifSet("reply_with",  result->getReplyWith()),
                LogField::ifSet("in_reply_to", result->getInReplyTo()),
                {"content", result->getContent()}
            );
        }
        return result;
    }
}

/**
 * Libère le socket de <name>, supprime le fichier IPC si applicable,
 * et désenregistre le nom de routage dans l'AMS.
 * À appeler dans takeDown() de l'agent.
 */
inline void acl_unlink_direct(const std::string& name)
{
    PullCache::instance().remove(name);
    // Supprimer l'entrée de routage dans l'AMS pour éviter les entrées fantômes
    gagent::platform::AMSClient ams;
    ams.deregisterAgent(name);
}

/**
 * Livre les messages en attente puis libère ZMQ - à appeler juste avant la
 * fin du processus (Agent::doDelete, migration).
 *
 * zmq_close() rend la main immédiatement : le linger (2 s sur les sockets
 * PUSH) n'est respecté que par zmq_ctx_term(). Sans lui, un _exit() qui suit
 * un envoi tue les threads d'E/S de ZMQ avant la transmission, et le dernier
 * message (typiquement le REFUSE ou l'INFORM final d'un protocole) est perdu.
 *
 * Ferme donc tous les sockets (PUSH puis PULL), puis termine le contexte.
 */
inline void acl_flush()
{
    ZmqReader::instance().stop();
    PushCache::instance().flush();
    PullCache::instance().closeAll();
    zmq_ctx_terminate();
}

/**
 * Pré-bind le socket PULL de <name> et enregistre l'endpoint dans l'AMS
 * (voir acl_bind_direct). Dans un processus d'agent, passe par la boîte aux
 * lettres de l'agent.
 */
inline std::string acl_bind(const std::string& name)
{
    if (auto r = aclRedirect()) return r->bind(name);
    return acl_bind_direct(name);
}

/**
 * Reçoit un message de la file <my_name>. Dans un processus d'agent, lit la
 * file par défaut de la boîte aux lettres de l'agent (messages réclamés par
 * aucun behaviour) : le socket n'a jamais qu'un lecteur.
 */
inline std::optional<ACLMessage> acl_receive(const std::string& my_name,
                                              int timeout_ms = 5000)
{
    if (auto r = aclRedirect()) return r->receive(my_name, timeout_ms);
    return acl_receive_direct(my_name, timeout_ms);
}

/** Libère la file <name> (voir acl_unlink_direct). */
inline void acl_unlink(const std::string& name)
{
    if (auto r = aclRedirect()) { r->unlink(name); return; }
    acl_unlink_direct(name);
}

} // namespace messaging
} // namespace gagent

#endif /* GAGENT_ACLMQ_HPP_ */
