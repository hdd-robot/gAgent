/*
 * Agents.hpp - Les agents d'accueil df et ams (FIPA SC00023K)
 *
 * Deux agents ordinaires, nommés "df" et "ams", qui reçoivent des messages
 * ACL : protocole fipa-request, langue fipa-sl, ontologie
 * fipa-agent-management. Ils lisent le contenu, consultent un annuaire
 * (Directory.hpp) et répondent AGREE puis INFORM ou FAILURE, ou bien REFUSE
 * ou NOT_UNDERSTOOD, en SL.
 *
 *   df   register, deregister, modify, search ; abonnement par fipa-subscribe
 *   ams  register, deregister, modify, search, get-description
 *
 * Sur une plateforme : agentplatform --fipa les lance, avec l'annuaire du
 * protocole texte. En simulation :
 *
 *   auto annuaire = std::make_shared<fipa::MemoryDfDirectory>();
 *   fipa::DfAgent df(annuaire);
 *   SimExecutor sim(options);
 *   sim.add(df);
 *
 * Noms : dans les contenus qu'ils écrivent, df et ams nomment les agents
 * nom@plateforme. Ils acceptent en entrée le nom court et le nom de leur
 * plateforme ; un nom d'une autre plateforme est refusé
 * (unrecognised-parameter-value). Les champs :sender et :receiver des
 * messages gardent le nom court, celui du routage.
 *
 * AGREE : SC00026H le rend facultatif quand la réponse suit aussitôt. Il est
 * envoyé par défaut, avec le contenu "((action ...) true)" ; Options::agree
 * à faux le supprime.
 */

#ifndef GAGENT_FIPA_AGENTS_HPP_
#define GAGENT_FIPA_AGENTS_HPP_

#include <gagent/core/Agent.hpp>
#include <gagent/fipa/AgentManagement.hpp>
#include <gagent/fipa/Directory.hpp>

#include <memory>
#include <string>
#include <vector>

namespace gagent {
namespace fipa {

/** L'agent d'accueil du DF. */
class DfAgent : public Agent {
public:
    struct Options {
        std::string name = DF_NAME;
        /** Nom de la plateforme ; vide : fipa::platformName(). */
        std::string platform;
        /** AGREE avant INFORM ou FAILURE. */
        bool agree = true;
        /**
         * Période de relecture de l'annuaire pour les abonnés, en ms : délai
         * le plus long avant qu'ils apprennent un changement fait par le
         * protocole texte, une durée de vie écoulée ou un agent mort.
         */
        int poll_ms = 250;
        /**
         * Agents de la plateforme : avec l'agent lui-même, les seuls à pouvoir
         * retirer ou modifier une inscription.
         */
        std::vector<std::string> privileged{AMS_NAME, DF_NAME};
        /**
         * Registre des agents : un abonné qui n'y figure plus (mort, ou parti
         * sans CANCEL) est désabonné à la relecture suivante. Nul : avec
         * l'annuaire d'agentplatform, son registre ; avec un autre annuaire,
         * aucun contrôle.
         */
        std::shared_ptr<AmsDirectory> registry;
    };

    /** `directory` nul : l'annuaire d'agentplatform (PlatformDfDirectory). */
    explicit DfAgent(std::shared_ptr<DfDirectory> directory = nullptr);
    DfAgent(std::shared_ptr<DfDirectory> directory, Options options);

    void setup() override;

private:
    std::shared_ptr<DfDirectory> directory_;
    Options                      options_;
};

/** L'agent d'accueil de l'AMS. */
class AmsAgent : public Agent {
public:
    struct Options {
        std::string name = AMS_NAME;
        /** Nom de la plateforme, rendu par get-description ; vide : fipa::platformName(). */
        std::string platform;
        bool agree = true;
        /**
         * Services de transport rendus par get-description. Sans service,
         * l'adresse de l'agent ams dans le registre en tient lieu.
         */
        std::vector<ApService> services;
        /**
         * Agents de la plateforme : avec l'agent lui-même, les seuls à pouvoir
         * inscrire, modifier ou retirer une entrée.
         */
        std::vector<std::string> privileged{AMS_NAME, DF_NAME};
    };

    /** `directory` nul : le registre d'agentplatform (PlatformAmsDirectory). */
    explicit AmsAgent(std::shared_ptr<AmsDirectory> directory = nullptr);
    AmsAgent(std::shared_ptr<AmsDirectory> directory, Options options);

    void setup() override;

private:
    std::shared_ptr<AmsDirectory> directory_;
    Options                       options_;
};

} // namespace fipa
} // namespace gagent

#endif /* GAGENT_FIPA_AGENTS_HPP_ */
