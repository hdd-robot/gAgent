%{
/*
 * fipa_sl.l - Lexèmes de FIPA-SL (FIPA SC00008I)
 *
 * Lexeur réentrant : son état est dans yyscanner, créé pour chaque lecture.
 * Positions, parenthèses ouvertes et erreurs sont tenues par SLDriver.
 */
#include "SLDriver.hpp"
#include "fipa_sl_parser.hpp"

#include <climits>
#include <string>

/* %option prefix renomme aussi yylex ; notre yylex vit dans le namespace
 * gagent::sl (YY_DECL ci-dessous) et c'est sous ce nom que l'analyseur l'appelle. */
#undef yylex

namespace gagent {
namespace sl {
    SLParser::symbol_type yylex(SLDriver& driver, void* yyscanner);
}
}

#define YY_DECL \
    gagent::sl::SLParser::symbol_type \
    gagent::sl::yylex(gagent::sl::SLDriver& driver, void* yyscanner)

using tok = gagent::sl::SLParser::token;

/* Un lexème dont la valeur est son texte. */
#define SL_TOKEN(type) return driver.token(tok::type, std::string(yytext, yyleng), yyleng)
%}

%option noyywrap nounput batch never-interactive
%option reentrant
/* Symboles préfixés (fipa_sl_lex_init, fipa_sl__scan_bytes...) : pas de
 * conflit avec un autre lexeur Flex lié dans le même programme. */
%option prefix="fipa_sl_"

/* Tout octet qui n'est ni un espace, ni un caractère de contrôle, ni une
 * parenthèse : la suite d'un mot, d'un nombre, d'une variable. */
BODY    [^\x00-\x20()]
/* Word = [~ "\0x00"-"\0x20", "(", ")", "#", "0"-"9", ":", "-", "?"] BODY*.
 * Le guillemet ouvre une chaîne. */
WSTART  [^\x00-\x20()#0-9:\-?"]
DIGIT   [0-9]
HEX     [0-9a-fA-F]
SIGN    [+-]
EXP     [eE][+-]?[0-9]+

%%

[ \t\r\n]+      { driver.skip(yyleng); }

"("             { SL_TOKEN(LPAREN); }
")"             { SL_TOKEN(RPAREN); }

    /* StringLiteral = "\"" ( [~ "\""] | "\\\"" )* "\"".
     * Seul \" est un échappement : un \ suivi d'autre chose est gardé. */
\"([^"\\]|\\+[^\\])*\" {
    std::string value;
    value.reserve(yyleng);
    for (int i = 1; i < yyleng - 1; ++i) {
        if (yytext[i] == '\\' && yytext[i + 1] == '"' && i + 1 < yyleng - 1) ++i;
        value += yytext[i];
    }
    return driver.token(tok::STRING, std::move(value), yyleng);
}
\"              { driver.lexical("chaîne non terminée"); }

    /* ByteLengthEncodedString = "#" DecimalLiteral+ "\"" <octets>. */
#{DIGIT}+\" {
    const std::size_t rest = driver.remaining(yyleng);
    std::size_t n = 0;
    for (int i = 1; i < yyleng - 1; ++i) {
        n = n * 10 + static_cast<std::size_t>(yytext[i] - '0');
        if (n > rest) driver.lexical("chaîne à longueur : plus longue que le contenu");
    }
    std::string value = driver.bytes(yyleng, n);
    const std::size_t length = static_cast<std::size_t>(yyleng) + n;
    for (std::size_t i = 0; i < n; ++i) yyinput(yyscanner);
    return driver.token(tok::STRING, std::move(value), length);
}
#               { driver.lexical("chaîne à longueur mal formée : #n\"octets attendu"); }

\?{BODY}+       { return driver.token(tok::VARIABLE, std::string(yytext + 1, yyleng - 1), yyleng); }
\?              { driver.lexical("nom de variable attendu après ?"); }
:{BODY}+        { return driver.token(tok::PARAMETER, std::string(yytext + 1, yyleng - 1), yyleng); }
:               { driver.lexical("nom de paramètre attendu après :"); }

    /* Integer = Sign? DecimalLiteral+ | Sign? "0" ["x","X"] HexLiteral+. */
{SIGN}?{DIGIT}+                 { SL_TOKEN(INTEGER); }
{SIGN}?0[xX]{HEX}+              { SL_TOKEN(INTEGER); }
    /* Float = Sign? FloatMantissa FloatExponent? | Sign? DecimalLiteral+ FloatExponent. */
{SIGN}?({DIGIT}+\.{DIGIT}*|\.{DIGIT}+){EXP}?    { SL_TOKEN(FLOAT); }
{SIGN}?{DIGIT}+{EXP}            { SL_TOKEN(FLOAT); }
    /* DateTime = Sign? Year Month Day "T" Hour Minute Second MilliSecond TypeDesignator?. */
{SIGN}?{DIGIT}{8}T{DIGIT}{9}[a-zA-Z]?           { SL_TOKEN(DATETIME); }
    /* Ce qui commence comme un nombre en est un. */
{SIGN}?\.?{DIGIT}{BODY}*        { driver.lexical("nombre ou date mal formé : " + std::string(yytext, yyleng)); }

"-"             { SL_TOKEN(MINUS); }
-{BODY}+        { driver.lexical("un mot ne commence pas par - : " + std::string(yytext, yyleng)); }

"action"        { SL_TOKEN(KW_ACTION); }
";"             { SL_TOKEN(KW_SEMI); }
"|"             { SL_TOKEN(KW_BAR); }
"done"          { SL_TOKEN(KW_DONE); }
"feasible"      { SL_TOKEN(KW_FEASIBLE); }
"result"        { SL_TOKEN(KW_RESULT); }
"="             { SL_TOKEN(KW_EQUALS); }
"not"           { SL_TOKEN(KW_NOT); }
"and"           { SL_TOKEN(KW_AND); }
"or"            { SL_TOKEN(KW_OR); }
"implies"       { SL_TOKEN(KW_IMPLIES); }
"equiv"         { SL_TOKEN(KW_EQUIV); }
"forall"        { SL_TOKEN(KW_FORALL); }
"exists"        { SL_TOKEN(KW_EXISTS); }
"B"             { SL_TOKEN(KW_B); }
"U"             { SL_TOKEN(KW_U); }
"I"             { SL_TOKEN(KW_I); }
"PG"            { SL_TOKEN(KW_PG); }
"iota"          { SL_TOKEN(KW_IOTA); }
"all"           { SL_TOKEN(KW_ALL); }
"any"           { SL_TOKEN(KW_ANY); }
"set"           { SL_TOKEN(KW_SET); }
"sequence"      { SL_TOKEN(KW_SEQUENCE); }
"true"          { SL_TOKEN(KW_TRUE); }
"false"         { SL_TOKEN(KW_FALSE); }

{WSTART}{BODY}* { SL_TOKEN(WORD); }

.|\n            { driver.lexical("caractère de contrôle hors d'une chaîne"); }

<<EOF>>         { return driver.end(); }

%%

namespace gagent {
namespace sl {

void SLDriver::advance(std::size_t length)
{
    for (std::size_t i = 0; i < length; ++i) {
        if (text_[offset_ + i] == '\n') { ++line_; column_ = 1; }
        else ++column_;
    }
    offset_ += length;
}

/* L'effet du dernier lexème sur les parenthèses ouvertes. Il est appliqué
 * quand l'analyseur demande le lexème suivant, donc après avoir accepté
 * celui-ci : une parenthèse mal placée reste une erreur de syntaxe, même
 * quand elle dépasse aussi la profondeur permise. */
void SLDriver::commit()
{
    using S = SLParser::symbol_kind;
    if (last.kind == S::S_YYEMPTY) return;
    if (last.kind == S::S_LPAREN) {
        if (frames.size() >= limits_.max_depth) {
            const std::string message = "plus de " + std::to_string(limits_.max_depth) + " parenthèses imbriquées";
            fail("too-deep", message, last.where);
            throw SLParser::syntax_error(last.where, message);
        }
        frames.emplace_back();
        return;
    }
    if (last.kind == S::S_RPAREN) {
        if (!frames.empty()) frames.pop_back();
        if (!frames.empty()) ++frames.back().items;
        return;
    }
    if (frames.empty()) return;
    Frame& frame = frames.back();
    if (frame.items == 0) {
        frame.head = last.kind;
        frame.head_raw = last.raw;
    }
    if (last.kind == S::S_PARAMETER) frame.named = true;
    ++frame.items;
}

SLDriver::Symbol SLDriver::token(SLParser::token_kind_type type, std::string value, std::size_t length)
{
    commit();
    Location where;
    where.begin.line = line_;
    where.begin.column = column_;
    const std::string_view raw(text_.data() + offset_, length);
    advance(length);
    where.end.line = line_;
    where.end.column = column_;
    Symbol symbol(type, std::move(value), where);
    previous = last;
    last.kind = symbol.kind();
    last.raw = raw;
    last.where = where;
    return symbol;
}

SLDriver::Symbol SLDriver::end()
{
    commit();
    Location where;
    where.begin.line = where.end.line = line_;
    where.begin.column = where.end.column = column_;
    previous = last;
    last.kind = SLParser::symbol_kind::S_YYEOF;
    last.raw = std::string_view();
    last.where = where;
    return Symbol(SLParser::token::END, where);
}

void SLDriver::lexical(const std::string& message)
{
    commit();
    Location where;
    where.begin.line = where.end.line = line_;
    where.begin.column = where.end.column = column_;
    fail("syntax", message, where);
    throw SLParser::syntax_error(where, message);
}

void SLDriver::fail(const std::string& code, const std::string& message, const Location& where)
{
    if (error) return;
    Error e;
    e.code = code;
    e.message = message;
    e.line = where.begin.line;
    e.column = where.begin.column;
    error = e;
}

bool SLDriver::parse()
{
    result.clear();
    error.reset();
    if (text_.size() > static_cast<std::size_t>(INT_MAX) - 2) {
        fail("too-large", "contenu trop long pour être lu", Location());
        return false;
    }
    yyscan_t scanner = nullptr;
    if (yylex_init(&scanner) != 0) {
        fail("syntax", "lecture impossible : mémoire insuffisante", Location());
        return false;
    }
    // Libère le lexeur quoi qu'il arrive.
    struct Scanner {
        yyscan_t handle;
        ~Scanner() { yylex_destroy(handle); }
    } guard{scanner};
    yy_scan_bytes(text_.data(), static_cast<int>(text_.size()), scanner);
    SLParser parser(*this, scanner);
    const bool ok = parser.parse() == 0 && !error;
    if (!ok) {
        result.clear();
        if (!error) fail("syntax", "contenu mal formé", last.where);
    }
    return ok;
}

} // namespace sl
} // namespace gagent
