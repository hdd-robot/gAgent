/*
 * FipaAclDriver.cpp
 */

#include "FipaAclDriver.hpp"

namespace gagent {

std::optional<ACLMessage> FipaAclDriver::parse(const std::string& input)
{
    result      = ACLMessage{};
    parseError  = "";
    loc         = FipaAclParser::location_type{};
    depth       = 0;

    if (!fipa_acl_parse_string(input, *this)) {
        return std::nullopt;
    }
    return result;
}

std::string FipaAclDriver::quote(const std::string& s)
{
    std::string out;
    out.reserve(s.size() + 2);
    out += '"';
    for (char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n";  break;
            case '\t': out += "\\t";  break;
            default:   out += c;      break;
        }
    }
    out += '"';
    return out;
}

std::optional<FipaAclDriver::DateTime> FipaAclDriver::parseDateTime(const std::string& input)
{
    parseError = "";
    loc        = FipaAclParser::location_type{};
    if (!fipa_acl_scan_datetime(input, *this)) return std::nullopt;
    return date;
}

} // namespace gagent
