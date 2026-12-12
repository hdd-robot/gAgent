/*
 * AgentFactory.hpp - Fabrique d'agents et serveur de migration FIPA
 *
 * Permet la migration d'agents entre noeuds d'un cluster gAgent.
 *
 * Côté destination - enregistrer les types au démarrage :
 *   AgentFactory::instance().registerType("MonAgent",
 *       []() -> Agent* { return new MonAgent(); });
 *   // Puis démarrer le serveur de migration dans un thread :
 *   std::thread([]{ AgentFactory::instance().startMigrationServer(); }).detach();
 *
 * Côté agent migrant :
 *   virtual std::string agentTypeName() const override { return "MonAgent"; }
 *   // dans un behaviour :
 *   doMove(MigrationTarget{"192.168.1.10"});
 */

#ifndef GAGENT_AGENTFACTORY_HPP_
#define GAGENT_AGENTFACTORY_HPP_

#include <cstddef>
#include <functional>
#include <map>
#include <string>

namespace gagent {

class Agent;

class AgentFactory {
public:
    using Creator = std::function<Agent*()>;

    static AgentFactory& instance();

    // Enregistre un constructeur pour un type d'agent donné.
    // À appeler dans main() avant startMigrationServer().
    void registerType(const std::string& type_name, Creator creator);

    // Crée une instance du type donné, ou nullptr si non enregistré.
    Agent* create(const std::string& type_name) const;

    // Démarre le serveur TCP de migration (boucle bloquante).
    // Appeler dans un std::thread séparé.
    // port == -1  ->  PlatformConfig::instance().migrationPort()
    //
    // Chaque connexion est servie par son propre thread : un client lent ou
    // muet ne retarde pas les autres. Sa ligne ARRIVE doit arriver en
    // MIGRATION_READ_TIMEOUT_S secondes et tenir en MIGRATION_MAX_LINE
    // octets, sinon la connexion est fermée.
    void startMigrationServer(int port = -1);

    static constexpr int         MIGRATION_READ_TIMEOUT_S = 5;
    static constexpr std::size_t MIGRATION_MAX_LINE       = 4096;

    // Ferme, dans un processus d'agent qui vient de naître par fork(), les
    // sockets du serveur de migration hérités du parent (socket d'écoute et
    // connexions en cours). Appelé par Agent::init() ; sûr après fork().
    static void closeInheritedSockets();

private:
    AgentFactory()  = default;
    std::map<std::string, Creator> registry_;
};

} // namespace gagent

#endif /* GAGENT_AGENTFACTORY_HPP_ */
