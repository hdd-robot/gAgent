/*
 * Agent.hpp
 *
 *  Created on: 3 jun 2014
 *      Author: HD <hdd@ai.univ-paris8.fr>
 */

#ifndef AGENT_H_
#define AGENT_H_

#include <stdlib.h>
#include <unistd.h>
#include <iostream>
#include <stdio.h>
#include <cstdlib>
#include <sys/types.h>
#include <sys/wait.h>
#include <signal.h>
#include <vector>
#include <string>
#include <boost/lexical_cast.hpp>
#include <thread>
#include <functional>
#include <mutex>
#include <condition_variable>
#include <cstddef>

#define BOOST_BIND_GLOBAL_PLACEHOLDERS
#include <boost/asio.hpp>
#include <boost/bind.hpp>
#include <boost/asio/signal_set.hpp>
#include <mqueue.h>
#include <map>


#include <memory>
#include <set>
#include <atomic>
#include <optional>
#include <gagent/utils/udp_client_server.hpp>
#include <gagent/time/Clock.hpp>
#include <gagent/messaging/ITransport.hpp>
#include <gagent/messaging/Mailbox.hpp>
#include <gagent/messaging/ContentLanguage.hpp>
#include <gagent/protocols/SubConversations.hpp>
#include "Behaviour.hpp"
#include "AgentID.hpp"



#define SIG_AGENT_DELETE 	(__SIGRTMIN + 2)
#define SIG_AGENT_ACTIVE 	(__SIGRTMIN + 3)
#define SIG_AGENT_SUSPEND 	(__SIGRTMIN + 4)
#define SIG_AGENT_WAKE 		(__SIGRTMIN + 5)
#define SIG_AGENT_WAIT 		(__SIGRTMIN + 6)
#define SIG_AGENT_TRANSIT 	(__SIGRTMIN + 7)

namespace gagent {

class Executor;

class Agent {
public:

	Agent();

	virtual ~Agent();

	bool is_notification();

	void listener_extern_signals_Thread();

	void init();
	void _init(int);

	virtual void setup() = 0; // a redéfinir obligatoirement
	virtual void takeDown();  // a redéfinir au choix

	// Nom du type d'agent - à surcharger pour permettre la migration.
	// Doit correspondre au nom enregistré dans AgentFactory::registerType().
	virtual std::string agentTypeName() const { return ""; }

	int doDelete();
	int doActivate();
	int doSuspend();
	int doWait();
	int doWake();
	int doMove();

	// Migration vers un noeud distant.
	// Sérialise les attributs, crée l'agent sur la cible, puis se supprime.
	// Requiert agentTypeName() non vide et AgentFactory::startMigrationServer()
	// démarré sur la machine cible.
	struct MigrationTarget {
		std::string ip;
		int         port = -1;  // -1 = PlatformConfig::migrationPort()
	};
	int doMove(const MigrationTarget& target);

	int doAction(const int);

	// Permet de fixer le nom avant init() (utile lors de la migration).
	void setAgentName(const std::string& name);

	// Ajoute un behaviour (avant ou pendant l'exécution). Un behaviour dont
	// wantsOwnThread() est vrai est enveloppé dans un ThreadedBehaviour.
	// Ce behaviour reste à l'appelant : l'agent ne le libère jamais. Une fois
	// fini, il est retiré de la liste d'exécution.
	void addBehaviour(Behaviour*);
	// Le behaviour appartient à l'agent, qui le libère dès qu'il est fini (après
	// onEnd()) ou, au plus tard, à sa propre destruction : pour les behaviours
	// créés en cours de route, un par conversation, que personne ne garde.
	// Ne pas conserver de pointeur vers lui au-delà de sa fin. Un behaviour
	// à thread propre (wantsOwnThread()) n'est libéré qu'avec le processus.
	void addBehaviour(std::unique_ptr<Behaviour> b);
	// addBehaviour(nullptr) : rien à ajouter (et pas d'ambiguïté entre les deux formes).
	void addBehaviour(std::nullptr_t) {}
	// Exécute b dans son propre thread (code bloquant existant).
	void addThreadedBehaviour(Behaviour* b);
	void removeBehaviour(Behaviour*);

	AgentID getAgentId() const;

	// Transport de messagerie FIPA - injecté à l'init, ZmqTransport par défaut.
	// Remplacer via setTransport() avant setup() pour changer de transport.
	messaging::ITransport& transport();
	void setTransport(std::shared_ptr<messaging::ITransport> t);
	// Vrai si un transport a été donné à l'agent (setTransport ou défaut créé).
	bool hasTransport() const;

	// Boîte aux lettres de la file <name> (créée au premier appel).
	// Seule la boîte reçoit les messages de ce nom (livraison poussée par
	// le transport) et les aiguille vers le behaviour qui les réclame
	// (conversation-id, puis protocole, puis file par défaut). Appeler
	// setTransport() avant le premier appel.
	std::shared_ptr<messaging::Mailbox> mailbox(const std::string& name);

	// Taille maximale de la file des messages non réclamés de chaque boîte de
	// cet agent, présente ou à venir. Au-delà, le plus ancien est jeté, avec
	// une trace "acl_drop". Sans cet appel : la clé unclaimed_limit de la
	// configuration de la plateforme, sinon 1000. Zéro est refusé (trace).
	// Thread-safe.
	void setUnclaimedLimit(std::size_t limit);

	// Nombre de messages non réclamés jetés par cette limite depuis le début,
	// toutes boîtes de l'agent confondues (boîtes fermées comprises).
	// Thread-safe.
	std::size_t droppedMessages() const;

	// Fonction appelée pour chaque message non réclamé jeté, avec le nom de
	// la boîte (facultative ; vide : aucune). Elle s'exécute sur le fil des
	// behaviours de l'agent, entre deux action(), comme les autres rappels :
	// elle peut lire et modifier l'état de l'agent sans verrou. Le fil qui
	// livre les messages ne fait que noter le message jeté ; le rappel suit
	// au prochain pas de l'agent, dans l'ordre des rejets. Un message jeté
	// après l'arrêt de l'agent n'est plus signalé (le compteur, lui, reste
	// juste). Vaut pour les boîtes présentes et à venir. Thread-safe.
	using DroppedHandler = std::function<void(const std::string& mailbox, const ACLMessage&)>;
	void setDroppedHandler(DroppedHandler handler);

	// Ferme la file <name> : boîte débranchée, socket fermé, AMS informé.
	void unlinkMailbox(const std::string& name);

	// Débranche toutes les boîtes (fin de l'agent, avant takeDown()) et
	// appelle les fonctions d'arrêt (addStopHook).
	void stopMailboxes();

	// Interne : <fn> est appelée à l'arrêt de l'agent (stopMailboxes), par
	// exemple pour arrêter le thread d'un behaviour. Thread-safe.
	void addStopHook(std::function<void()> fn);

	// Retire de l'environnement les entrées d'agent publiées par
	// attributUpdated() (fin, migration, retrait par un exécuteur).
	void leaveEnvironment();

	// -- Exécution (contrat avec Executor ; interne) -----------------------

	// Exécute <fn> sur le thread de l'agent, entre deux action() ;
	// thread-safe. Sans exécuteur, <fn> s'exécute immédiatement.
	void post(std::function<void()> fn);

	// Exécuteur courant (nullptr hors exécution).
	Executor* executor() const { return executor_; }
	void attachExecutor(Executor* ex) { executor_ = ex; }

	// Un pas : commandes en attente, puis une action() d'un behaviour prêt.
	// Vrai si quelque chose a été exécuté.
	bool runOnce();
	// Prochaine échéance d'un behaviour bloqué (block(d) / blockUntil).
	std::optional<time::TimePoint> nextDeadline() const;
	// Vrai si l'agent n'a plus rien à exécuter (ou suppression demandée).
	bool finished() const;
	// Vrai si une suppression a été demandée (doDelete).
	bool deleteRequested() const { return delete_requested_; }
	// Comptes pour les tests et la supervision.
	std::size_t activeBehaviourCount() const;

	// Compteur des conversations ouvertes par cet agent (1, 2, ...) : sert aux
	// conversation-id des protocoles. Propre à l'agent, donc reproductible
	// même si plusieurs simulations se succèdent dans un processus.
	std::uint64_t nextConversationSeq() { return ++conversation_seq_; }

	/** Conversations ouvertes au sein d'une autre, à annuler avec elle. */
	std::shared_ptr<protocols::SubConversations> subConversations() const { return sub_conversations_; }

	/**
	 * Langues de contenu comprises par cet agent (ContentLanguage.hpp).
	 * Celles ajoutées dans setup() sont aussi annoncées au DF : les autres
	 * agents les lisent par DFClient::commonLanguage().
	 */
	messaging::ContentLanguages&       languages()       { return languages_; }
	const messaging::ContentLanguages& languages() const { return languages_; }

	int agentStatus;
	static const int AGENT_UNKNOWN 	= 0;	// Agent not created yet
	static const int AGENT_CREATED 	= 1;	// Agnet created
	static const int AGENT_INITED 	= 2;	// Agent est lancé mais non enregistré auprès de l'AMS, aucun nom aucune adress
	static const int AGENT_ACTIVE 	= 3;	// Agent est répértorié auprès de lAMS et peut accéder aux services
	static const int AGENT_SUSPENDED= 4;	// Tous les behaviors de l'agent sont suspondus
	static const int AGENT_TRANSIT 	= 5;	// Agent en migration vers une autre station
	static const int AGENT_WAITING 	= 6;	// Tous les behaviors de l'agent sont temporairement suspondu
	static const int AGENT_DELETED 	= 7;	// L'exécution de l'agent est terminée et n'est plus répértorié au sein de l'AMS
	static const int AGENT_WAKING 	= 8; 	// reprendre le travail;


	int sendMsgMonitor(std::string);
	pid_t chldpid;
	pid_t ppid;

	Agent* this_agent;

	void signal_handler(const boost::system::error_code& error, int signal_number);



	void addAttribut(std::string);
	void removeAttribut(std::string);

	void setAttribut(std::string, std::string);
	std::string getAttribut(std::string);

	// Publie les attributs dans l'environnement (non bloquant). Pour écrire
	// d'autres entrées (objets, fusion, durée de vie) : platform::EnvClient.
	void attributUpdated();

private:

	// Fin de l'agent : désenregistrement AMS/DF, livraison des messages en
	// attente, puis _exit(0) (processus d'agent) - ancien doDelete local.
	[[noreturn]] void finalizeAndExit();
	void migrateNow();
	void publishState(const std::string& state);

	std::shared_ptr<messaging::ITransport> transport_;
	std::shared_ptr<messaging::ITransport> transport_view_;
	mutable std::mutex mailboxes_mtx_;
	std::vector<std::function<void()>> stop_hooks_;   // sous mailboxes_mtx_
	std::map<std::string, std::shared_ptr<messaging::Mailbox>> mailboxes_;
	std::size_t unclaimed_limit_ = 0;   // 0 : celle de la configuration ; sous mailboxes_mtx_
	std::size_t dropped_closed_  = 0;   // jetés par des boîtes fermées ; sous mailboxes_mtx_
	DroppedHandler on_dropped_;         // sous mailboxes_mtx_
	// Messages jetés notés par le fil de livraison, remis au rappel par
	// runOnce(). Partagé avec les boîtes, qui peuvent survivre à l'agent.
	struct DroppedRelay {
		std::mutex mtx;
		Agent*     owner = nullptr;   // nul une fois l'agent détruit
		std::vector<std::pair<std::string, ACLMessage>> events;
	};
	std::shared_ptr<DroppedRelay> dropped_relay_ = std::make_shared<DroppedRelay>();
	messaging::Mailbox::DropHandler droppedRelayFor(const std::string& mailbox) const;
	bool deliverDropped();

	Executor* executor_ = nullptr;
	mutable std::mutex posted_mtx_;
	std::vector<std::function<void()>> posted_;
	std::size_t rr_ = 0;
	std::set<Behaviour*> owned_;   // behaviours confiés à l'agent ; sous posted_mtx_
	bool paused_ = false;
	std::atomic<bool> delete_requested_{false};
	// Exception sortie d'un behaviour : trace, puis arrêt propre de l'agent.
	void behaviourFailed(const std::string& what);
	void leavePlatformFailed(const std::string& what);
	bool left_platform_ = false;   // AMS et DF déjà prévenus (arrêt sur exception)
	std::atomic<std::uint64_t> conversation_seq_{0};
	std::shared_ptr<protocols::SubConversations> sub_conversations_ =
		std::make_shared<protocols::SubConversations>();
	messaging::ContentLanguages languages_;
	bool in_process_ = false;   // processus d'agent (après fork)
	bool env_published_ = false; // attributUpdated() appelé : entrée à retirer à la fin
	MigrationTarget migration_target_;

	std::map<std::string,std::string> attributs;

	std::string get_msg_queue_name();

	int action_to_do;
	boost::asio::io_service io_serv;

	std::vector<Behaviour*> behaviourList;
	AgentID agentId;
	std::string agentName;
	std::string agentDateCreate;
	int debug;

	std::unique_ptr<udp_client_server::udp_client> udpMonitor;

};

}
#else
namespace gagent {
	class Agent;
}
#endif /* AGENT_H_ */
