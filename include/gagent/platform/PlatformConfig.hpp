/*
 * PlatformConfig.hpp - Configuration de la plateforme gAgent
 *
 * Singleton qui lit /tmp/gagent.cfg (écrit par agentplatform).
 * En mode local (aucun fichier), se comporte comme avant.
 *
 * Instances : GAGENT_INSTANCE=nom sépare deux plateformes sur une même
 * machine. Le nom s'ajoute aux sockets (/tmp/gagent_<nom>_ams.sock, _df,
 * _env), au fichier de configuration (/tmp/gagent_<nom>.cfg) et aux files
 * ACL (ipc:///tmp/acl.<nom>.<agent>). Sans la variable : les noms par défaut.
 * Lettres, chiffres, '_' et '-' (64 au plus) ; un autre caractère devient '_'.
 *
 * Format du fichier de configuration (key=value) :
 *   master_ip=192.168.1.10
 *   master_port=40011
 *   slave_ip=192.168.1.20
 *   control_port=40015
 *   base_port=50000
 */

#ifndef GAGENT_PLATFORM_CONFIG_HPP_
#define GAGENT_PLATFORM_CONFIG_HPP_

#include <cstddef>
#include <string>

namespace gagent {
namespace platform {

class PlatformConfig {
public:
    static PlatformConfig& instance();

    // IP du master AMS (vide en mode local pur)
    const std::string& masterIP()    const { return master_ip_; }
    int                masterPort()  const { return master_port_; }

    // IP de cette machine (vide si pas en cluster)
    const std::string& slaveIP()     const { return slave_ip_; }

    // Port du serveur de contrôle sur l'esclave (défaut 40015)
    int                controlPort()   const { return control_port_; }

    // Port du serveur de migration d'agents (défaut control_port + 1 = 40016)
    int                migrationPort() const { return control_port_ + 1; }

    // Port de base pour les endpoints ZMQ TCP (défaut 50000)
    int                basePort()    const { return base_port_; }

    // Timeout connexion socket AMS/DF en secondes (défaut 5)
    int                socketTimeout() const { return socket_timeout_; }

    // Taille maximale de la file des messages non réclamés d'une boîte aux
    // lettres (clé unclaimed_limit, défaut 1000). Une valeur illisible, nulle
    // ou négative est ignorée, avec une trace. Agent::setUnclaimedLimit()
    // passe avant.
    std::size_t        unclaimedLimit() const { return unclaimed_limit_; }

    // Lit un fichier de configuration donné, au format key=value (outils, tests).
    static PlatformConfig fromFile(const std::string& path);

    // true si cette machine fait partie d'un cluster (master ou slave)
    bool               isCluster()   const { return !slave_ip_.empty(); }

    // Chemins des sockets Unix, selon GAGENT_INSTANCE
    static std::string ams_socket_path();
    static std::string df_socket_path();
    static std::string env_socket_path();
    static std::string config_path();

private:
    PlatformConfig();   // lit config_path()
    struct Empty {};
    explicit PlatformConfig(Empty) {}
    void load(const std::string& path);

    std::string master_ip_;
    int         master_port_    = 40011;
    std::string slave_ip_;
    int         control_port_  = 40015;
    int         base_port_     = 50000;
    int         socket_timeout_ = 5;    // secondes
    std::size_t unclaimed_limit_ = 1000;
};

/** Nom d'instance (GAGENT_INSTANCE), "" par défaut. */
std::string instance_name();

/** "/tmp/gagent_<base>" ou "/tmp/gagent_<instance>_<base>" ; base = "ams.sock"... */
std::string instance_path(const std::string& base);

// Fonctions libres pour la compatibilité avec l'ancien code
inline std::string ams_socket_path() { return PlatformConfig::ams_socket_path(); }
inline std::string df_socket_path()  { return PlatformConfig::df_socket_path();  }
inline std::string env_socket_path() { return PlatformConfig::env_socket_path(); }

} // namespace platform
} // namespace gagent

#endif
