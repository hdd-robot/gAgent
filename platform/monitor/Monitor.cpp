#include "Monitor.hpp"
#include <gagent/utils/udp_client_server.hpp>
#include <iostream>
#include <iomanip>
#include <cstdio>
#include <vector>

namespace gagent {
namespace platform {

// Un datagramme UDP entier, et son zéro final.
static constexpr int BUFLEN = 65536;

Monitor::Monitor(const std::string& ip, int port)
    : ip_(ip), port_(port) {}

void Monitor::run()
{
    std::cout << "[Monitor] écoute sur " << ip_ << ":" << port_ << "\n";
    udp_client_server::udp_server server(ip_, port_);

    std::vector<char> buffer(BUFLEN);
    char* msg = buffer.data();
    int  num = 0;
    while (true) {
        int n = server.recv(msg, BUFLEN - 1);
        msg[n > 0 ? n : 0] = '\0';
        std::printf("%08d : %s\n", ++num, msg);
        std::fflush(stdout);
    }
}

} // namespace platform
} // namespace gagent
