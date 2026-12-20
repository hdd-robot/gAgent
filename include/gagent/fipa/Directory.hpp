/*
 * Directory.hpp - Les annuaires derrière les agents d'accueil df et ams
 *
 * Les agents df et ams (Agents.hpp) ne gardent rien eux-mêmes : ils lisent et
 * écrivent un annuaire. Deux annuaires de chaque sorte :
 *
 *   MemoryDfDirectory,   MemoryAmsDirectory    en mémoire : simulation et tests
 *   PlatformDfDirectory, PlatformAmsDirectory  ceux d'agentplatform, par son
 *                                              protocole texte
 *
 * L'annuaire du DF est celui du protocole texte : des lignes de service
 * (platform::ServiceInfo). Un service inscrit par un message FIPA est donc
 * trouvé par DFClient, et un service inscrit par DFClient est trouvé par une
 * recherche FIPA. La correspondance :
 *
 *   service-description          une ligne : type, nom, propriétaire et
 *                                propriétés ; langue, ontologie et protocole
 *                                de la ligne sont les premiers de chaque
 *                                liste, les listes entières sont dans les
 *                                propriétés fipa:languages, fipa:ontologies
 *                                et fipa:protocols
 *   listes de l'agent, scope,    une ligne de type "fipa-agent-description",
 *   lease-time                   dont ce sont les propriétés ; sa présence
 *                                dit que l'agent est inscrit par FIPA
 *   ligne "content-language"     une langue de l'agent (celles annoncées par
 *                                Agent::languages())
 *   autre ligne du protocole     un service, avec une langue, une ontologie
 *   texte                        et un protocole au plus
 *
 * Une valeur de propriété est gardée en texte : elle revient en chaîne, ou
 * en nombre si elle en a la forme. Un nom de propriété ne commence pas par
 * "fipa:".
 */

#ifndef GAGENT_FIPA_DIRECTORY_HPP_
#define GAGENT_FIPA_DIRECTORY_HPP_

#include <gagent/fipa/AgentManagement.hpp>
#include <gagent/platform/AMSClient.hpp>
#include <gagent/platform/DFClient.hpp>
#include <gagent/time/Clock.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace gagent {

class Agent;

namespace fipa {

/** Type de la ligne qui porte les listes d'un agent inscrit par FIPA. */
inline const char* const ENTRY_TYPE = "fipa-agent-description";
/** Type des lignes de langue du protocole texte (DFClient::registerLanguages). */
inline const char* const LANGUAGE_TYPE = "content-language";
/** Début des noms de propriété réservés. */
inline const char* const RESERVED_PREFIX = "fipa:";

// -- DF ------------------------------------------------------------------------------

/** L'annuaire du DF : des lignes de service. */
class DfDirectory {
public:
    virtual ~DfDirectory() = default;
    /** Toutes les lignes en cours ; nullopt si l'annuaire ne répond pas. */
    virtual std::optional<std::vector<platform::ServiceInfo>> rows() = 0;
    /**
     * Ajoute une ligne, ou remplace les propriétés et la durée de vie de
     * celle qui a les mêmes autres champs. ttl_ms <= 0 : sans limite.
     */
    virtual bool put(const platform::ServiceInfo& row, std::int64_t ttl_ms) = 0;
    /** Retire les lignes (agent, type, nom) ; faux si aucune. */
    virtual bool remove(const std::string& agent, const std::string& type,
                        const std::string& name) = 0;
};

/** Annuaire en mémoire ; durées de vie selon l'horloge courante. Thread-safe. */
class MemoryDfDirectory : public DfDirectory {
public:
    std::optional<std::vector<platform::ServiceInfo>> rows() override;
    bool put(const platform::ServiceInfo& row, std::int64_t ttl_ms) override;
    bool remove(const std::string& agent, const std::string& type, const std::string& name) override;

    /** Retire toutes les lignes d'un agent (comme DFClient::deregisterAgent). */
    void removeAgent(const std::string& agent);
    /** Les lignes d'un agent pour lequel `alive` rend faux sont retirées : agent mort. */
    void setAlive(std::function<bool(const std::string& agent)> alive);

private:
    struct Row {
        platform::ServiceInfo          info;
        std::optional<time::TimePoint> expires;
    };
    std::mutex                       m_;
    std::vector<Row>                 rows_;
    std::function<bool(const std::string&)> alive_;
};

/** L'annuaire d'agentplatform, par le protocole texte du DF. */
class PlatformDfDirectory : public DfDirectory {
public:
    std::optional<std::vector<platform::ServiceInfo>> rows() override;
    /** La ligne est inscrite au nom du processus de l'agent, lu dans l'AMS : elle part avec lui. */
    bool put(const platform::ServiceInfo& row, std::int64_t ttl_ms) override;
    bool remove(const std::string& agent, const std::string& type, const std::string& name) override;
};

/** Ce que l'annuaire sait d'un agent. */
struct DfEntry {
    DfAgentDescription                 description;
    bool                               registered = false;   ///< inscrit par un message FIPA
    std::vector<platform::ServiceInfo> own_rows;             ///< les lignes de cette inscription
};

/** Les lignes d'une description, la ligne "fipa-agent-description" en dernier. */
std::vector<platform::ServiceInfo> toRows(const DfAgentDescription& d);
/** Les agents d'un annuaire, par nom. */
std::map<std::string, DfEntry> fromRows(const std::vector<platform::ServiceInfo>& rows);

// -- AMS -----------------------------------------------------------------------------

/**
 * Le registre de l'AMS. Changer l'état d'un agent agit sur l'agent : il est
 * réellement suspendu, mis en attente ou réveillé, par le chemin
 * qu'emprunte déjà agentmanager.
 *
 * Changements pris en charge :
 *   active -> suspended, active -> waiting, suspended -> active,
 *   waiting -> active ; et l'état déjà en cours, qui ne fait rien.
 * initiated et transit ne se demandent pas : le premier est un état de
 * naissance, le second demande une destination (Agent::doMove).
 */
class AmsDirectory {
public:
    virtual ~AmsDirectory() = default;
    /** Tous les agents ; nullopt si le registre ne répond pas. */
    virtual std::optional<std::vector<platform::AgentInfo>> list() = 0;
    /** Inscrit un agent actif ; faux si le nom est pris. */
    virtual bool add(const std::string& name, const std::string& address) = 0;
    virtual bool remove(const std::string& name) = 0;
    /** Vrai si `agent` peut passer de son état à `state`. */
    virtual bool canSetState(const platform::AgentInfo& agent, const std::string& state);
    /** Met l'agent dans l'état `state`, puis le note au registre. */
    virtual bool setState(const platform::AgentInfo& agent, const std::string& state) = 0;
};

/**
 * Registre en mémoire. Un agent ajouté par add(Agent&) change vraiment
 * d'état (Agent::doSuspend, doWait, doWake, comme SimExecutor::suspend et
 * resume) ; l'état d'un agent ajouté par son nom seul ne peut pas changer.
 * Thread-safe.
 */
class MemoryAmsDirectory : public AmsDirectory {
public:
    std::optional<std::vector<platform::AgentInfo>> list() override;
    bool add(const std::string& name, const std::string& address) override;
    bool remove(const std::string& name) override;
    bool canSetState(const platform::AgentInfo& agent, const std::string& state) override;
    bool setState(const platform::AgentInfo& agent, const std::string& state) override;

    /** Inscrit un agent de ce processus (simulation), sous son nom. */
    bool add(Agent& agent, const std::string& address = "");

private:
    std::mutex                                 m_;
    std::map<std::string, platform::AgentInfo> agents_;
    std::map<std::string, Agent*>              bound_;
};

/**
 * Le registre d'agentplatform, par le protocole texte de l'AMS. setState
 * envoie à l'agent le signal de agentmanager suspend / wake (au serveur de
 * contrôle de sa machine s'il est sur un esclave), puis note l'état.
 * L'état d'un agent dont le processus est inconnu ne peut pas changer ;
 * waiting ne se demande pas à un agent d'une autre machine. Le signal ne
 * part que si /proc confirme que le pid est encore celui de l'agent inscrit
 * (checkSignalTarget()) ; sinon l'agent est retiré de l'AMS et du DF.
 */
class PlatformAmsDirectory : public AmsDirectory {
public:
    std::optional<std::vector<platform::AgentInfo>> list() override;
    /** Le processus de l'agent n'est pas connu : il n'est jamais déclaré mort. */
    bool add(const std::string& name, const std::string& address) override;
    bool remove(const std::string& name) override;
    bool canSetState(const platform::AgentInfo& agent, const std::string& state) override;
    bool setState(const platform::AgentInfo& agent, const std::string& state) override;
};

/**
 * Vrai si le processus décrit par le fichier `status_path` (la forme de
 * `/proc/<pid>/status`) attend le signal `sig` : il l'attrape ou le bloque.
 * C'est le cas d'un agent gAgent, qui écoute ses signaux d'état ; pour tout
 * autre processus, un signal temps réel le tuerait. Si le fichier est
 * illisible ou ne donne pas les masques, la réponse est faux : sans
 * confirmation, pas de signal.
 */
bool signalExpected(const std::string& status_path, int sig);

/** Ce que /proc dit du processus auquel un signal d'état est destiné. */
enum class SignalTarget {
    Confirmed,     ///< même processus qu'à l'inscription, et il attend le signal
    NotListening,  ///< même processus, mais il n'attend pas ce signal
    PidReused,     ///< le pid est tenu par un autre processus que celui inscrit
    Unverified     ///< /proc illisible, ou date de démarrage inconnue à l'inscription
};

/**
 * Décide si un signal d'état peut partir vers un processus local. Le signal
 * n'est envoyé que pour `Confirmed`.
 *
 * `registered_start` est la date de démarrage notée à l'inscription
 * (`platform::AgentInfo::start`) ; `stat_path` et `status_path` ont la forme
 * de `/proc/<pid>/stat` et `/proc/<pid>/status`. Le pid seul ne prouve rien :
 * après la mort de l'agent, il peut être repris par un autre processus. Pour
 * `PidReused` et `Unverified`, PlatformAmsDirectory n'envoie rien, écrit la
 * trace `signal_withheld` et retire l'agent de l'AMS et du DF ; pour
 * `NotListening`, le changement d'état est refusé et l'inscription reste.
 */
SignalTarget checkSignalTarget(unsigned long long registered_start, const std::string& stat_path,
                               const std::string& status_path, int sig);

/** `confirmed`, `not-listening`, `pid-reused` ou `pid-unverified`. */
const char* toString(SignalTarget target);

/** Vrai si l'agent tourne sur cette machine (pas sur un autre nœud du cluster). */
bool isLocalAgent(const platform::AgentInfo& agent);

/** Ce qu'il est advenu d'un signal demandé pour un agent de cette machine. */
struct SignalOutcome {
    SignalTarget target = SignalTarget::Unverified;  ///< ce que /proc a dit
    bool         sent   = false;                     ///< le signal est parti
    /** Rien ne confirme le pid : l'agent est à retirer de l'AMS et du DF. */
    bool withheld() const
    {
        return target == SignalTarget::PidReused || target == SignalTarget::Unverified;
    }
};

/**
 * Envoie à l'agent `agent` de cette machine le signal `sig` (un des
 * SIG_AGENT_* de Agent.hpp), si /proc confirme que son pid est encore celui
 * du processus inscrit (checkSignalTarget()). C'est le seul chemin par lequel
 * l'AMS par messages, `agentmanager` et le serveur de contrôle d'un esclave
 * signalent un agent.
 *
 * - `Confirmed` : le signal part.
 * - `NotListening` : rien ne part, sauf SIG_AGENT_DELETE : le processus est
 *   bien celui inscrit, et l'arrêter est ce qui est demandé.
 * - `PidReused`, `Unverified` : rien ne part, et la trace `signal_withheld`
 *   est écrite ; l'appelant retire l'agent des annuaires (withdrawAgent()).
 *
 * Un agent sans processus connu (pid <= 0) n'a rien à signaler ni à
 * retirer : `NotListening`, rien ne part.
 *
 * Le processus est tenu par un descripteur (pidfd_open) avant d'être
 * vérifié, et le signal part par ce descripteur (pidfd_send_signal) : un
 * pid repris entre la vérification et l'envoi ne reçoit rien. Sur un noyau
 * sans pidfd, le signal part par le numéro du processus.
 */
SignalOutcome sendAgentSignal(const platform::AgentInfo& agent, int sig);

/**
 * Retire de l'AMS (événement `dead`, raison toString(why)) et du DF un agent
 * dont le pid n'a pas été confirmé.
 */
void withdrawAgent(const std::string& name, SignalTarget why);

/**
 * Envoie `command` (`KILL`, `SUSPEND` ou `WAKE`) pour le processus `pid` au
 * serveur de contrôle de l'esclave `ip`:`port`, et rend sa réponse : `OK`,
 * ou `ERROR <raison>` (`pid-reused`, `pid-unverified`, `not-listening`,
 * `not-registered`, `ams-unreachable`, `signal-failed`). Chaîne vide si le
 * serveur ne répond pas.
 */
std::string slaveControl(const std::string& ip, int port, int pid, const std::string& command);

} // namespace fipa
} // namespace gagent

#endif /* GAGENT_FIPA_DIRECTORY_HPP_ */
