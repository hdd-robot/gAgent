/*
 * Environnement.hpp - le tableau blanc partagé des agents
 *
 * Chaque entrée a un id, un type (agent, object ou un nom libre), un auteur
 * (author : dernière écriture, created_by : création ; noté par
 * l'environnement d'après l'agent qui écrit), des dates en millisecondes (created_ms, modified_ms,
 * expires_ms), un numéro de version (compteur global, augmenté à chaque
 * écriture) et des attributs JSON (attrs).
 *
 * L'environnement reçoit les écritures par ZeroMQ (PULL), sert les lectures
 * sur un socket Unix (et TCP si demandé) et publie ses événements (PUB) :
 * voir gagent/platform/EnvClient.hpp pour le protocole et les clients. Les
 * entrées dont la durée de vie (ttl_ms) est échue sont effacées seules.
 */

#ifndef GAGENT_ENVIRONNEMENT_HPP_
#define GAGENT_ENVIRONNEMENT_HPP_

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include <gagent/env/VisualAgent.hpp>
#include <gagent/platform/EnvClient.hpp>

namespace udp_client_server {
    class udp_client;
}

#define BUFLEN 1024

namespace gagent {

class Environnement {
public:
    /** Taille par défaut du journal des événements (SINCE, JOURNAL). */
    static constexpr std::size_t JOURNAL_SIZE = 10000;
    /** Taille au plus du journal en octets (les plus anciens événements sortent). */
    static constexpr std::size_t JOURNAL_BYTES = 64u * 1024 * 1024;
    /** Clients de lecture servis en même temps. */
    static constexpr int MAX_READERS = 64;

    Environnement();
    virtual ~Environnement();

    /**
     * init_env(), link_attribut(), open(), event_loop(), close().
     * Lancé dans son processus par AgentCore::initEnvironnementSystem().
     */
    virtual void start() final;

    /**
     * Ouvre les voies d'écriture, de lecture et d'événements, et lance les
     * threads (sans event_loop). Rend false si l'espace est déjà servi par
     * un environnement vivant, ou si un socket ne peut pas être ouvert.
     */
    bool open();
    bool open(const platform::EnvAddress& addr);
    /** Arrête les threads et ferme les sockets. Idempotent. */
    void close();
    bool isOpen() const;

    /** Numéro de version courant. */
    std::uint64_t version() const;

    /**
     * Nombre d'événements gardés dans le journal (défaut JOURNAL_SIZE, ou
     * la variable GAGENT_ENV_JOURNAL lue par open()). Exportés par la
     * commande JOURNAL ; SINCE ne remonte pas plus loin.
     */
    void setJournalSize(std::size_t n);
    std::size_t journalSize() const;

    virtual void clear_nsap() final;
    virtual int  push_nsap()  final;
    virtual int  pull_nsap()  final;
    virtual std::map<int, std::string>* get_nsaps() final;
    /** Un instantané en JSON, sans le restaurer ni le retirer ; "" s'il n'existe pas. */
    std::string peek_nsap(int seq);

    virtual void init_env()      {}
    virtual void link_attribut() {}
    virtual void event_loop()    {}

    virtual void link_id(std::string v)     final { id     = v; }
    virtual void link_name(std::string v)   final { name   = v; }
    virtual void link_pos_x(std::string v)  final { pos_x  = v; }
    virtual void link_pos_y(std::string v)  final { pos_y  = v; }
    virtual void link_color(std::string v)  final { color  = v; }
    virtual void link_shape(std::string v)  final { shape  = v; }
    virtual void link_size(std::string v)   final { size   = v; }
    virtual void link_size_x(std::string v) final { size_x = v; }
    virtual void link_size_y(std::string v) final { size_y = v; }
    virtual void link_size_z(std::string v) final { size_z = v; }
    virtual void link_val(std::string v)    final { val    = v; }

    /** Reconstruit list_visual_agents à partir des entrées. */
    virtual void make_agent()        final;

    int sendMsgMonitor(std::string msg);

    std::string id      = "id";
    std::string name    = "name";
    std::string shape   = "shape";
    std::string size    = "size";
    std::string size_x  = "size_x";
    std::string size_y  = "size_y";
    std::string size_z  = "size_z";
    std::string color   = "color";
    std::string pos_x   = "pos_x";
    std::string pos_y   = "pos_y";
    std::string val     = "val";
    std::string pattern = "pattern";
    std::vector<std::string> vals;

    std::vector<VisualAgent*> list_visual_agents;

    int map_width  = 600;
    int map_height = 300;

    struct Impl;   // interne (Environnement.cpp)

private:
    std::unique_ptr<Impl> impl_;
    udp_client_server::udp_client* udpMonitor = nullptr;
};

} // namespace gagent

#endif /* GAGENT_ENVIRONNEMENT_HPP_ */
