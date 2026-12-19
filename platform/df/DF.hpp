/*
 * DF.hpp - Directory Facilitator
 *
 * Annuaire des services : les agents s'y enregistrent pour que
 * d'autres agents puissent les découvrir par type/ontologie.
 */

#ifndef GAGENT_PLATFORM_DF_HPP_
#define GAGENT_PLATFORM_DF_HPP_

#include "Service.hpp"
#include "../common/EventHub.hpp"
#include <functional>
#include <vector>
#include <string>
#include <mutex>
#include <iostream>
#include <thread>

namespace gagent {
namespace platform {

class DF {
public:
    // Enregistre un service, ou met à jour celui qui a les mêmes champs
    void registerService(const Service& svc);

    // Retire tous les services d'un agent
    void deregisterAgent(const std::string& agentName);

    // Retire un service ; faux s'il n'existe pas
    bool deregisterService(const std::string& agentName, const std::string& type,
                           const std::string& name);

    // Retire les services d'un processus mort sur un esclave
    void deregisterProcess(const std::string& slave_ip, int pid);

    // Retire les services expirés et ceux des agents locaux morts
    void purge();

    // Appelle purge() régulièrement, dans un thread
    void startMonitor();

    // Recherche par type de service
    std::vector<Service> search(const std::string& type) const;

    // Recherche par type ET ontologie
    std::vector<Service> search(const std::string& type,
                                const std::string& ontology) const;

    // Retire tous les services des agents d'un esclave
    void deregisterSlave(const std::string& slave_ip);

    // Recherche par type ("*" : tous) et propriétés
    std::vector<Service> search(const std::string& type,
                                const std::map<std::string, std::string>& filters) const;

    void dump() const;

    // Démarre le serveur socket Unix (boucle bloquante - à lancer dans un thread)
    void serve(const std::string& socket_path);

    // Démarre le serveur TCP (boucle bloquante - à lancer dans un thread)
    // ip vide : toutes les interfaces ; sinon cette adresse seulement.
    void serve_tcp(int port, const std::string& ip = "");

private:
    mutable std::mutex mutex_;
    std::vector<Service> services_;
    EventHub events_;

    // Retire et annonce les services choisis ; rend leur nombre
    std::size_t removeIf(const std::function<bool(const Service&)>& chosen);

    void handle_client(int fd, const std::string& peer_ip = "");
};

} // namespace platform
} // namespace gagent

#endif
