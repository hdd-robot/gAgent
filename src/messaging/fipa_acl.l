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

"("             { return tok::make_LPAREN(driver.loc); }
")"             { return tok::make_RPAREN(driver.loc); }

":sender"           { return tok::make_PARAM_SENDER(driver.loc); }
":receiver"         { return tok::make_PARAM_RECEIVER(driver.loc); }
":content"          { return tok::make_PARAM_CONTENT(driver.loc); }
":reply-with"       { return tok::make_PARAM_REPLY_WITH(driver.loc); }
":in-reply-to"      { return tok::make_PARAM_IN_REPLY_TO(driver.loc); }
":reply-by"         { return tok::make_PARAM_REPLY_BY(driver.loc); }
":reply-to"         { return tok::make_PARAM_REPLY_TO(driver.loc); }
":language"         { return tok::make_PARAM_LANGUAGE(driver.loc); }
":encoding"         { return tok::make_PARAM_ENCODING(driver.loc); }
":ontology"         { return tok::make_PARAM_ONTOLOGY(driver.loc); }
":protocol"         { return tok::make_PARAM_PROTOCOL(driver.loc); }
":conversation-id"  { return tok::make_PARAM_CONVERSATION_ID(driver.loc); }
":name"             { return tok::make_PARAM_NAME(driver.loc); }
":addresses"        { return tok::make_PARAM_ADDRESSES(driver.loc); }
":resolvers"        { return tok::make_PARAM_RESOLVERS(driver.loc); }

    /* Paramètre défini par l'utilisateur (SC00061) : le nom, sans le ':'. */
":X-"[a-zA-Z0-9_\-\.]+ { return tok::make_USER_PARAM(std::string(yytext + 1), driver.loc); }

"accept-proposal"   { return tok::make_KW_ACCEPT_PROPOSAL(driver.loc); }
"agree"             { return tok::make_KW_AGREE(driver.loc); }
"cancel"            { return tok::make_KW_CANCEL(driver.loc); }
"cfp"               { return tok::make_KW_CFP(driver.loc); }
"confirm"           { return tok::make_KW_CONFIRM(driver.loc); }
"disconfirm"        { return tok::make_KW_DISCONFIRM(driver.loc); }
"failure"           { return tok::make_KW_FAILURE(driver.loc); }
"inform-if"         { return tok::make_KW_INFORM_IF(driver.loc); }
"inform-ref"        { return tok::make_KW_INFORM_REF(driver.loc); }
"inform"            { return tok::make_KW_INFORM(driver.loc); }
"not-understood"    { return tok::make_KW_NOT_UNDERSTOOD(driver.loc); }
"propagate"         { return tok::make_KW_PROPAGATE(driver.loc); }
"propose"           { return tok::make_KW_PROPOSE(driver.loc); }
"proxy"             { return tok::make_KW_PROXY(driver.loc); }
"query-if"          { return tok::make_KW_QUERY_IF(driver.loc); }
"query-ref"         { return tok::make_KW_QUERY_REF(driver.loc); }
"refuse"            { return tok::make_KW_REFUSE(driver.loc); }
"reject-proposal"   { return tok::make_KW_REJECT_PROPOSAL(driver.loc); }
"request-when"      { return tok::make_KW_REQUEST_WHEN(driver.loc); }
"request-whenever"  { return tok::make_KW_REQUEST_WHENEVER(driver.loc); }
"request"           { return tok::make_KW_REQUEST(driver.loc); }
"subscribe"         { return tok::make_KW_SUBSCRIBE(driver.loc); }

"agent-identifier"  { return tok::make_KW_AGENT_IDENTIFIER(driver.loc); }
"set"               { return tok::make_KW_SET(driver.loc); }
"sequence"          { return tok::make_KW_SEQUENCE(driver.loc); }

\"(\\.|[^"\\])*\" {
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

[a-zA-Z0-9][a-zA-Z0-9_\-\.@:/]* {
    return tok::make_WORD(std::string(yytext), driver.loc);
}

. {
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
        yy_scan_string(input.c_str(), handle);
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
