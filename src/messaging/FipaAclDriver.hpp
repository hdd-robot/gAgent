/*
 * FipaAclDriver.hpp
 *
 * Orchestre le lexer Flex et le parser Bison pour FIPA ACL.
 * Header privé - ne pas inclure depuis include/gagent/
 */

#ifndef FIPA_ACL_DRIVER_HPP_
#define FIPA_ACL_DRIVER_HPP_

#include <string>
#include <optional>
#include <gagent/messaging/ACLMessage.hpp>

// Forward-déclaration du type location généré par Bison
namespace gagent {
    class FipaAclParser;
}
#include "fipa_acl_parser.hpp"

// Déclaration de la fonction helper définie dans fipa_acl.l (compilé en C++)
bool fipa_acl_parse_string(const std::string& input, gagent::FipaAclDriver& driver);
// Vrai si `input` est une date FIPA, et rien d'autre : ses champs sont dans driver.date
bool fipa_acl_scan_datetime(const std::string& input, gagent::FipaAclDriver& driver);

namespace gagent {

class FipaAclDriver {
public:
    // Résultat du parsing
    ACLMessage result;

    // Message d'erreur éventuel
    std::string parseError;

    // Champs de la dernière date FIPA lue par le lexer (SC00070)
    struct DateTime {
        char sign = 0;   // '+' ou '-' : date relative ; 0 : absolue
        int  year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0, millisecond = 0;
        char type = 0;   // lettre finale ('Z' : UTC) ; 0 : absente
    };
    DateTime date;

    // Position courante (mise à jour par le lexer)
    FipaAclParser::location_type loc;

    // Parenthèses ouvertes à l'endroit lu, et le plus qu'un message en imbrique
    int depth = 0;
    static constexpr int MAX_DEPTH = 512;

    // `s` entre guillemets, caractères spéciaux protégés : il se relit tel quel
    static std::string quote(const std::string& s);

    // Point d'entrée public
    std::optional<ACLMessage> parse(const std::string& input);

    // Lit une date FIPA seule ; nullopt si `input` n'en est pas une
    std::optional<DateTime> parseDateTime(const std::string& input);
};

} // namespace gagent

#endif /* FIPA_ACL_DRIVER_HPP_ */
