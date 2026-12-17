/*
 * properties.hpp - Propriétés d'un service dans le protocole texte du DF
 *
 * Un seul mot sur la ligne : cle=valeur&cle=valeur, octets spéciaux en %XX ;
 * "-" si aucune propriété.
 */

#ifndef GAGENT_PLATFORM_PROPERTIES_HPP_
#define GAGENT_PLATFORM_PROPERTIES_HPP_

#include <cctype>
#include <cstddef>
#include <map>
#include <string>

namespace gagent {
namespace platform {

using Properties = std::map<std::string, std::string>;

inline std::string escape_property(const std::string& s)
{
    static const char hex[] = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if ((c < 128 && std::isalnum(c)) || c == '_' || c == '.' || c == '~') out += char(c);
        else { out += '%'; out += hex[c >> 4]; out += hex[c & 15]; }
    }
    return out;
}

inline std::string unescape_property(const std::string& s)
{
    auto digit = [](char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        return -1;
    };
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size() && digit(s[i + 1]) >= 0 && digit(s[i + 2]) >= 0) {
            out += char(digit(s[i + 1]) * 16 + digit(s[i + 2]));
            i += 2;
        } else {
            out += s[i];
        }
    }
    return out;
}

inline std::string encode_properties(const Properties& p)
{
    std::string out;
    for (const auto& [k, v] : p) {
        if (!out.empty()) out += '&';
        out += escape_property(k) + '=' + escape_property(v);
    }
    return out.empty() ? "-" : out;
}

inline Properties decode_properties(const std::string& s)
{
    Properties p;
    if (s == "-") return p;
    for (std::size_t b = 0; b < s.size(); ) {
        std::size_t e = s.find('&', b);
        if (e == std::string::npos) e = s.size();
        const std::string item = s.substr(b, e - b);
        const std::size_t eq = item.find('=');
        if (eq != std::string::npos)
            p[unescape_property(item.substr(0, eq))] = unescape_property(item.substr(eq + 1));
        b = e + 1;
    }
    return p;
}

} // namespace platform
} // namespace gagent

#endif
