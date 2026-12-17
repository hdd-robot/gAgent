/*
 * PlatformSocket.hpp - Connexion à l'AMS ou au DF (interne à la bibliothèque)
 */

#ifndef GAGENT_SRC_PLATFORM_SOCKET_HPP_
#define GAGENT_SRC_PLATFORM_SOCKET_HPP_

namespace gagent {
namespace platform {

enum class PlatformService { AMS, DF };

/* Socket Unix en local, TCP vers le master sur un esclave (port du DF : celui
 * de l'AMS + 1). Retourne le descripteur ouvert, ou -1. */
int open_platform_socket(PlatformService service);

} // namespace platform
} // namespace gagent

#endif
