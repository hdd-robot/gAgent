/*
 * SLDriver.hpp
 *
 * Relie le lexeur Flex (fipa_sl.l) et l'analyseur Bison (fipa_sl.y) de
 * FIPA-SL : texte lu, position, parenthèses ouvertes, résultat et erreur.
 * Un pilote par lecture, sans état global : deux lectures peuvent se faire
 * en même temps dans deux threads.
 * En-tête privé - ne pas inclure depuis include/gagent/
 */

#ifndef GAGENT_SL_DRIVER_HPP_
#define GAGENT_SL_DRIVER_HPP_

#include <gagent/content/SL.hpp>

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "fipa_sl_parser.hpp"

namespace gagent {
namespace sl {

class SLDriver {
public:
    using Location = SLParser::location_type;
    using Symbol   = SLParser::symbol_type;
    using Kind     = SLParser::symbol_kind_type;

    SLDriver(const std::string& text, const Limits& limits) : text_(text), limits_(limits) {}

    /** Lit le texte : vrai s'il est accepté (result), faux sinon (error). Défini dans fipa_sl.l. */
    bool parse();

    std::vector<Node>    result;
    std::optional<Error> error;

    // -- Pour le lexeur ---------------------------------------------------------

    /** Le lexème de <length> octets qui commence à la position courante. */
    Symbol token(SLParser::token_kind_type type, std::string value, std::size_t length);
    Symbol end();
    /** Passe <length> octets : espaces et fins de ligne. */
    void skip(std::size_t length) { advance(length); }
    /** Erreur de lexique à la position courante. */
    [[noreturn]] void lexical(const std::string& message);
    /** Octets qui restent après les <length> du lexème en cours. */
    std::size_t remaining(std::size_t length) const { return text_.size() - offset_ - length; }
    /** <count> octets du texte, <skip> octets après la position courante. */
    std::string bytes(std::size_t skip, std::size_t count) const { return text_.substr(offset_ + skip, count); }

    // -- Pour l'analyseur -------------------------------------------------------

    /** Garde la première erreur. */
    void fail(const std::string& code, const std::string& message, const Location& where);

    /** Un lexème déjà lu. */
    struct Seen {
        Kind             kind = SLParser::symbol_kind::S_YYEMPTY;
        std::string_view raw;        ///< tel qu'écrit
        Location         where;
    };
    /** Une parenthèse ouverte. */
    struct Frame {
        Kind             head = SLParser::symbol_kind::S_YYEMPTY;   ///< premier lexème
        std::string_view head_raw;
        std::size_t      items = 0;        ///< éléments lus, la tête comprise
        bool             named = false;    ///< un paramètre :nom a été lu
    };

    Seen last;       ///< dernier lexème lu : celui que l'analyseur regarde
    Seen previous;   ///< celui d'avant
    /** Parenthèses ouvertes avant `last`. Leur nombre est la profondeur. */
    std::vector<Frame> frames;

private:
    const std::string& text_;
    const Limits&      limits_;
    std::size_t        offset_ = 0;
    int                line_ = 1, column_ = 1;

    void advance(std::size_t length);
    void commit();
};

} // namespace sl
} // namespace gagent

#endif /* GAGENT_SL_DRIVER_HPP_ */
