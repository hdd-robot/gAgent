#include "PlatformSocket.hpp"
#include <gagent/platform/PlatformConfig.hpp>

#include <arpa/inet.h>
#include <cstring>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace gagent {
namespace platform {

int open_platform_socket(PlatformService service)
{
    auto& cfg = PlatformConfig::instance();

    if (cfg.isCluster() && !cfg.masterIP().empty()) {
        int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd < 0) return -1;

        struct sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port   = htons(static_cast<uint16_t>(
            cfg.masterPort() + (service == PlatformService::DF ? 1 : 0)));
        struct timeval tv { cfg.socketTimeout(), 0 };
        ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        if (::inet_pton(AF_INET, cfg.masterIP().c_str(), &addr.sin_addr) <= 0 ||
            ::connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0) {
            ::close(fd);
            return -1;
        }
        return fd;
    }

    int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    struct sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    const std::string path = service == PlatformService::DF
                           ? PlatformConfig::df_socket_path()
                           : PlatformConfig::ams_socket_path();
    std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);
    if (::connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

} // namespace platform
} // namespace gagent
