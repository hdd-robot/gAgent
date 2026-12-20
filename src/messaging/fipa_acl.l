%{
#include "FipaAclDriver.hpp"
#include "fipa_acl_parser.hpp"

/* %option prefix renomme aussi yylex ; notre yylex vit dans le namespace
 * gagent (YY_DECL ci-dessous) et c'est sous ce nom que le parseur l'appelle. */
#undef yylex

/* Declaration dans le namespace pour que la definition qualifiee soit valide en C++ */
namespace gagent {
    FipaAclParser::symbol_type yylex(FipaAclDriver& driver, void* yyscanner);
}

#define YY_DECL \
    gagent::FipaAclParser::symbol_type \
    gagent::yylex(gagent::FipaAclDriver& driver, void* yyscanner)

using tok = gagent::FipaAclParser;

#define YY_USER_ACTION driver.loc.columns(yyleng);

/* Nombre écrit sur les n chiffres qui commencent à p. */
static int fipa_acl_digits(const char* p, int n)
{
    int v = 0;
    for (int i = 0; i < n; ++i) v = v * 10 + (p[i] - '0');
    return v;
}
%}

%option noyywrap nounput noinput batch
/* Lexeur réentrant : son état est dans yyscanner, créé pour chaque lecture.
 * Plusieurs threads lisent en même temps. */
%option reentrant
/* Symboles globaux préfixés (fipa_acl_lex_init, fipa_acl__scan_string...) au
 * lieu de yylex_init, yy_scan_string... : pas de conflit avec un autre lexeur Flex lié
 * dans le même programme (par exemple celui de S-Planner). */
%option prefix="fipa_acl_"

%%

[ \t\r]+        { driver.loc.step(); }
"\n"+           { driver.loc.lines(yyleng); driver.loc.step(); }

"("             {
    /* Profondeur bornée : le temps de lecture reste proportionnel à la taille. */
    if (++driver.depth > gagent::FipaAclDriver::MAX_DEPTH)
        throw gagent::FipaAclParser::syntax_error(driver.loc, "parenthèses trop profondes");
    return tok::make_LPAREN(driver.loc);
}
")"             { --driver.depth; return tok::make_RPAREN(driver.loc); }

(?i::sender)           { return tok::make_PARAM_SENDER(driver.loc); }
(?i::receiver)         { return tok::make_PARAM_RECEIVER(driver.loc); }
(?i::content)          { return tok::make_PARAM_CONTENT(driver.loc); }
(?i::reply-with)       { return tok::make_PARAM_REPLY_WITH(driver.loc); }
(?i::in-reply-to)      { return tok::make_PARAM_IN_REPLY_TO(driver.loc); }
(?i::reply-by)         { return tok::make_PARAM_REPLY_BY(driver.loc); }
(?i::reply-to)         { return tok::make_PARAM_REPLY_TO(driver.loc); }
(?i::language)         { return tok::make_PARAM_LANGUAGE(driver.loc); }
(?i::encoding)         { return tok::make_PARAM_ENCODING(driver.loc); }
(?i::ontology)         { return tok::make_PARAM_ONTOLOGY(driver.loc); }
(?i::protocol)         { return tok::make_PARAM_PROTOCOL(driver.loc); }
(?i::conversation-id)  { return tok::make_PARAM_CONVERSATION_ID(driver.loc); }
(?i::name)             { return tok::make_PARAM_NAME(driver.loc); }
(?i::addresses)        { return tok::make_PARAM_ADDRESSES(driver.loc); }
(?i::resolvers)        { return tok::make_PARAM_RESOLVERS(driver.loc); }

    /* Paramètre défini par l'utilisateur (SC00061) : le nom, sans le ':'.
     * Le préfixe se lit sans tenir compte de la casse, comme les autres
     * paramètres ; le nom gardé commence toujours par "X-". */
":"[xX]"-"[a-zA-Z0-9_\-\.]+ { return tok::make_USER_PARAM("X-" + std::string(yytext + 3), driver.loc); }

(?i:accept-proposal)   { return tok::make_KW_ACCEPT_PROPOSAL(std::string(yytext), driver.loc); }
(?i:agree)             { return tok::make_KW_AGREE(std::string(yytext), driver.loc); }
(?i:cancel)            { return tok::make_KW_CANCEL(std::string(yytext), driver.loc); }
(?i:cfp)               { return tok::make_KW_CFP(std::string(yytext), driver.loc); }
(?i:confirm)           { return tok::make_KW_CONFIRM(std::string(yytext), driver.loc); }
(?i:disconfirm)        { return tok::make_KW_DISCONFIRM(std::string(yytext), driver.loc); }
(?i:failure)           { return tok::make_KW_FAILURE(std::string(yytext), driver.loc); }
(?i:inform-if)         { return tok::make_KW_INFORM_IF(std::string(yytext), driver.loc); }
(?i:inform-ref)        { return tok::make_KW_INFORM_REF(std::string(yytext), driver.loc); }
(?i:inform)            { return tok::make_KW_INFORM(std::string(yytext), driver.loc); }
(?i:not-understood)    { return tok::make_KW_NOT_UNDERSTOOD(std::string(yytext), driver.loc); }
(?i:propagate)         { return tok::make_KW_PROPAGATE(std::string(yytext), driver.loc); }
(?i:propose)           { return tok::make_KW_PROPOSE(std::string(yytext), driver.loc); }
(?i:proxy)             { return tok::make_KW_PROXY(std::string(yytext), driver.loc); }
(?i:query-if)          { return tok::make_KW_QUERY_IF(std::string(yytext), driver.loc); }
(?i:query-ref)         { return tok::make_KW_QUERY_REF(std::string(yytext), driver.loc); }
(?i:refuse)            { return tok::make_KW_REFUSE(std::string(yytext), driver.loc); }
(?i:reject-proposal)   { return tok::make_KW_REJECT_PROPOSAL(std::string(yytext), driver.loc); }
(?i:request-when)      { return tok::make_KW_REQUEST_WHEN(std::string(yytext), driver.loc); }
(?i:request-whenever)  { return tok::make_KW_REQUEST_WHENEVER(std::string(yytext), driver.loc); }
(?i:request)           { return tok::make_KW_REQUEST(std::string(yytext), driver.loc); }
(?i:subscribe)         { return tok::make_KW_SUBSCRIBE(std::string(yytext), driver.loc); }

(?i:agent-identifier)  { return tok::make_KW_AGENT_IDENTIFIER(std::string(yytext), driver.loc); }
(?i:set)               { return tok::make_KW_SET(std::string(yytext), driver.loc); }
(?i:sequence)          { return tok::make_KW_SEQUENCE(std::string(yytext), driver.loc); }

\"(\\(.|\n)|[^"\\])*\" {
    std::string raw(yytext + 1, yyleng - 2);
    std::string result;
    result.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '\\' && i + 1 < raw.size()) {
            ++i;
            switch (raw[i]) {
                case 'n':  result += '\n'; break;
                case 't':  result += '\t'; break;
                case '"':  result += '"';  break;
                case '\\': result += '\\'; break;
                default:   result += raw[i]; break;
            }
        } else {
            result += raw[i];
        }
    }
    return tok::make_STRING(result, driver.loc);
}

    /* Date FIPA (SC00070) : signe facultatif (date relative), AAAAMMJJ, T,
     * HHMMSSmmm, lettre de type facultative (Z : UTC). Avant WORD : à longueur
     * égale, c'est cette règle qui l'emporte. */
[+\-]?[0-9]{8}T[0-9]{9}[a-zA-Z]? {
    const char* p = yytext;
    auto& d = driver.date;
    d.sign = (*p == '+' || *p == '-') ? *p++ : 0;
    d.year        = fipa_acl_digits(p, 4);
    d.month       = fipa_acl_digits(p + 4, 2);
    d.day         = fipa_acl_digits(p + 6, 2);
    d.hour        = fipa_acl_digits(p + 9, 2);
    d.minute      = fipa_acl_digits(p + 11, 2);
    d.second      = fipa_acl_digits(p + 13, 2);
    d.millisecond = fipa_acl_digits(p + 15, 3);
    d.type        = p[18];
    return tok::make_DATETIME(std::string(yytext), driver.loc);
}

    /* Mot FIPA (SC00070) : tout sauf blanc, parenthèse et guillemet ; il ne
     * commence pas par ':' (un paramètre) ni par '#'. */
[^\x00-\x20()":#][^\x00-\x20()"]* {
    return tok::make_WORD(std::string(yytext, yyleng), driver.loc);
}

.|\n {
    throw gagent::FipaAclParser::syntax_error(
        driver.loc,
        std::string("unexpected character: '") + yytext + "'");
}

<<EOF>> { return tok::make_END(driver.loc); }

%%

namespace {

/* Un lexeur sur `input`, libéré quoi qu'il arrive. */
struct Scanner {
    yyscan_t handle = nullptr;
    explicit Scanner(const std::string& input) {
        if (yylex_init(&handle) != 0) { handle = nullptr; return; }
        // yy_scan_bytes : un octet nul dans le texte ne le coupe pas
        yy_scan_bytes(input.data(), static_cast<int>(input.size()), handle);
    }
    ~Scanner() { if (handle) yylex_destroy(handle); }
    Scanner(const Scanner&)            = delete;
    Scanner& operator=(const Scanner&) = delete;
};

} // namespace

bool fipa_acl_parse_string(const std::string& input, gagent::FipaAclDriver& driver)
{
    Scanner scanner(input);
    if (!scanner.handle) {
        driver.parseError = "lecture impossible : mémoire insuffisante";
        return false;
    }
    gagent::FipaAclParser parser(driver, scanner.handle);
    bool ok = false;
    try {
        ok = (parser.parse() == 0) && driver.parseError.empty();
    } catch (const gagent::FipaAclParser::syntax_error& e) {
        driver.parseError = e.what();
    }
    return ok;
}

bool fipa_acl_scan_datetime(const std::string& input, gagent::FipaAclDriver& driver)
{
    Scanner scanner(input);
    if (!scanner.handle) return false;
    try {
        using kind = gagent::FipaAclParser::symbol_kind;
        return gagent::yylex(driver, scanner.handle).kind() == kind::S_DATETIME
            && gagent::yylex(driver, scanner.handle).kind() == kind::S_YYEOF;
    } catch (const gagent::FipaAclParser::syntax_error&) {
        return false;
    }
}
