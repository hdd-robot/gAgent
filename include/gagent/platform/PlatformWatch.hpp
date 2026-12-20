/*
 * PlatformWatch.hpp - être prévenu de la vie des agents et des services
 *
 * Deux behaviours qui dorment tant que rien n'arrive, et dont le rappel
 * s'exécute sur le thread de l'agent :
 *
 *   AMSWatchBehaviour : agents nés, suspendus, morts...
 *   DFWatchBehaviour  : services ajoutés, modifiés, retirés, par type
 *
 *   class Garde : public AMSWatchBehaviour {
 *   public:
 *       using AMSWatchBehaviour::AMSWatchBehaviour;
 *       void onAgentEvent(const AgentEvent& ev) override {
 *           if (ev.kind == "dead") relancer(ev.agent.name);
 *       }
 *   };
 *   addBehaviour(new Garde(this));
 *
 * L'abonnement commence par l'état présent (un événement "present" par agent
 * ou service connu), puis les changements suivent sans trou, dans l'ordre.
 * Plateforme perdue ou absente : un événement "reset" (oublier ce qu'on sait),
 * puis l'état présent dès qu'elle répond de nouveau ; sans plateforme au
 * départ, le behaviour attend en silence.
 *
 * Un thread par behaviour lit la connexion ; il s'arrête avec le behaviour ou
 * avec l'agent. Refusé sous SimExecutor, comme EnvWatchBehaviour.
 */

#ifndef GAGENT_PLATFORM_PLATFORMWATCH_HPP_
#define GAGENT_PLATFORM_PLATFORMWATCH_HPP_

#include <gagent/core/Behaviour.hpp>
#include <gagent/platform/AMSClient.hpp>
#include <gagent/platform/DFClient.hpp>

#include <memory>
#include <string>

namespace gagent {
namespace platform {

/** Un événement de l'AMS. */
struct AgentEvent {
    /**
     * "present" : déjà enregistré à l'abonnement ; "born" : enregistré ;
     * "state" : changement d'état (agent.state : active, suspended, waiting) ;
     * "gone" : désenregistré, fin normale ; "dead" : processus mort sans se
     * désenregistrer, machine esclave perdue, ou agent arrêté par une
     * exception (reason la donne alors) ; "reset" : voir l'en-tête.
     */
    std::string kind;
    AgentInfo   agent;
    /** Pour "dead" : la raison donnée par l'agent arrêté sur une erreur, sinon vide. */
    std::string reason;
};

/** Un événement du DF. */
struct ServiceEvent {
    /**
     * "present", "added", "updated" (propriétés changées), "removed" (retiré,
     * expiré, ou agent mort), "reset".
     */
    std::string kind;
    ServiceInfo service;
};

/** Partie commune : connexion, reprise, file d'attente. */
class PlatformWatchBehaviour : public Behaviour {
public:
    ~PlatformWatchBehaviour() override;

    void onStart() override;
    void onEnd() override;
    void action() final;
    bool done() final;

    /** Fin de la surveillance ; thread de l'agent. */
    void stopWatching();

protected:
    enum class Source { AMS, DF };
    PlatformWatchBehaviour(Agent* ag, Source source, const std::string& topic);

    /** Un événement : son genre, puis sa description (une ligne du protocole). */
    virtual void onPlatformEvent(const std::string& kind, const std::string& fields) = 0;

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

class AMSWatchBehaviour : public PlatformWatchBehaviour {
public:
    /** <name> : un seul agent, ou "*". */
    explicit AMSWatchBehaviour(Agent* ag, const std::string& name = "*");
    virtual void onAgentEvent(const AgentEvent& ev) = 0;
protected:
    void onPlatformEvent(const std::string& kind, const std::string& fields) final;
};

class DFWatchBehaviour : public PlatformWatchBehaviour {
public:
    /** <type> : un type de service, ou "*". */
    explicit DFWatchBehaviour(Agent* ag, const std::string& type = "*");
    virtual void onServiceEvent(const ServiceEvent& ev) = 0;
protected:
    void onPlatformEvent(const std::string& kind, const std::string& fields) final;
};

} // namespace platform
} // namespace gagent

#endif /* GAGENT_PLATFORM_PLATFORMWATCH_HPP_ */
