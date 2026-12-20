/*
 * AMS.hpp - Agent Management System
 *
 * Registre central des agents de la plateforme.
 * Conforme FIPA : chaque agent doit s'enregistrer auprès de l'AMS
 * avant de pouvoir communiquer.
 *
 * Deux serveurs :
 *   serve()     - socket Unix (agents locaux)
 *   serve_tcp() - socket TCP  (agents sur esclaves distants)
 */

#ifndef GAGENT_PLATFORM_AMS_HPP_
#define GAGENT_PLATFORM_AMS_HPP_

#include "AgentRecord.hpp"
#include "../common/EventHub.hpp"
#include <functional>
#include <map>
#include <string>
#include <optional>
#include <mutex>
#include <iostream>
#include <thread>

namespace gagent {
namespace platform {

class SlaveRegistry;

class AMS {
public:
    // Enregistre un agent - retourne false si le nom est déjà pris par un
    // agent vivant (le nom d'un agent local mort est repris)
    bool registerAgent(const AgentRecord& rec);

    // Enregistre ou met à jour l'endpoint de routage d'un agent
    // (utilisé par acl_bind pour associer le nom visible à son endpoint ZMQ)
    // Faux si le nom est tenu par un autre processus local encore en vie.
    bool registerEndpoint(const AgentRecord& rec);

    // Désenregistre un agent par nom
    // `failure` non vide : l'agent s'arrête sur une erreur (événement "dead",
    // avec cette raison) ; vide : fin normale (événement "gone").
    bool deregisterAgent(const std::string& name, const std::string& failure = "");

    // Purge tous les agents d'un esclave donné
    void deregisterSlave(const std::string& slave_ip);

    // Cherche un agent par nom
    std::optional<AgentRecord> lookup(const std::string& name) const;

    // Comme lookup(), mais un agent local mort est retiré (et absent).
    std::optional<AgentRecord> lookupAlive(const std::string& name);

    // Retire les agents locaux morts ; rend leur nombre.
    std::size_t purgeDead();

    // Vrai si <rec> est un agent local dont le processus n'existe plus
    // (ou dont le pid a été repris par un autre processus). Un agent
    // distant ou de pid inconnu (<= 0) n'est jamais déclaré mort.
    static bool isDead(const AgentRecord& rec);

    // Retire l'agent de processus <pid> mort sur l'esclave <slave_ip>
    void deregisterProcess(const std::string& slave_ip, int pid);

    // Appelle purgeDead() régulièrement, dans un thread : les abonnés
    // apprennent une mort en moins d'une seconde
    void startMonitor();

    // Appelée quand un esclave se retire ou se réenregistre (retrait du DF)
    void onSlaveGone(std::function<void(const std::string& slave_ip)> fn) {
        slave_gone_ = std::move(fn);
    }

    // Met à jour l'état d'un agent
    bool setState(const std::string& name, const std::string& state);

    // Affiche le registre (debug)
    void dump() const;

    std::size_t size() const;

    // Associe le registre des esclaves (pour les commandes REGISTER_SLAVE, etc.)
    void setSlaveRegistry(SlaveRegistry* reg) { slave_registry_ = reg; }

    // Démarre le serveur socket Unix (boucle bloquante - à lancer dans un thread)
    void serve(const std::string& socket_path);

    // Démarre le serveur TCP (boucle bloquante - à lancer dans un thread)
    // ip vide : toutes les interfaces ; sinon cette adresse seulement.
    void serve_tcp(int port, const std::string& ip = "");

private:
    mutable std::mutex mutex_;
    std::map<std::string, AgentRecord> registry_;
    SlaveRegistry* slave_registry_ = nullptr;
    std::function<void(const std::string&)> slave_gone_;
    EventHub events_;

    // Annonce un événement aux abonnés ; sous mutex_
    void emit(const std::string& kind, const AgentRecord& rec);

    void handle_client(int fd, const std::string& peer_ip = "");
};

} // namespace platform
} // namespace gagent

#endif
