/*
 * AgentCore.cpp
 *
 *  Created on: 7 août 2014
 *      Author: cyberjunky
 */

#include "AgentCore.hpp"
#include <gagent/platform/PlatformConfig.hpp>
#include <atomic>
#include <cstring>
#include <ctime>
#include <thread>

namespace gagent {

	std::string AgentCore::ipAdrMon = "";
	std::string AgentCore::portMon	= "";

	std::string AgentCore::ipAdrPlt = "";
	std::string AgentCore::portPlt  = "";

	std::string AgentCore::ipAdrMng = "";
	std::string AgentCore::portMng  = "";

void AgentCore::initAgentSystem() {
	// Arrêt propre du lanceur et de ses agents (voir cache_signal_handler).
	// Les trois signaux sont bloqués pendant le gestionnaire : un second
	// Ctrl+C n'interrompt pas l'arrêt en cours.
	struct sigaction sa{};
	sa.sa_handler = AgentCore::cache_signal_handler;
	sigemptyset(&sa.sa_mask);
	sigaddset(&sa.sa_mask, SIGINT);
	sigaddset(&sa.sa_mask, SIGTERM);
	sigaddset(&sa.sa_mask, SIGQUIT);
	sa.sa_flags = SA_RESTART;
	sigaction(SIGINT,  &sa, nullptr);
	sigaction(SIGTERM, &sa, nullptr);
	sigaction(SIGQUIT, &sa, nullptr);

	libconfig::Config cfg;

	try {
		cfg.readFile("config.cfg");
	} catch (const libconfig::FileIOException &fioex) {
		std::cerr << "I/O error while reading file configuration." << std::endl;
	} catch (const libconfig::ParseException &pex) {
		std::cerr << "Parse error at " << pex.getFile() << ":" << pex.getLine() << " - " << pex.getError() << std::endl;
	}

	try {
		AgentCore::ipAdrPlt	= *cfg.lookup("plt_address");
		AgentCore::portPlt	= *cfg.lookup("plt_port");
		AgentCore::ipAdrMng	= *cfg.lookup("mng_address");
		AgentCore::portMng	= *cfg.lookup("mng_port");
		AgentCore::ipAdrMon	= *cfg.lookup("mon_address");
		AgentCore::portMon	= *cfg.lookup("mon_port");

	} catch (const libconfig::SettingNotFoundException &nfex) {
		std::cerr << "No setting in configuration file. The defaults values are set" << std::endl;
	} catch (...) {
		std::cerr << "Unknown exception caught\n";
		std::cerr << "the defaults values are set" << std::endl;
	}

}

void AgentCore::stopAgentSystem() {

}



void AgentCore::syncAgentSystem() {
	while (waitpid(-1, NULL, 0) > 0);
}

// -- Fils du lanceur ------------------------------------------------------------
//
// Lus par le gestionnaire de signal : tableau sans verrou, pid 0 = case libre.

namespace {

constexpr int kMaxChildren = 1024;
std::atomic<pid_t> g_children[kMaxChildren];
std::atomic<bool>  g_shutting_down{false};

void say(const char* s)
{
	ssize_t r = ::write(STDERR_FILENO, s, std::strlen(s));
	(void)r;
}

/** Vrai si <pid> est un fils de ce processus pas encore terminé. */
bool child_running(pid_t pid)
{
	return ::waitpid(pid, nullptr, WNOHANG) == 0;
}

} // namespace

void AgentCore::registerChild(pid_t pid)
{
	if (pid <= 0) return;
	for (auto& c : g_children) {
		pid_t expected = 0;
		if (c.compare_exchange_strong(expected, pid)) return;
		if (expected == pid) return;
	}
	// Plus de place : ce fils ne sera pas prévenu à l'arrêt (rare : 1024
	// agents dans un même lanceur).
}

void AgentCore::resetAfterFork()
{
	for (auto& c : g_children) c.store(0);
	g_shutting_down.store(false);
	::signal(SIGINT,  SIG_DFL);
	::signal(SIGTERM, SIG_DFL);
	::signal(SIGQUIT, SIG_DFL);
}

// Gestionnaire du lanceur. N'appelle que des fonctions sûres dans un
// gestionnaire de signal (kill, waitpid, nanosleep, write, _exit).
void AgentCore::cache_signal_handler(int signal_num) {
	if (g_shutting_down.exchange(true)) return;   // déjà en cours

	switch (signal_num) {
		case SIGINT:  say("\n[gAgent] SIGINT : arrêt des agents...\n");  break;
		case SIGTERM: say("[gAgent] SIGTERM : arrêt des agents...\n"); break;
		default:      say("[gAgent] signal : arrêt des agents...\n");  break;
	}

	// Chaque agent s'arrête lui-même (takeDown, désinscription). Avec
	// Ctrl+C, il a déjà reçu SIGINT du terminal : un second signal ne
	// change rien.
	for (auto& c : g_children) {
		pid_t p = c.load();
		if (p > 0 && child_running(p)) ::kill(p, SIGTERM);
	}

	// Attendre qu'ils aient fini, SHUTDOWN_GRACE_MS au plus.
	const struct timespec step { 0, 50 * 1000 * 1000 };
	for (int waited = 0; waited < SHUTDOWN_GRACE_MS; waited += 50) {
		bool any = false;
		for (auto& c : g_children) {
			pid_t p = c.load();
			if (p <= 0) continue;
			if (child_running(p)) any = true;
			else c.store(0);
		}
		if (!any) break;
		::nanosleep(&step, nullptr);
	}

	// Ceux qui ne répondent pas.
	bool killed = false;
	for (auto& c : g_children) {
		pid_t p = c.load();
		if (p > 0 && child_running(p)) {
			::kill(p, SIGKILL);
			::waitpid(p, nullptr, 0);
			killed = true;
		}
	}
	if (killed) say("[gAgent] agents arrêtés de force (SIGKILL) après le délai\n");

	_exit(signal_num == SIGINT ? 130 : EXIT_SUCCESS);
}


void AgentCore::initEnvironnementSystem(gagent::Environnement& env) {
	pid_t pid = fork();
	if (pid == -1) {
		std::cerr << "error fork" << std::endl;
	}
	if (pid > 0) { registerChild(pid); return; }
	if (pid == 0) {
		resetAfterFork();
		std::string sock_path = gagent::platform::env_socket_path();
		std::thread(&gagent::Environnement::serve, &env, sock_path).detach();
		env.start();    // bloque dans event_loop() jusqu'à la fin de la simulation
		_exit(0);       // event_loop() terminée - sortie propre sans dupliquer les agents
	}
}

} /* namespace gagent */
