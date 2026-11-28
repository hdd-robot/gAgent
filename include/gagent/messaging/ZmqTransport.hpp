/*
 * ZmqTransport.hpp - Implémentation ZeroMQ de ITransport
 *
 * Délègue aux fonctions acl_*_direct / acl_send / acl_flush de AclMQ.hpp.
 * Livraison poussée (bindPush) : les noms sont confiés au lecteur unique du
 * processus (ZmqReader), seul à lire les sockets PULL.
 *
 * C'est le transport par défaut instancié par Agent.
 */

#ifndef GAGENT_ZMQTRANSPORT_HPP_
#define GAGENT_ZMQTRANSPORT_HPP_

#include <gagent/messaging/ITransport.hpp>
#include <gagent/messaging/AclMQ.hpp>

namespace gagent {
namespace messaging {

class ZmqTransport : public ITransport {
public:
    // Couche basse : fonctions directes (la redirection de l'API libre
    // acl_* vers les boîtes aux lettres passe elle-même par ce transport).
    std::string bind(const std::string& name) override {
        return acl_bind_direct(name);
    }

    bool send(const std::string& to, const ACLMessage& msg) override {
        return acl_send(to, msg);
    }

    std::optional<ACLMessage> receive(const std::string& name,
                                      int timeout_ms = 5000) override {
        return acl_receive_direct(name, timeout_ms);
    }

    void unlink(const std::string& name) override {
        ZmqReader::instance().remove(name);   // plus de lecture, puis fermeture
        acl_unlink_direct(name);
    }

    void flush() override {
        acl_flush();
    }

    /** Confie <name> au lecteur unique du processus (ZmqReader). */
    bool bindPush(const std::string& name, Delivery deliver) override {
        ZmqReader::instance().add(name, std::move(deliver));
        return true;
    }

    void unbindPush(const std::string& name) override {
        ZmqReader::instance().remove(name);
    }
};

} // namespace messaging
} // namespace gagent

#endif /* GAGENT_ZMQTRANSPORT_HPP_ */
