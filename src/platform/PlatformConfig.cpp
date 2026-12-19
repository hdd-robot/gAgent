#include <gagent/platform/PlatformConfig.hpp>

#include <gagent/utils/Logger.hpp>

#include <cerrno>
#include <cstdlib>
#include <fstream>
#include <iostream>

namespace gagent {
namespace platform {

std::string instance_name()
{
    const char* v = std::getenv("GAGENT_INSTANCE");
    if (!v) return "";
    std::string s(v);
    if (s.size() > 64) s.resize(64);
    for (char& c : s) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
               || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) c = '_';
    }
    return s;
}

std::string instance_path(const std::string& base)
{
    std::string inst = instance_name();
    return inst.empty() ? "/tmp/gagent_" + base
                        : "/tmp/gagent_" + inst + "_" + base;
}

std::string PlatformConfig::ams_socket_path() { return instance_path("ams.sock"); }
std::string PlatformConfig::df_socket_path()  { return instance_path("df.sock");  }
std::string PlatformConfig::env_socket_path() { return instance_path("env.sock"); }

std::string PlatformConfig::config_path()
{
    std::string inst = instance_name();
    return inst.empty() ? "/tmp/gagent.cfg" : "/tmp/gagent_" + inst + ".cfg";
}

PlatformConfig& PlatformConfig::instance()
{
    static PlatformConfig inst;
    return inst;
}

PlatformConfig::PlatformConfig()
{
    load(config_path());
}

PlatformConfig PlatformConfig::fromFile(const std::string& path)
{
    PlatformConfig c{Empty{}};
    c.load(path);
    return c;
}

void PlatformConfig::load(const std::string& path)
{
    std::ifstream f(path);
    if (!f) return;

    std::string line;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#') continue;
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key   = line.substr(0, eq);
        std::string value = line.substr(eq + 1);

        if      (key == "master_ip")      master_ip_      = value;
        else if (key == "master_port")    master_port_    = std::stoi(value);
        else if (key == "slave_ip")       slave_ip_       = value;
        else if (key == "control_port")   control_port_   = std::stoi(value);
        else if (key == "base_port")      base_port_      = std::stoi(value);
        else if (key == "socket_timeout") socket_timeout_ = std::stoi(value);
        else if (key == "unclaimed_limit") {
            // Un entier strictement positif, rien d'autre ; sinon la valeur reste.
            char* end = nullptr;
            errno = 0;
            const long long n = std::strtoll(value.c_str(), &end, 10);
            while (end && (*end == ' ' || *end == '\t' || *end == '\r')) ++end;
            if (value.empty() || !end || *end != '\0' || errno != 0 || n <= 0)
                LOG_JSON("config_invalid", {"file", path}, {"key", key}, {"value", value},
                         {"kept", std::to_string(unclaimed_limit_)});
            else
                unclaimed_limit_ = static_cast<std::size_t>(n);
        }
    }
}

} // namespace platform
} // namespace gagent
