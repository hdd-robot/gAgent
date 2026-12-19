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

    if (!fipa_acl_parse_string(input, *this)) {
        return std::nullopt;
    }
    return result;
}

std::optional<FipaAclDriver::DateTime> FipaAclDriver::parseDateTime(const std::string& input)
{
    parseError = "";
    loc        = FipaAclParser::location_type{};
    if (!fipa_acl_scan_datetime(input, *this)) return std::nullopt;
    return date;
}

} // namespace gagent
