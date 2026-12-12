/*
 * AgentCore.hpp
 *
 *  Created on: 7 août 2014
 *      Author: cyberjunky
 */




#ifndef AGENTCORE_HPP_
#define AGENTCORE_HPP_


#include <string>
#include <sys/types.h>
#include <sys/wait.h>
#include <cstddef>
#include <signal.h>
#include <iostream>
#include <unistd.h>
#include <libconfig.h++>
#include <gagent/env/Environnement.hpp>

namespace gagent {

class AgentCore {
public:

	/**
	 * Prépare le processus lanceur : lit config.cfg et installe l'arrêt
	 * propre. Sur SIGINT (Ctrl+C), SIGTERM ou SIGQUIT, le lanceur demande à
	 * chacun de ses agents de s'arrêter (SIGTERM : takeDown() puis
	 * désinscription AMS/DF), attend SHUTDOWN_GRACE_MS, tue ceux qui restent,
	 * puis se termine. Un signal envoyé à un seul agent n'arrête que lui.
	 */
	static void initAgentSystem();

	/** Délai laissé aux agents pour s'arrêter avant SIGKILL. */
	static constexpr int SHUTDOWN_GRACE_MS = 3000;

	/**
	 * Note un processus fils (agent, environnement) à arrêter avec le
	 * lanceur. Appelé par Agent::init() ; sûr depuis n'importe quel thread.
	 */
	static void registerChild(pid_t pid);

	/**
	 * Dans un processus qui vient de naître par fork() : oublie les fils du
	 * parent et remet SIGINT, SIGTERM, SIGQUIT au défaut (l'agent installe
	 * ensuite son propre arrêt propre).
	 */
	static void resetAfterFork();

	static void stopAgentSystem();

	static void syncAgentSystem();

	static void initEnvironnementSystem(gagent::Environnement&);


private:
	static void cache_signal_handler(int);

	static std::string ipAdrMon;
	static std::string portMon;

	static std::string ipAdrPlt;
	static std::string portPlt;

	static std::string ipAdrMng;
	static std::string portMng;

};

} /* namespace gagent */

#endif /* AGENTCORE_HPP_ */
