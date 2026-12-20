/*
 * socket_utils.hpp - utilitaires bas niveau pour les sockets AMS/DF
 */

#ifndef GAGENT_PLATFORM_SOCKET_UTILS_HPP_
#define GAGENT_PLATFORM_SOCKET_UTILS_HPP_

#include <string>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/time.h>
#include <cstddef>
#include <unistd.h>
#include <cstring>
#include <cerrno>
#include <iostream>

namespace gagent {
namespace platform {

/* Longueur maximale d'une ligne du protocole texte AMS/DF. */
constexpr std::size_t MAX_LINE = 1024 * 1024;

/* Lit une ligne jusqu'à '\n' en minimisant les appels système.
 * Utilise MSG_PEEK pour repérer le '\n' puis un seul read().
 * Une ligne de plus de max_len octets est abandonnée : chaîne vide. */
inline std::string readline_fd(int fd, std::size_t max_len = MAX_LINE)
{
    std::string line;
    char buf[4096];

    while (true) {
        ssize_t n = ::recv(fd, buf, sizeof(buf), MSG_PEEK);
        if (n <= 0) break;

        char* nl = static_cast<char*>(memchr(buf, '\n', static_cast<size_t>(n)));
        size_t to_read = nl ? static_cast<size_t>(nl - buf + 1)
                            : static_cast<size_t>(n);

        ssize_t r = ::read(fd, buf, to_read);
        if (r <= 0) break;

        if (line.size() + static_cast<size_t>(r) > max_len + 1) return "";

        if (nl) {
            line.append(buf, static_cast<size_t>(r) - 1);  // sans '\n'
            break;
        }
        line.append(buf, static_cast<size_t>(r));
    }
    return line;
}

/* Délai de lecture sur fd ; 0 : attendre sans limite. Un client qui se
 * connecte sans rien envoyer ne garde pas un thread du serveur pour toujours. */
inline void set_read_timeout(int fd, int ms)
{
    struct timeval tv{};
    tv.tv_sec  = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
}

/* Lit la commande d'un client du serveur : cinq secondes au plus, une ligne
 * de 256 Kio au plus. La suite de l'échange (un abonnement) n'a pas de délai. */
inline std::string read_command(int fd)
{
    set_read_timeout(fd, 5000);
    std::string line = readline_fd(fd, 256 * 1024);
    set_read_timeout(fd, 0);
    return line;
}

/* Adresse d'écoute ou d'origine d'un socket TCP : <ip>, ou toutes les
 * interfaces si <ip> est vide. Faux si <ip> n'est pas une adresse IPv4. */
inline bool set_ipv4(struct sockaddr_in& addr, const std::string& ip)
{
    if (ip.empty()) { addr.sin_addr.s_addr = htonl(INADDR_ANY); return true; }
    return ::inet_pton(AF_INET, ip.c_str(), &addr.sin_addr) == 1;
}

/* Vrai si <ip> est une adresse IPv4 de cette machine : un socket peut s'y lier. */
inline bool is_local_ipv4(const std::string& ip)
{
    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    if (ip.empty() || !set_ipv4(addr, ip)) return false;
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return false;
    const bool ok = ::bind(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) == 0;
    ::close(fd);
    return ok;
}

/* Lie <fd> à <addr>. Si l'adresse <ip> demandée n'est pas une adresse de
 * cette machine (derrière un NAT, dans un conteneur), le serveur écoute sur
 * toutes les interfaces, avec un avertissement, plutôt que de ne pas écouter. */
inline bool bind_or_any(int fd, struct sockaddr_in& addr, const std::string& ip, const char* who)
{
    if (::bind(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) == 0) return true;
    if (ip.empty() || errno != EADDRNOTAVAIL) return false;
    std::cerr << who << " ATTENTION : " << ip << " n'est pas une adresse de cette machine ;"
              << " écoute sur toutes les interfaces, port " << ntohs(addr.sin_port) << "\n";
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    return ::bind(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) == 0;
}

/* Écrit <size> octets sur le fd : reprend après une écriture partielle ou
 * une interruption (EINTR). Faux si tout n'a pas pu être écrit (connexion
 * fermée par l'autre côté, délai d'envoi dépassé...). */
inline bool write_all(int fd, const char* data, std::size_t size)
{
    while (size > 0) {
        const ssize_t n = ::write(fd, data, size);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        data += n;
        size -= static_cast<std::size_t>(n);
    }
    return true;
}

/* Écrit une chaîne sur le fd ; faux si elle n'a pas pu être écrite en entier. */
inline bool write_str(int fd, const std::string& s)
{
    return write_all(fd, s.data(), s.size());
}

} // namespace platform
} // namespace gagent

#endif
