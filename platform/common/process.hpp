/*
 * process.hpp - Vivacité d'un processus local
 */

#ifndef GAGENT_PLATFORM_PROCESS_HPP_
#define GAGENT_PLATFORM_PROCESS_HPP_

#include <cerrno>
#include <cstdlib>
#include <fstream>
#include <signal.h>
#include <sstream>
#include <string>

namespace gagent {
namespace platform {

struct ProcessInfo {
    unsigned long long start = 0;      // date de démarrage ; 0 : inconnue
    bool               zombie = false; // terminé, pas encore récupéré par son parent
};

/* Lit un fichier de la forme de /proc/<pid>/stat ; champs par défaut s'il
 * est illisible. */
inline ProcessInfo read_process_stat(const std::string& stat_path)
{
    ProcessInfo info;
    std::ifstream f(stat_path);
    std::string stat;
    if (!f || !std::getline(f, stat)) return info;
    const auto rp = stat.rfind(')');   // le nom peut contenir des espaces
    if (rp == std::string::npos || rp + 2 > stat.size()) return info;
    std::istringstream ss(stat.substr(rp + 2));
    std::string field, state;
    long threads = 0;
    for (int i = 3; i <= 22 && ss >> field; ++i) {
        if (i == 3)  state = field;
        if (i == 20) threads = std::strtol(field.c_str(), nullptr, 10);
        if (i == 22) info.start = std::strtoull(field.c_str(), nullptr, 10);
    }
    // 'Z' avec d'autres threads : seul le thread principal est fini.
    info.zombie = state == "Z" && threads <= 1;
    return info;
}

/* Lit /proc/<pid>/stat ; champs par défaut si le processus n'existe pas ou si
 * /proc est illisible. */
inline ProcessInfo read_process(int pid)
{
    return read_process_stat("/proc/" + std::to_string(pid) + "/stat");
}

/* Vrai si le processus local <pid>, démarré à <start> (0 : inconnu), n'existe
 * plus, est un zombie, ou si son pid a été repris par un autre processus. Un
 * pid inconnu (<= 0) n'est jamais déclaré mort. */
inline bool process_dead(int pid, unsigned long long start)
{
    if (pid <= 0) return false;
    if (::kill(pid, 0) < 0 && errno == ESRCH) return true;
    const ProcessInfo now = read_process(pid);
    return now.zombie || (start != 0 && now.start != 0 && now.start != start);
}

} // namespace platform
} // namespace gagent

#endif
