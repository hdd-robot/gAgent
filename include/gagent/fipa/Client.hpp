/*
 * Client.hpp - Parler au DF et à l'AMS par messages FIPA, côté agent
 *
 *   #include <gagent/fipa/Client.hpp>
 *   using namespace gagent;
 *
 *   void setup() override {
 *       fipa::FipaDF df(this, "alice");
 *       df.registerAgent(fipa::DfAgentDescription::of("alice")
 *                            .skill("aller-vers", {{"effet", "(pres ?x)"}})
 *                            .language("fipa-sl"));
 *
 *       // Qui sait "aller-vers" ? Une seule recherche rend les agents et
 *       // toutes leurs compétences.
 *       fipa::DfAgentDescription modele;
 *       modele.skill("aller-vers");
 *       df.search(modele, [](const fipa::DfResult& r) {
 *           for (const auto& a : r.agents)
 *               std::cout << a.name.name << " : " << a.services.size() << " service(s)\n";
 *       });
 *   }
 *
 * Chaque appel ajoute à l'agent un behaviour du protocole fipa-request (ou
 * fipa-subscribe) et rend la main ; la fonction donnée est appelée sur le
 * thread de l'agent quand la réponse arrive, ou au bout du délai
 * (Error::Kind::Timeout). FipaDF et FipaAMS ne gardent rien : ils peuvent
 * être des variables locales.
 *
 * DFClient et AMSClient restent là : ils parlent le protocole texte, sans
 * passer par les agents df et ams.
 */

#ifndef GAGENT_FIPA_CLIENT_HPP_
#define GAGENT_FIPA_CLIENT_HPP_

#include <gagent/core/Agent.hpp>
#include <gagent/fipa/AgentManagement.hpp>
#include <gagent/protocols/Request.hpp>
#include <gagent/protocols/SubscribeNotify.hpp>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace gagent {
namespace fipa {

/** Issue d'une demande au DF. */
struct DfResult {
    Error                           error;    ///< kind None : la demande a abouti
    std::vector<DfAgentDescription> agents;   ///< résultat de search
    bool ok() const { return !error; }
};

/** Issue d'une demande à l'AMS. */
struct AmsResult {
    Error                            error;
    std::vector<AmsAgentDescription> agents;     ///< résultat de search
    std::optional<ApDescription>     platform;   ///< résultat de get-description
    bool ok() const { return !error; }
};

class FipaDF {
public:
    using Handler = std::function<void(const DfResult&)>;
    /**
     * Les agents qui arrivent ou changent, avec leur description entière ;
     * un agent parti, ou qui ne correspond plus, n'a que son nom.
     */
    using Notify  = std::function<void(const std::vector<DfAgentDescription>&)>;

    /**
     * @param agent       l'agent qui parle
     * @param my_name     son nom (file où reviennent les réponses)
     * @param df          nom de l'agent d'accueil
     * @param timeout_ms  délai d'attente de la réponse
     */
    FipaDF(Agent* agent, std::string my_name, std::string df = DF_NAME, int timeout_ms = 10000);

    /**
     * Les appels suivants (pas les abonnements) sont libérés par l'agent dès
     * leur fin : à choisir quand on ne garde pas le behaviour rendu, par
     * exemple pour une recherche à chaque demande reçue. Sans cela, chaque
     * appel reste en mémoire, à l'appelant de le libérer.
     */
    FipaDF& releaseWhenDone() { release_ = true; return *this; }

    protocols::RequestInitiator* registerAgent(const DfAgentDescription& d, Handler done = nullptr);
    protocols::RequestInitiator* modify(const DfAgentDescription& d, Handler done = nullptr);
    /** Retire l'inscription de `agent_name` ; vide : celle de my_name. */
    protocols::RequestInitiator* deregisterAgent(Handler done = nullptr, const std::string& agent_name = "");
    /** Tous les agents qui correspondent au modèle, sauf autre contrainte. */
    protocols::RequestInitiator* search(const DfAgentDescription& model, Handler done,
                                        const SearchConstraints& constraints = SearchConstraints::all());
    /**
     * Abonnement : `changed` reçoit d'abord les agents qui correspondent déjà,
     * puis chaque changement. `refused` est appelée si le DF refuse.
     * cancel() sur le behaviour rendu met fin à l'abonnement.
     */
    protocols::SubscribeInitiator* subscribe(const DfAgentDescription& model, Notify changed,
                                             Handler refused = nullptr);

private:
    protocols::RequestInitiator* call(const std::string& function, std::vector<sl::Node> arguments,
                                      Handler done);
    Agent*      agent_;
    std::string me_, df_;
    int         timeout_ms_;
    bool release_ = false;
};

class FipaAMS {
public:
    using Handler = std::function<void(const AmsResult&)>;

    FipaAMS(Agent* agent, std::string my_name, std::string ams = AMS_NAME, int timeout_ms = 10000);

    /**
     * Les appels suivants sont libérés par l'agent dès leur fin, comme
     * FipaDF::releaseWhenDone() : à choisir quand on ne garde pas le
     * behaviour rendu. Sans cela, chaque appel reste en mémoire, à
     * l'appelant de le libérer.
     */
    FipaAMS& releaseWhenDone() { release_ = true; return *this; }

    /** L'identifiant doit porter une adresse. */
    protocols::RequestInitiator* registerAgent(const AmsAgentDescription& d, Handler done = nullptr);
    /** Change l'état (active, suspended, waiting) ou le propriétaire. */
    protocols::RequestInitiator* modify(const AmsAgentDescription& d, Handler done = nullptr);
    /** Raccourci : modify de l'état de `agent_name`. */
    protocols::RequestInitiator* setState(const std::string& agent_name, const std::string& state,
                                          Handler done = nullptr);
    protocols::RequestInitiator* deregisterAgent(Handler done = nullptr, const std::string& agent_name = "");
    protocols::RequestInitiator* search(const AmsAgentDescription& model, Handler done,
                                        const SearchConstraints& constraints = SearchConstraints::all());
    protocols::RequestInitiator* getDescription(Handler done);

private:
    protocols::RequestInitiator* call(const std::string& function, std::vector<sl::Node> arguments,
                                      Handler done);
    Agent*      agent_;
    std::string me_, ams_;
    int         timeout_ms_;
    bool release_ = false;
};

} // namespace fipa
} // namespace gagent

#endif /* GAGENT_FIPA_CLIENT_HPP_ */
