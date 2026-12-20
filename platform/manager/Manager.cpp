#include "Manager.hpp"
#include <gagent/fipa/Directory.hpp>
#include <gagent/platform/PlatformConfig.hpp>

#include <gagent/core/Agent.hpp>   // signaux SIG_AGENT_*

#include <iostream>
#include <iomanip>
#include <sstream>
#include <chrono>
#include <thread>

namespace gagent {
namespace platform {

/* ------------------------------------------------------------------ */
/* Affichage                                                            */
/* ------------------------------------------------------------------ */

static const char* state_color(const std::string& state)
{
    if (state == "active")    return "\033[32m";  // vert
    if (state == "suspended") return "\033[33m";  // jaune
    if (state == "waiting")   return "\033[36m";  // cyan
    if (state == "deleted")   return "\033[31m";  // rouge
    return "\033[0m";
}
static const char* RESET = "\033[0m";
static const char* BOLD  = "\033[1m";

void Manager::print_agents(const std::vector<AgentInfo>& agents)
{
    if (agents.empty()) {
        std::cout << "  (aucun agent enregistré)\n";
        return;
    }
    std::cout << BOLD
              << std::left
              << std::setw(20) << "NOM"
              << std::setw(8)  << "PID"
              << std::setw(30) << "ENDPOINT ZMQ"
              << std::setw(12) << "SLAVE"
              << "ÉTAT"
              << RESET << "\n";
    std::cout << std::string(74, '-') << "\n";
    for (auto& a : agents) {
        std::string slave = a.slave_ip.empty() ? "local" : a.slave_ip;
        std::cout << std::left
                  << std::setw(20) << a.name
                  << std::setw(8)  << a.pid
                  << std::setw(30) << a.address
                  << std::setw(12) << slave
                  << state_color(a.state) << a.state << RESET
                  << "\n";
    }
}

void Manager::print_services(const std::vector<ServiceInfo>& services)
{
    if (services.empty()) {
        std::cout << "  (aucun service trouvé)\n";
        return;
    }
    std::cout << BOLD
              << std::left
              << std::setw(20) << "AGENT"
              << std::setw(16) << "TYPE"
              << std::setw(20) << "SERVICE"
              << std::setw(12) << "LANGAGE"
              << "ONTOLOGIE"
              << RESET << "\n";
    std::cout << std::string(78, '-') << "\n";
    for (auto& s : services) {
        std::cout << std::left
                  << std::setw(20) << s.agentName
                  << std::setw(16) << s.type
                  << std::setw(20) << s.serviceName
                  << std::setw(12) << s.language
                  << s.ontology;
        for (auto& [k, v] : s.properties) std::cout << "  " << k << "=" << v;
        std::cout << "\n";
    }
}

/* ------------------------------------------------------------------ */
/* Commandes                                                            */
/* ------------------------------------------------------------------ */

void Manager::cmd_help()
{
    std::cout << BOLD << "agentmanager - gestionnaire gAgent\n" << RESET
              << "\n"
              << BOLD << "Usage :\n" << RESET
              << "  agentmanager <commande> [arguments]\n"
              << "\n"
              << BOLD << "Commandes agents :\n" << RESET
              << "  list                   Affiche les agents enregistrés dans l'AMS\n"
              << "  watch  [ms]            Affichage live (rafraîchi toutes les <ms> ms, défaut : 1000)\n"
              << "  kill   <nom>           Supprime l'agent (SIG_AGENT_DELETE)\n"
              << "  suspend <nom>          Suspend l'agent (SIG_AGENT_SUSPEND)\n"
              << "  wake   <nom>           Réveille l'agent (SIG_AGENT_WAKE)\n"
              << "\n"
              << BOLD << "Commandes DF :\n" << RESET
              << "  df search <type>             Cherche les services par type\n"
              << "  df search <type> <ontologie> Cherche avec filtre ontologie\n"
              << "\n"
              << BOLD << "Exemples :\n" << RESET
              << "  agentmanager list\n"
              << "  agentmanager watch 500\n"
              << "  agentmanager kill alice\n"
              << "  agentmanager df search planning\n"
              << "  agentmanager df search planning logistics\n"
              << "\n"
              << BOLD << "Prérequis :\n" << RESET
              << "  agentplatform doit être lancé (sockets "
              << ams_socket_path() << ")\n";
}

void Manager::cmd_list()
{
    AMSClient ams;
    auto agents = ams.list();
    std::cout << BOLD << "[AMS] " << agents.size() << " agent(s)\n" << RESET;
    print_agents(agents);
}

void Manager::cmd_watch(int interval_ms)
{
    while (true) {
        // Effacer l'écran + curseur en haut
        std::cout << "\033[2J\033[H";

        // Horodatage
        auto now = std::chrono::system_clock::now();
        std::time_t t = std::chrono::system_clock::to_time_t(now);
        std::cout << BOLD << "gAgent - " << std::put_time(std::localtime(&t), "%H:%M:%S")
                  << "  (Ctrl+C pour quitter)" << RESET << "\n\n";

        AMSClient ams;
        auto agents = ams.list();
        std::cout << BOLD << "Agents (" << agents.size() << ")\n" << RESET;
        print_agents(agents);

        std::cout << "\n";

        DFClient df;
        auto services = df.search("");   // liste tous (type vide = joker côté serveur)
        if (!services.empty()) {
            std::cout << BOLD << "Services DF (" << services.size() << ")\n" << RESET;
            print_services(services);
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(interval_ms));
    }
}

// Pourquoi un signal n'est pas parti, en clair.
static void explain(const std::string& name, int pid, const std::string& reason)
{
    std::cerr << "[manager] " << name << " (pid " << pid << ") : ";
    if (reason == "pid-reused")
        std::cerr << "ce pid est maintenant celui d'un autre processus ; aucun signal envoyé,"
                     " agent retiré de l'AMS et du DF\n";
    else if (reason == "pid-unverified")
        std::cerr << "impossible de vérifier que ce pid est encore celui de l'agent (/proc"
                     " illisible ou date de démarrage inconnue) ; aucun signal envoyé,"
                     " agent retiré de l'AMS et du DF\n";
    else if (reason == "not-listening")
        std::cerr << "ce processus n'attend pas ce signal (ce n'est pas un agent gAgent) ;"
                     " aucun signal envoyé\n";
    else if (reason == "not-registered")
        std::cerr << "l'AMS ne connaît pas ce processus sur cette machine ; aucun signal envoyé\n";
    else if (reason == "ams-unreachable")
        std::cerr << "l'esclave ne joint pas l'AMS du master pour vérifier ce pid ;"
                     " aucun signal envoyé\n";
    else
        std::cerr << "signal non envoyé (" << reason << ")\n";
}

bool Manager::send_signal(const std::string& name, int sig)
{
    AMSClient ams;
    auto info = ams.lookup(name);
    if (!info) {
        std::cerr << "[manager] agent inconnu : " << name << "\n";
        return false;
    }
    if (info->pid <= 0) {
        std::cerr << "[manager] " << name << " : processus inconnu de l'AMS, aucun signal envoyé\n";
        return false;
    }

    // Agent d'une autre machine : son serveur de contrôle vérifie le pid et
    // envoie le signal.
    if (!fipa::isLocalAgent(*info)) {
        auto slaves = ams.listSlaves();
        int ctrl_port = 40015;
        for (auto& [ip, port] : slaves)
            if (ip == info->slave_ip) { ctrl_port = port; break; }

        std::string cmd_name;
        if      (sig == SIG_AGENT_DELETE)  cmd_name = "KILL";
        else if (sig == SIG_AGENT_SUSPEND) cmd_name = "SUSPEND";
        else if (sig == SIG_AGENT_WAKE)    cmd_name = "WAKE";
        else { std::cerr << "[manager] signal inconnu\n"; return false; }

        const std::string reply = fipa::slaveControl(info->slave_ip, ctrl_port, info->pid, cmd_name);
        if (reply.empty()) {
            std::cerr << "[manager] impossible de joindre le serveur de contrôle "
                      << info->slave_ip << ":" << ctrl_port << "\n";
            return false;
        }
        if (reply.compare(0, 2, "OK") == 0) return true;
        // "ERROR <raison>" ; "ERROR" seul : serveur d'une version précédente.
        std::istringstream words(reply);
        std::string status, reason;
        words >> status >> reason;
        explain(name, info->pid, reason.empty() ? "refusé par le serveur de contrôle" : reason);
        return false;
    }

    // Agent de cette machine : le signal ne part que si /proc confirme que
    // le pid est encore celui du processus inscrit.
    const fipa::SignalOutcome out = fipa::sendAgentSignal(*info, sig);
    if (out.sent) return true;
    if (out.withheld()) {
        fipa::withdrawAgent(name, out.target);
        explain(name, info->pid, fipa::toString(out.target));
    } else if (out.target == fipa::SignalTarget::NotListening) {
        explain(name, info->pid, fipa::toString(out.target));
    } else {
        perror("[manager] sigqueue");
    }
    return false;
}

bool Manager::cmd_kill(const std::string& name)
{
    if (!send_signal(name, SIG_AGENT_DELETE)) return false;
    std::cout << "[manager] SIG_AGENT_DELETE -> " << name << "\n";
    return true;
}

bool Manager::cmd_suspend(const std::string& name)
{
    if (!send_signal(name, SIG_AGENT_SUSPEND)) return false;
    AMSClient ams;
    ams.setState(name, "suspended");
    std::cout << "[manager] SIG_AGENT_SUSPEND -> " << name << "\n";
    return true;
}

bool Manager::cmd_wake(const std::string& name)
{
    if (!send_signal(name, SIG_AGENT_WAKE)) return false;
    AMSClient ams;
    ams.setState(name, "active");
    std::cout << "[manager] SIG_AGENT_WAKE -> " << name << "\n";
    return true;
}

void Manager::cmd_df_search(const std::string& type,
                              const std::string& ontology)
{
    DFClient df;
    std::vector<ServiceInfo> services;
    if (ontology.empty())
        services = df.search(type);
    else
        services = df.search(type, ontology);

    std::cout << BOLD << "[DF] " << services.size()
              << " service(s) pour type=\"" << type << "\"";
    if (!ontology.empty()) std::cout << " ontologie=\"" << ontology << "\"";
    std::cout << "\n" << RESET;
    print_services(services);
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                             */
/* ------------------------------------------------------------------ */

int Manager::run(int argc, char* argv[])
{
    // argv[0] = binaire, argv[1] = sous-commande
    if (argc < 2) {
        cmd_help();
        return 0;
    }

    std::string cmd = argv[1];

    if (cmd == "help" || cmd == "--help" || cmd == "-h") {
        cmd_help();

    } else if (cmd == "list") {
        cmd_list();

    } else if (cmd == "watch") {
        int ms = 1000;
        if (argc >= 3) {
            try { ms = std::stoi(argv[2]); }
            catch (...) { std::cerr << "intervalle invalide\n"; return 1; }
        }
        cmd_watch(ms);

    } else if (cmd == "kill") {
        if (argc < 3) { std::cerr << "usage : agentmanager kill <nom>\n"; return 1; }
        return cmd_kill(argv[2]) ? 0 : 1;

    } else if (cmd == "suspend") {
        if (argc < 3) { std::cerr << "usage : agentmanager suspend <nom>\n"; return 1; }
        return cmd_suspend(argv[2]) ? 0 : 1;

    } else if (cmd == "wake") {
        if (argc < 3) { std::cerr << "usage : agentmanager wake <nom>\n"; return 1; }
        return cmd_wake(argv[2]) ? 0 : 1;

    } else if (cmd == "df") {
        if (argc < 4 || std::string(argv[2]) != "search") {
            std::cerr << "usage : agentmanager df search <type> [ontologie]\n";
            return 1;
        }
        std::string type = argv[3];
        std::string ont  = (argc >= 5) ? argv[4] : "";
        cmd_df_search(type, ont);

    } else {
        std::cerr << "Commande inconnue : " << cmd
                  << "\nLancez 'agentmanager help' pour la liste des commandes.\n";
        return 1;
    }

    return 0;
}

} // namespace platform
} // namespace gagent
