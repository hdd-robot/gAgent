#include "Agent.hpp"
#include "AgentFactory.hpp"
#include "AgentCore.hpp"
#include <gagent/platform/AMSClient.hpp>
#include <gagent/platform/PlatformConfig.hpp>
#include <gagent/platform/DFClient.hpp>
#include <gagent/platform/EnvClient.hpp>
#include <gagent/utils/Logger.hpp>
#include <set>
#include <gagent/utils/ErrorHandler.hpp>
#include <gagent/messaging/AclMQ.hpp>
#include <gagent/messaging/ZmqTransport.hpp>
#include <gagent/core/Executor.hpp>
#include "../../platform/common/socket_utils.hpp"
#include <pthread.h>
#include <sys/wait.h>  // For waitpid()
#include <unistd.h>    // For usleep()
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <algorithm>



namespace gagent {

Agent::Agent(){
	this_agent = this;
	chldpid = 0;
	ppid    = 0;
	agentStatus = AGENT_CREATED;
	dropped_relay_->owner = this;
}

Agent::~Agent() {
	stopMailboxes();
	{
		// Une boîte encore tenue ailleurs ne doit plus rien noter ici.
		std::lock_guard<std::mutex> lk(dropped_relay_->mtx);
		dropped_relay_->owner = nullptr;
		dropped_relay_->events.clear();
	}
	// Les behaviours confiés à l'agent et pas encore finis. Ceux de l'appelant
	// ne sont pas touchés : ils ont pu être détruits avant l'agent.
	std::set<Behaviour*> owned;
	{
		std::lock_guard<std::mutex> lk(posted_mtx_);
		owned.swap(owned_);
	}
	for (Behaviour* b : owned) delete b;
	behaviourList.clear();
}

void Agent::init() {
	pid_t pid;
	ppid = getpid();

	pid = fork();
	if (pid == -1) {
		throw gagent::InitializationException(
		    std::string("fork() failed: ") + std::strerror(errno));
	}
	if (pid > 0) { // the boss

		this->ppid = getpid();
		this->chldpid = pid;
		AgentCore::registerChild(pid);   // arrêté avec le lanceur

		this_agent = this;
		return;
	}
	if (pid == 0) { // the child

		// Rien du parent ne doit survivre ici : ni son gestionnaire de
		// signaux (qui arrête tout le groupe), ni la liste de ses fils, ni
		// les sockets du serveur de migration (le port resterait pris).
		AgentCore::resetAfterFork();
		AgentFactory::closeInheritedSockets();

		this->ppid = getppid();
		this->chldpid = getpid();

		this_agent = this;
		this->debug = 1;

		this->_init(debug);
	}

}

// -- Transport vu par les behaviours ------------------------------------------
//
// transport() rend une vue qui envoie par le transport réel mais qui, pour la
// réception, passe par les boîtes aux lettres de l'agent : l'ancien code qui
// appelle transport().bind/receive/unlink continue de fonctionner sans jamais
// lire le transport lui-même (un seul lecteur par file).

namespace {

class AgentTransportView : public messaging::ITransport {
public:
	AgentTransportView(Agent& ag, std::shared_ptr<messaging::ITransport> base)
		: ag_(ag), base_(std::move(base)) {}

	std::string bind(const std::string& name) override {
		ag_.mailbox(name);
		return name;
	}
	bool send(const std::string& to, const ACLMessage& msg) override {
		return base_->send(to, msg);
	}
	std::optional<ACLMessage> receive(const std::string& name, int timeout_ms) override {
		// Ancien code : lit la file par défaut (messages réclamés par aucun
		// behaviour) de la boîte, en attente bloquante.
		return ag_.mailbox(name)->take(messaging::Mailbox::UNCLAIMED, timeout_ms);
	}
	void unlink(const std::string& name) override { ag_.unlinkMailbox(name); }
	void flush() override { base_->flush(); }

	bool bindPush(const std::string& name, messaging::Delivery d) override {
		return base_->bindPush(name, std::move(d));
	}
	void unbindPush(const std::string& name) override { base_->unbindPush(name); }

private:
	Agent& ag_;
	std::shared_ptr<messaging::ITransport> base_;
};

} // namespace

messaging::ITransport& Agent::transport() {
	std::lock_guard<std::mutex> lk(mailboxes_mtx_);
	if (!transport_)
		transport_ = std::make_shared<messaging::ZmqTransport>();
	if (!transport_view_)
		transport_view_ = std::make_shared<AgentTransportView>(*this, transport_);
	return *transport_view_;
}

bool Agent::hasTransport() const {
	std::lock_guard<std::mutex> lk(mailboxes_mtx_);
	return transport_ != nullptr;
}

void Agent::setTransport(std::shared_ptr<messaging::ITransport> t) {
	std::lock_guard<std::mutex> lk(mailboxes_mtx_);
	transport_ = std::move(t);
	transport_view_.reset();
}

std::shared_ptr<messaging::Mailbox> Agent::mailbox(const std::string& name) {
	std::shared_ptr<messaging::Mailbox> mb;
	bool created = false;
	{
		std::lock_guard<std::mutex> lk(mailboxes_mtx_);
		if (!transport_)
			transport_ = std::make_shared<messaging::ZmqTransport>();
		auto& slot = mailboxes_[name];
		if (!slot) {
			slot = std::make_shared<messaging::Mailbox>(transport_, name);
			// Limite de la file par défaut : celle de l'agent, sinon celle
			// de la configuration de la plateforme (1000 à défaut).
			slot->setUnclaimedLimit(unclaimed_limit_ > 0
				? unclaimed_limit_ : platform::PlatformConfig::instance().unclaimedLimit());
			if (on_dropped_) slot->setDropHandler(droppedRelayFor(name));
			created = true;
		}
		mb = slot;
	}
	if (created) mb->start();
	return mb;
}

void Agent::setUnclaimedLimit(std::size_t limit) {
	std::vector<std::shared_ptr<messaging::Mailbox>> all;
	{
		std::lock_guard<std::mutex> lk(mailboxes_mtx_);
		if (limit == 0) {
			LOG_JSON_WARNING("mailbox_limit_invalid", {"subject", agentId.getAgentName()}, {"value", 0});
			return;
		}
		unclaimed_limit_ = limit;
		for (auto& m : mailboxes_) all.push_back(m.second);
	}
	for (auto& mb : all) mb->setUnclaimedLimit(limit);
}

std::size_t Agent::droppedMessages() const {
	std::lock_guard<std::mutex> lk(mailboxes_mtx_);
	std::size_t n = dropped_closed_;
	for (const auto& m : mailboxes_) n += m.second->dropped();
	return n;
}

void Agent::setDroppedHandler(DroppedHandler handler) {
	std::vector<std::pair<std::string, std::shared_ptr<messaging::Mailbox>>> all;
	{
		std::lock_guard<std::mutex> lk(mailboxes_mtx_);
		on_dropped_ = handler;
		for (auto& m : mailboxes_) all.emplace_back(m.first, m.second);
	}
	for (auto& [name, mb] : all) {
		if (handler) mb->setDropHandler(droppedRelayFor(name));
		else         mb->setDropHandler(nullptr);
	}
}

// Appelé par le fil qui a causé le rejet (souvent celui qui livre les
// messages) : il note le message et réveille l'agent ; le rappel de
// l'application s'exécute dans runOnce(), sur le fil des behaviours.
messaging::Mailbox::DropHandler Agent::droppedRelayFor(const std::string& mailbox) const {
	return [relay = dropped_relay_, mailbox](const ACLMessage& m) {
		std::lock_guard<std::mutex> lk(relay->mtx);
		if (!relay->owner) return;
		relay->events.emplace_back(mailbox, m);
		if (Executor* ex = relay->owner->executor()) ex->wake(*relay->owner);
	};
}

bool Agent::deliverDropped() {
	std::vector<std::pair<std::string, ACLMessage>> events;
	{
		std::lock_guard<std::mutex> lk(dropped_relay_->mtx);
		events.swap(dropped_relay_->events);
	}
	if (events.empty()) return false;
	DroppedHandler handler;
	{
		std::lock_guard<std::mutex> lk(mailboxes_mtx_);
		handler = on_dropped_;
	}
	if (handler)
		for (const auto& [box, msg] : events) handler(box, msg);
	return true;
}

void Agent::unlinkMailbox(const std::string& name) {
	std::shared_ptr<messaging::Mailbox> mb;
	std::shared_ptr<messaging::ITransport> base;
	{
		std::lock_guard<std::mutex> lk(mailboxes_mtx_);
		auto it = mailboxes_.find(name);
		if (it != mailboxes_.end()) {
			mb = it->second;
			dropped_closed_ += mb->dropped();
			mailboxes_.erase(it);
		}
		base = transport_;
	}
	if (mb) mb->stop();            // plus de livraison (lecteur débranché)
	if (base) base->unlink(name);  // puis fermeture du socket et AMS
}

void Agent::stopMailboxes() {
	std::vector<std::shared_ptr<messaging::Mailbox>> all;
	std::vector<std::function<void()>> hooks;
	{
		std::lock_guard<std::mutex> lk(mailboxes_mtx_);
		for (auto& [n, mb] : mailboxes_) all.push_back(mb);
		hooks.swap(stop_hooks_);
	}
	for (auto& mb : all) mb->stop();
	for (auto& h : hooks) h();
}

void Agent::addStopHook(std::function<void()> fn) {
	std::lock_guard<std::mutex> lk(mailboxes_mtx_);
	stop_hooks_.push_back(std::move(fn));
}

// -- Processus d'agent --------------------------------------------------------

void Agent::_init(int dbg) {

	in_process_ = true;
	{
		std::lock_guard<std::mutex> lk(mailboxes_mtx_);
		if (!transport_)
			transport_ = std::make_shared<messaging::ZmqTransport>();
	}

	this->agentStatus = AGENT_INITED;
	{
		std::thread sig(&Agent::listener_extern_signals_Thread, this);
#ifdef __linux__
		pthread_setname_np(sig.native_handle(), "gagent-signals");
#endif
		sig.detach();
	}

	if (dbg > 0) {
		this->udpMonitor = std::make_unique<udp_client_server::udp_client>("127.0.0.1", 40013);
	}

	std::string pid = boost::lexical_cast<std::string>(chldpid);
	std::cout << "start Agent :" + pid << std::endl;
	this->sendMsgMonitor("Start agent PID : " + pid);

	// Enregistrement FIPA auprès de l'AMS. Un nom déjà porté par un agent
	// vivant est refusé : le second agent lirait la file du premier et lui
	// volerait ses messages. Il s'arrête alors avant setup(), sans toucher
	// à ce qui appartient au premier (AMS, DF, file).
	{
		std::string name = agentId.getAgentName();
		if (name.empty()) name = agentId.getAgentID();

		// Les lignes du journal JSON de ce processus portent le nom de l'agent.
		Logger::setAgent(name);

		auto refuse = [&](const char* why) {
			std::cerr << "[Agent] nom " << name << " déjà pris (" << why
			          << ") : agent non démarré\n";
			LOG_JSON("agent_start",
			    {"subject", name},
			    {"status", "refused_duplicate_name"},
			    {"reason", why}
			);
			std::cout.flush();
			_exit(EXIT_FAILURE);
		};

		// Mode local : la file du nom a-t-elle déjà un lecteur vivant ?
		if (messaging::acl_endpoint_in_use(name))
			refuse("file locale déjà lue");

		// Auteur des écritures de ce processus dans l'environnement.
		gagent::platform::EnvClient::setDefaultAuthor(name);

		gagent::platform::AMSClient ams;
		auto reg = ams.tryRegisterAgent(name, chldpid, get_msg_queue_name());
		if (reg == gagent::platform::AMSClient::RegisterResult::Refused)
			refuse("refusé par l'AMS");
		if (reg == gagent::platform::AMSClient::RegisterResult::Ok) {
			this->agentStatus = AGENT_ACTIVE;
			LOG_JSON("agent_start",
			    {"subject", name},
			    {"status", "active"}
			);
		} else {
			// Mode dégradé : AMS non disponible, l'agent tourne sans enregistrement FIPA.
			// Le routage inter-agents reste fonctionnel en mode local (IPC ZMQ).
			LOG_JSON("agent_start",
			    {"subject", name},
			    {"status", "degraded_no_ams"}
			);
		}
	}

	// Dans ce processus, l'API libre acl_* passe par les boîtes de l'agent :
	// le lecteur ZMQ unique est le seul à lire les sockets.
	{
		auto r = std::make_shared<messaging::AclRedirect>();
		r->bind = [this](const std::string& n) {
			mailbox(n);
			std::string ep;
			if (messaging::ZmqReader::instance().owns(n))
				messaging::PullCache::instance().get(n, &ep);
			return ep;
		};
		r->receive = [this](const std::string& n, int timeout_ms) {
			return mailbox(n)->take(messaging::Mailbox::UNCLAIMED, timeout_ms);
		};
		r->unlink = [this](const std::string& n) { unlinkMailbox(n); };
		messaging::setAclRedirect(std::move(r));
	}

	// Thread d'agent = ce thread : behaviours coopératifs, un à la fois.
	this->setup();          // les behaviours ajoutés ici démarrent au premier pas
	if (agentStatus == AGENT_ACTIVE) {
		std::string name = agentId.getAgentName();
		if (name.empty()) name = agentId.getAgentID();
		gagent::platform::DFClient().registerLanguages(name, languages_.names());
	}
	RealExecutor ex;
	ex.add(*this);
	ex.run();

	this->stopMailboxes();
	this->takeDown();
	this->finalizeAndExit();
}

// -- Exécution coopérative ----------------------------------------------------

void Agent::post(std::function<void()> fn) {
	if (!executor_) { fn(); return; }
	{
		std::lock_guard<std::mutex> lk(posted_mtx_);
		posted_.push_back(std::move(fn));
	}
	executor_->wake(*this);
}

bool Agent::runOnce() {
	std::vector<std::function<void()>> cmds;
	{
		std::lock_guard<std::mutex> lk(posted_mtx_);
		cmds.swap(posted_);
	}
	for (auto& c : cmds) c();
	const bool did_dropped = deliverDropped();   // messages jetés : rappel de l'application
	const bool did_cmds = !cmds.empty() || did_dropped;

	if (delete_requested_ || paused_) return did_cmds;

	const auto now = time::currentClock().now();
	const std::size_t n = behaviourList.size();
	for (std::size_t k = 0; k < n; ++k) {
		const std::size_t idx = (rr_ + k) % n;
		Behaviour* b = behaviourList[idx];
		auto& S = b->sched_;

		if (S.state == Behaviour::RunState::Done) {
			// Déjà fini quand il a été ajouté : il n'a rien à faire dans la liste.
			behaviourList.erase(behaviourList.begin() + static_cast<std::ptrdiff_t>(idx));
			rr_ = idx;
			return true;
		}
		if (S.state == Behaviour::RunState::New) {
			S.state = Behaviour::RunState::Ready;
			b->onStart();
		}
		if (S.state == Behaviour::RunState::Blocked) {
			const bool woke = S.wake.exchange(false);
			const bool due  = S.block_until && now >= *S.block_until;
			if (!woke && !due) continue;
			S.state = Behaviour::RunState::Ready;
		}

		// Prêt : une action(). Un réveil reçu pendant action() est conservé
		// (wake), ce qui empêche de bloquer sur un message déjà arrivé.
		S.wake.store(false);
		S.block_requested = false;
		S.block_until.reset();

		// Une exception sortie d'un behaviour ne tue pas le processus sans
		// prévenir : elle est tracée, puis l'agent s'arrête comme après
		// doDelete() (takeDown(), retrait de la plateforme).
		bool ended = false;
		try {
			b->action();
			rr_ = idx + 1;
			ended = b->done();
			if (ended) b->onEnd();
		} catch (const std::exception& e) {
			behaviourFailed(e.what());
			return true;
		} catch (...) {
			behaviourFailed("exception inconnue");
			return true;
		}

		if (ended) {
			S.state = Behaviour::RunState::Done;
			b->releaseInbox();
			// Fini : retiré de la liste, qui ne grossit donc pas avec le nombre
			// de conversations passées. action() ou onEnd() ont pu la modifier.
			auto it = std::find(behaviourList.begin(), behaviourList.end(), b);
			if (it != behaviourList.end()) {
				rr_ = static_cast<std::size_t>(it - behaviourList.begin());
				behaviourList.erase(it);
			}
			if (S.owned) {   // S n'est plus valide après ceci
				{
					std::lock_guard<std::mutex> lk(posted_mtx_);
					owned_.erase(b);
				}
				delete b;
			}
		} else if (S.block_requested) {
			if (S.wake.load() || b->pendingMessages() > 0)
				S.state = Behaviour::RunState::Ready;
			else
				S.state = Behaviour::RunState::Blocked;
		}
		return true;
	}
	return did_cmds;
}

void Agent::behaviourFailed(const std::string& what) {
	std::string name = agentId.getAgentName();
	if (name.empty()) name = agentId.getAgentID();
	std::cerr << "[Agent] " << name << " : exception dans un behaviour : " << what
	          << " ; arrêt de l'agent" << std::endl;
	LOG_JSON_ERROR("behaviour_exception", {"subject", name}, {"error", what});
	delete_requested_ = true;
	leavePlatformFailed(what);
}

// Arrêt sur exception : l'AMS apprend la raison (ses abonnés reçoivent
// "dead"), et le DF retire les services de l'agent - sans quoi il
// continuerait d'annoncer les compétences d'un agent qui ne répond plus.
// Seulement pour un agent de la plateforme : processus d'agent, ou agent
// d'un exécuteur relié par le transport ZeroMQ. Un agent de simulation
// (autre transport) n'y est pas inscrit.
void Agent::leavePlatformFailed(const std::string& what) {
	std::set<std::string> names;
	{
		std::lock_guard<std::mutex> lk(mailboxes_mtx_);
		if (!in_process_ && !dynamic_cast<messaging::ZmqTransport*>(transport_.get())) return;
		for (const auto& m : mailboxes_) names.insert(m.first);
	}
	std::string name = agentId.getAgentName();
	if (name.empty()) name = agentId.getAgentID();
	names.insert(name);
	// L'agent peut être connu sous le nom de chacune de ses files.
	gagent::platform::AMSClient ams;
	gagent::platform::DFClient  df;
	for (const auto& n : names) {
		ams.deregisterFailed(n, what);
		df.deregisterAgent(n);
	}
	left_platform_ = true;
}

std::optional<time::TimePoint> Agent::nextDeadline() const {
	// Suspendu : aucun behaviour ne s'exécute, une échéance passée ferait
	// tourner l'exécuteur à vide. Elles sont reprises au réveil.
	if (paused_) return std::nullopt;
	std::optional<time::TimePoint> best;
	for (Behaviour* b : behaviourList) {
		const auto& S = b->sched_;
		if (S.state != Behaviour::RunState::Blocked || !S.block_until) continue;
		if (!best || *S.block_until < *best) best = S.block_until;
	}
	return best;
}

bool Agent::finished() const {
	if (delete_requested_) return true;
	{
		std::lock_guard<std::mutex> lk(posted_mtx_);
		if (!posted_.empty()) return false;   // ex. addBehaviour() en attente
	}
	{
		std::lock_guard<std::mutex> lk(dropped_relay_->mtx);
		if (!dropped_relay_->events.empty()) return false;   // rappel à faire
	}
	for (Behaviour* b : behaviourList)
		if (b->sched_.state != Behaviour::RunState::Done) return false;
	return true;
}

std::size_t Agent::activeBehaviourCount() const {
	std::size_t n = 0;
	for (Behaviour* b : behaviourList)
		if (b->sched_.state != Behaviour::RunState::Done) ++n;
	return n;
}

void Agent::listener_extern_signals_Thread() {

	try {
		boost::asio::signal_set signals(io_serv);

		signals.add(SIG_AGENT_DELETE);
		signals.add(SIG_AGENT_ACTIVE);
		signals.add(SIG_AGENT_SUSPEND);
		signals.add(SIG_AGENT_WAKE);
		signals.add(SIG_AGENT_WAIT);
		signals.add(SIG_AGENT_TRANSIT);
		// Arrêt propre sur Ctrl+C, kill, SIGQUIT : comme doDelete().
		signals.add(SIGINT);
		signals.add(SIGTERM);
		signals.add(SIGQUIT);

		signals.async_wait(
				boost::bind(&Agent::signal_handler, this->this_agent, boost::asio::placeholders::error,
						boost::asio::placeholders::signal_number));

		io_serv.run();

		for (;;) {
			io_serv.reset();
			signals.async_wait(
					boost::bind(&Agent::signal_handler, this->this_agent, boost::asio::placeholders::error,
							boost::asio::placeholders::signal_number));
			io_serv.run();
			std::this_thread::yield();
		}
	} catch (std::exception& e) {

		std::cerr << e.what() << std::endl;
	}

}

void Agent::migrateNow() {
			std::cout << "AGENT_TRANSIT" << std::endl;
			LOG_JSON("agent_lifecycle", {"subject", agentId.getAgentName()}, {"state", "transit"});
			{
				// Sérialiser les attributs
				std::string attrs_str;
				for (auto& [k, v] : attributs)
					attrs_str += k + ":" + v + ";";
				if (attrs_str.empty()) attrs_str = "-";

				std::string type_name = agentTypeName();
				std::string ag_name   = agentId.getAgentName();
				if (ag_name.empty()) ag_name = agentId.getAgentID();

				if (type_name.empty()) {
					std::cerr << "[Agent] doMove: agentTypeName() non défini"
					             " - migration annulée\n";
					paused_ = false;   // réactivation
					return;
				}

				// Résoudre le port de migration
				auto& cfg = gagent::platform::PlatformConfig::instance();
				int mport = migration_target_.port > 0
				                ? migration_target_.port
				                : cfg.migrationPort();

				// Connexion TCP vers le serveur de migration de la cible
				int fd = ::socket(AF_INET, SOCK_STREAM, 0);
				bool migrated = false;
				if (fd >= 0) {
					struct sockaddr_in addr{};
					addr.sin_family = AF_INET;
					addr.sin_port   = htons(static_cast<uint16_t>(mport));
					::inet_pton(AF_INET,
					            migration_target_.ip.c_str(), &addr.sin_addr);
					struct timeval tv { cfg.socketTimeout(), 0 };
					::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
					::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

					if (::connect(fd, reinterpret_cast<struct sockaddr*>(&addr),
					              sizeof(addr)) == 0)
					{
						std::string msg = "ARRIVE " + type_name
						                + " " + ag_name
						                + " " + attrs_str + "\n";
						// L'agent n'est parti que si la demande est écrite en
						// entier et que l'autre machine répond OK.
						char resp[16] = {};
						ssize_t got = -1;
						if (platform::write_str(fd, msg)) {
							do got = ::read(fd, resp, sizeof(resp) - 1);
							while (got < 0 && errno == EINTR);
						}
						migrated = got >= 2 && std::string(resp, 2) == "OK";
					}
					::close(fd);
				}

				if (!migrated) {
					std::cerr << "[Agent] doMove: échec connexion à "
					          << migration_target_.ip << ":" << mport
					          << " - migration annulée\n";
					paused_ = false;   // réactivation
					return;
				}

				// Migration réussie : nettoyage et sortie
				std::string name = ag_name;
				LOG_JSON("agent_migrate",
				    {"subject", name},
				    {"to",    migration_target_.ip},
				    {"type",  type_name}
				);
				gagent::platform::AMSClient ams;
				ams.deregisterAgent(name);
				gagent::platform::DFClient df;
				df.deregisterAgent(name);
				leaveEnvironment();
				transport_->flush();
				gagent::platform::EnvClient::flush();
				_exit(0);
			}
}

// Entrées d'agent publiées par attributUpdated() : retirées de
// l'environnement (seulement celles que cet agent a créées). Appelée à
// l'arrêt de l'agent, à sa migration et par les exécuteurs qui le retirent.
void Agent::leaveEnvironment() {
	if (!env_published_) return;
	env_published_ = false;
	gagent::platform::EnvClient::Options o;
	o.type = "agent";
	if (in_process_) {
		// Seul agent du processus : ses entrées sont celles que le processus a créées.
		gagent::platform::EnvClient().remove("", o);
	} else {
		// Plusieurs agents dans ce processus (exécuteur) : son entrée seulement.
		std::string me = agentId.getAgentName();
		if (me.empty()) me = agentId.getAgentID();
		gagent::platform::EnvClient().remove(me, o);
	}
}

// État annoncé à l'AMS (et à ses abonnés) ; rien hors d'un processus d'agent.
void Agent::publishState(const std::string& state) {
	if (!in_process_) return;
	std::string name = agentId.getAgentName();
	if (name.empty()) name = agentId.getAgentID();
	gagent::platform::AMSClient().setState(name, state);
}

// Fin de l'agent : désenregistrement, livraison des messages en attente,
// sortie du processus d'agent.
void Agent::finalizeAndExit() {
	std::string pid = boost::lexical_cast<std::string>(chldpid);
	this->sendMsgMonitor("Stop agent PID : " + pid);

	// Désenregistrement FIPA : AMS + DF
	{
		std::string name = agentId.getAgentName();
		if (name.empty()) name = agentId.getAgentID();
		LOG_JSON("agent_stop", {"subject", name});
		if (!left_platform_) {   // sinon déjà fait, avec la raison de l'arrêt
			gagent::platform::AMSClient ams;
			ams.deregisterAgent(name);
			gagent::platform::DFClient df;
			df.deregisterAgent(name);
		}

		leaveEnvironment();
	}

	// Nettoie la queue de contrôle interne
	std::string mq_name = this->get_msg_queue_name();
	mqd_t mq = mq_open(mq_name.c_str(), O_RDONLY | O_NONBLOCK);
	if (mq != (mqd_t)-1) {
		mq_close(mq);
		mq_unlink(mq_name.c_str());
	}

	// Livre les messages en attente (zmq_ctx_term) avant _exit.
	if (transport_) transport_->flush();
	gagent::platform::EnvClient::flush();
	_exit(0);
}
std::string Agent::get_msg_queue_name() {
	std::string aid = this->agentId.getAgentID();
	if (aid.length() > 8) {
		aid = aid.substr(0, 8);
	}
	return "/" + aid;
}


void Agent::addBehaviour(Behaviour* b) {
	if (!b) return;
	if (!b->this_agent) b->this_agent = this;
	if (b->wantsOwnThread()) b = new ThreadedBehaviour(b);
	if (executor_) {
		// Pendant l'exécution : ajout sur le thread de l'agent.
		post([this, b] { behaviourList.push_back(b); });
		return;
	}
	this->behaviourList.push_back(b);
}

void Agent::addBehaviour(std::unique_ptr<Behaviour> owned) {
	if (!owned) return;
	Behaviour* b = owned.release();
	// Un behaviour à thread propre est enveloppé, et son thread peut encore le
	// lire : il n'est libéré qu'avec le processus.
	b->sched_.owned = !b->wantsOwnThread();
	if (b->sched_.owned) {
		std::lock_guard<std::mutex> lk(posted_mtx_);
		owned_.insert(b);
	}
	addBehaviour(b);
}

void Agent::addThreadedBehaviour(Behaviour* b) {
	if (!b) return;
	if (!b->this_agent) b->this_agent = this;
	addBehaviour(new ThreadedBehaviour(b));
}

// Retire un behaviour de la liste d'exécution.
// À appeler avant init() (ou depuis le thread de l'agent).
void Agent::removeBehaviour(Behaviour* b) {
	auto it = std::find(behaviourList.begin(), behaviourList.end(), b);
	if (it != behaviourList.end())
		behaviourList.erase(it);
}

void Agent::takeDown() {

}

int Agent::sendMsgMonitor(std::string msg) {
	if (!this->udpMonitor) return 0;
	msg = agentId.getAgentID() + " -> " + msg;
	// Le texte et son zéro final, sans lire au-delà de la chaîne ; au plus un
	// datagramme UDP entier (65507 octets de charge utile).
	this->udpMonitor->send(msg.c_str(), std::min<std::size_t>(msg.size() + 1, 65507));
	return 0;
}

AgentID Agent::getAgentId() const {
	return agentId;
}

int Agent::doDelete() {
	return doAction(Agent::AGENT_DELETED);
}

int Agent::doActivate() {
	return doAction(Agent::AGENT_ACTIVE);
}

int Agent::doSuspend() {
	return doAction(Agent::AGENT_SUSPENDED);
}

int Agent::doWait() {
	return doAction(Agent::AGENT_WAITING);
}

int Agent::doWake() {
	return doAction(Agent::AGENT_WAKING);
}

int Agent::doMove() {
	return doAction(Agent::AGENT_TRANSIT);
}

int Agent::doMove(const MigrationTarget& target) {
	migration_target_ = target;
	return doAction(Agent::AGENT_TRANSIT);
}

void Agent::setAgentName(const std::string& name) {
	agentId.setName(name);
}


int Agent::doAction(const int act) {

	// Local : processus de l'agent, ou agent piloté par un exécuteur dans ce
	// processus (simulation, tests). Sinon : signal au processus de l'agent.
	const bool isLocal = executor_ != nullptr || (in_process_ && chldpid == getpid());

	union sigval sval;
	sval.sival_int = 0;

	switch (act) {
	case Agent::AGENT_ACTIVE:
		if (isLocal) {
			post([this] {
				std::cout << "AGENT_ACTIVE" << std::endl;
				LOG_JSON("agent_lifecycle", {"subject", agentId.getAgentName()}, {"state", "active"});
				paused_ = false;
				publishState("active");
			});
		} else {
			sigqueue(chldpid, SIG_AGENT_ACTIVE, sval);
		}
		break;
	case Agent::AGENT_SUSPENDED:
		if (isLocal) {
			post([this] {
				std::cout << "AGENT_SUSPENDED" << std::endl;
				LOG_JSON("agent_lifecycle", {"subject", agentId.getAgentName()}, {"state", "suspended"});
				paused_ = true;
				publishState("suspended");
			});
		} else {
			sigqueue(chldpid, SIG_AGENT_SUSPEND, sval);
		}
		break;
	case Agent::AGENT_TRANSIT:
		if (isLocal) {
			post([this] { migrateNow(); });
		} else {
			sigqueue(chldpid, SIG_AGENT_TRANSIT, sval);
		}
		break;
	case Agent::AGENT_WAITING:
		if (isLocal) {
			post([this] {
				std::cout << "AGENT_WAITING" << std::endl;
				LOG_JSON("agent_lifecycle", {"subject", agentId.getAgentName()}, {"state", "waiting"});
				paused_ = true;
				publishState("waiting");
			});
		} else {
			sigqueue(chldpid, SIG_AGENT_WAIT, sval);
		}
		break;
	case Agent::AGENT_DELETED:
		if (isLocal) {
			// La boucle de l'agent s'arrête après l'action en cours ; le
			// processus enchaîne takeDown() puis finalizeAndExit().
			delete_requested_ = true;
			if (executor_) executor_->wake(*this);
			else if (in_process_) finalizeAndExit();
		} else {
			// Demande externe : envoie le signal au child
			sigqueue(chldpid, SIG_AGENT_DELETE, sval);
		}
		break;
	case Agent::AGENT_WAKING:
		if (isLocal) {
			post([this] {
				std::cout << "AGENT_WAKING" << std::endl;
				LOG_JSON("agent_lifecycle", {"subject", agentId.getAgentName()}, {"state", "waking"});
				paused_ = false;
				publishState("active");
			});
		} else {
			sigqueue(chldpid, SIG_AGENT_WAKE, sval);
		}
		break;
	default:
		break;
	}
	return 0;
}

void Agent::signal_handler(const boost::system::error_code& error, int signal_number) {
	if (error) return;
	switch (signal_number) {
	case SIGINT:
	case SIGTERM:
	case SIGQUIT: {
		// Premier signal : arrêt propre (takeDown, désinscription). Le même
		// signal une seconde fois (second Ctrl+C) : sortie immédiate, pour un
		// agent bloqué dans son action(). Un signal d'un autre type ne force
		// rien : avec Ctrl+C, l'agent reçoit SIGINT du terminal puis SIGTERM
		// du lanceur.
		static int first = 0;
		if (first == 0) {
			first = signal_number;
			LOG_JSON("agent_lifecycle", {"subject", agentId.getAgentName()},
			         {"state", "stopping"}, {"signal", signal_number});
			this_agent->doAction(Agent::AGENT_DELETED);
		} else if (first == signal_number) {
			_exit(128 + signal_number);
		}
		break;
	}
	case SIG_AGENT_DELETE:
		this_agent->doAction(Agent::AGENT_DELETED);
		break;
	case SIG_AGENT_ACTIVE:
		this_agent->doAction(Agent::AGENT_ACTIVE);
		break;
	case SIG_AGENT_SUSPEND:
		this_agent->doAction(Agent::AGENT_SUSPENDED);
		break;
	case SIG_AGENT_WAKE:
		this_agent->doAction(Agent::AGENT_WAKING);
		break;
	case SIG_AGENT_WAIT:
		this_agent->doAction(Agent::AGENT_WAITING);
		break;
	case SIG_AGENT_TRANSIT:
		this_agent->doAction(Agent::AGENT_TRANSIT);
		break;
	}
}


// Publie les attributs dans l'environnement : une entrée de type "agent",
// remplacée en entier. Son id est la valeur de la clé id de l'environnement
// (link_id), sinon le nom de l'agent ; l'auteur est l'agent (noté par
// l'environnement). Envoi non bloquant : si l'environnement est absent ou
// lent, l'écriture est comptée comme perdue (EnvClient::droppedWrites) et
// l'agent continue.
void Agent::attributUpdated() {
	std::string me = agentId.getAgentName();
	if (me.empty()) me = agentId.getAgentID();
	gagent::platform::EnvClient::Options o;
	o.type       = "agent";
	o.default_id = me;
	gagent::platform::EnvClient().put("", attributs, o);
	env_published_ = true;
}

void Agent::addAttribut(std::string attr) {
	this->attributs.insert(std::make_pair(attr,""));
}

void Agent::removeAttribut(std::string attr) {
	this->attributs.erase(attr);
}

void Agent::setAttribut(std::string attr, std::string val) {
	std::map<std::string,std::string>::iterator it;
	it=this->attributs.find(attr);
	if (it != this->attributs.end()) {
		this->attributs[attr] = val;
	//	this->attributUpdated();
	}
}

std::string Agent::getAttribut(std::string attr) {
	auto it = this->attributs.find(attr);
	if (it == this->attributs.end())
		return "";
	return it->second;
}

}
// -- Identifiants de conversation ---------------------------------------------

#include <gagent/protocols/ConversationId.hpp>

namespace gagent {
namespace protocols {

std::string makeConversationId(Agent* ag, const std::string& prefix,
                               const std::string& name)
{
    static std::atomic<std::uint64_t> process_seq{0};
    const std::uint64_t n = ag ? ag->nextConversationSeq() : ++process_seq;
    std::string id = prefix + "-" + name;
    if (!time::currentClock().isDeterministic())
        id += "-" + std::to_string(::getpid());
    return id + "-" + std::to_string(n);
}

} // namespace protocols
} // namespace gagent
