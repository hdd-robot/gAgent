/*
 * fipa_sl.y - Grammaire de FIPA-SL (FIPA SC00008I) : SL0, SL1 et SL2
 *
 * La grammaire suit celle de la norme, règle par règle. Elle lit toute la
 * langue : le niveau demandé (SL0, SL1...) est vérifié ensuite, sur l'arbre
 * (SL.cpp). Les lexèmes viennent de fipa_sl.l.
 *
 * Choix là où la norme laisse le choix :
 *   - Un mot réservé (action, not, forall, B...) ouvre sa construction et
 *     ne sert pas de symbole de prédicat, de proposition ou de fonction,
 *     sauf entre guillemets. À la place d'un terme, nu, c'est une constante.
 *   - Les fonctions de la norme (cons, first, rest, nth, append, union,
 *     intersection, difference, +, *, /, %) sont des termes fonctionnels
 *     ordinaires : leur nombre d'arguments n'est pas vérifié. "-" n'est pas
 *     un mot : il n'est lu qu'en tête d'un terme fonctionnel, (- a b).
 *   - (f) est un terme fonctionnel sans argument ni paramètre.
 *   - Un nom de paramètre ne se répète pas dans un même terme.
 *
 * Analyseur réentrant (lalr1.cc : aucun état global) ; sa pile est un
 * vecteur, sur le tas. La profondeur est bornée par le pilote (SLDriver).
 */

%skeleton "lalr1.cc"
%require "3.6"

%define api.namespace {gagent::sl}
%define api.parser.class {SLParser}
%define api.token.constructor
%define api.value.type variant
%define parse.error custom
%define parse.lac full
%define parse.assert

%code requires {
#include <string>
#include <vector>
#include <gagent/content/SL.hpp>

namespace gagent {
namespace sl {
    class SLDriver;
}
}
}

%param { SLDriver& driver }
%param { void* scanner }

%locations

%code {
#include "SLDriver.hpp"

namespace gagent {
namespace sl {
    SLParser::symbol_type yylex(SLDriver& driver, void* scanner);
}
}

namespace {

using gagent::sl::Node;
using Kind = gagent::sl::Node::Kind;
using Where = gagent::sl::SLParser::location_type;

Node node(Kind kind, const Where& where, std::string text = std::string())
{
    Node n;
    n.kind = kind;
    n.text = std::move(text);
    n.line = where.begin.line;
    n.column = where.begin.column;
    return n;
}

Node node(Kind kind, const Where& where, std::vector<Node>&& children)
{
    Node n = node(kind, where);
    n.children = std::move(children);
    return n;
}

Node node(Kind kind, const Where& where, Node&& a)
{
    Node n = node(kind, where);
    n.children.push_back(std::move(a));
    return n;
}

Node node(Kind kind, const Where& where, Node&& a, Node&& b)
{
    Node n = node(kind, where);
    n.children.reserve(2);
    n.children.push_back(std::move(a));
    n.children.push_back(std::move(b));
    return n;
}

Kind keywordKind(const std::string& word);
bool agentIdentifier(gagent::sl::SLDriver& driver, const Node& n);

} // namespace
}

/* -- Lexèmes ------------------------------------------------------------- */

%token END 0 "fin du contenu"
%token <std::string> LPAREN "("
%token <std::string> RPAREN ")"

/* Mots réservés */
%token <std::string> KW_ACTION   "action"
%token <std::string> KW_SEMI     ";"
%token <std::string> KW_BAR      "|"
%token <std::string> KW_DONE     "done"
%token <std::string> KW_FEASIBLE "feasible"
%token <std::string> KW_RESULT   "result"
%token <std::string> KW_EQUALS   "="
%token <std::string> KW_NOT      "not"
%token <std::string> KW_AND      "and"
%token <std::string> KW_OR       "or"
%token <std::string> KW_IMPLIES  "implies"
%token <std::string> KW_EQUIV    "equiv"
%token <std::string> KW_FORALL   "forall"
%token <std::string> KW_EXISTS   "exists"
%token <std::string> KW_B        "B"
%token <std::string> KW_U        "U"
%token <std::string> KW_I        "I"
%token <std::string> KW_PG       "PG"
%token <std::string> KW_IOTA     "iota"
%token <std::string> KW_ALL      "all"
%token <std::string> KW_ANY      "any"
%token <std::string> KW_SET      "set"
%token <std::string> KW_SEQUENCE "sequence"
%token <std::string> KW_TRUE     "true"
%token <std::string> KW_FALSE    "false"

/* Valeurs */
%token <std::string> WORD      "mot"
%token <std::string> STRING    "chaîne"
%token <std::string> INTEGER   "entier"
%token <std::string> FLOAT     "flottant"
%token <std::string> DATETIME  "date"
%token <std::string> VARIABLE  "variable"
%token <std::string> PARAMETER "paramètre"
%token <std::string> MINUS     "-"

/* Jamais produit par le lexeur : "(true" et "(false" sont lus jusqu'au
 * lexème suivant, où l'erreur est signalée (voir la règle atomic). */
%token <std::string> NEVER     "rien"

/* -- Types des non-terminaux --------------------------------------------- */

%type <std::vector<gagent::sl::Node>> content expressions terms terms1
%type <gagent::sl::Node> expression wff atomic term constant functional parameters
%type <gagent::sl::Node> action_expression identifying set sequence
%type <std::string> symbol function_symbol truth reserved
%type <std::string> binary_logical_op quantifier modal_op action_op binary_term_op
%type <std::string> action_binary_op referential_op

%%

/* -- Contenu ------------------------------------------------------------- */

/* Content = "(" ContentExpression+ ")". */
start
    : content END                        { driver.result = std::move($1); }
    ;

content
    : LPAREN expressions RPAREN          { $$ = std::move($2); }
    ;

expressions
    : expression                         { $$.push_back(std::move($1)); }
    | expressions expression             { $1.push_back(std::move($2)); $$ = std::move($1); }
    ;

/* ContentExpression = IdentifyingExpression | ActionExpression | Proposition. */
expression
    : wff                                { $$ = std::move($1); }
    | action_expression                  { $$ = std::move($1); }
    | identifying                        { $$ = std::move($1); }
    ;

/* -- Formules ------------------------------------------------------------ */

/* Wff = AtomicFormula
 *     | "(" UnaryLogicalOp Wff ")"       | "(" BinaryLogicalOp Wff Wff ")"
 *     | "(" Quantifier Variable Wff ")"  | "(" ModalOp Agent Wff ")"
 *     | "(" ActionOp ActionExpression ")"
 *     | "(" ActionOp ActionExpression Wff ")". */
wff
    : atomic                             { $$ = std::move($1); }
    | LPAREN KW_NOT wff RPAREN
      { $$ = node(Kind::Not, @1, std::move($3)); }
    | LPAREN binary_logical_op wff wff RPAREN
      { $$ = node(keywordKind($2), @1, std::move($3), std::move($4)); }
    | LPAREN quantifier VARIABLE wff RPAREN
      { $$ = node(keywordKind($2), @1, node(Kind::Variable, @3, std::move($3)), std::move($4)); }
    | LPAREN modal_op term wff RPAREN
      { $$ = node(keywordKind($2), @1, std::move($3), std::move($4)); }
    | LPAREN action_op action_expression RPAREN
      { $$ = node(keywordKind($2), @1, std::move($3)); }
    | LPAREN action_op action_expression wff RPAREN
      { $$ = node(keywordKind($2), @1, std::move($3), std::move($4)); }
    ;

binary_logical_op
    : KW_AND                             { $$ = std::move($1); }
    | KW_OR                              { $$ = std::move($1); }
    | KW_IMPLIES                         { $$ = std::move($1); }
    | KW_EQUIV                           { $$ = std::move($1); }
    ;

quantifier
    : KW_FORALL                          { $$ = std::move($1); }
    | KW_EXISTS                          { $$ = std::move($1); }
    ;

modal_op
    : KW_B                               { $$ = std::move($1); }
    | KW_U                               { $$ = std::move($1); }
    | KW_I                               { $$ = std::move($1); }
    | KW_PG                              { $$ = std::move($1); }
    ;

action_op
    : KW_DONE                            { $$ = std::move($1); }
    | KW_FEASIBLE                        { $$ = std::move($1); }
    ;

/* AtomicFormula = PropositionSymbol | "(" BinaryTermOp Term Term ")"
 *               | "(" PredicateSymbol Term+ ")" | "true" | "false". */
atomic
    : symbol                             { $$ = node(Kind::Atom, @1, std::move($1)); }
    | KW_TRUE                            { $$ = node(Kind::True, @1); }
    | KW_FALSE                           { $$ = node(Kind::False, @1); }
    | LPAREN binary_term_op term term RPAREN
      { $$ = node(keywordKind($2), @1, std::move($3), std::move($4)); }
    | LPAREN symbol terms1 RPAREN
      { $$ = node(Kind::Atom, @1, std::move($3)); $$.text = std::move($2); }
    | LPAREN truth NEVER                 { YYERROR; }
    ;

binary_term_op
    : KW_EQUALS                          { $$ = std::move($1); }
    | KW_RESULT                          { $$ = std::move($1); }
    ;

truth
    : KW_TRUE                            { $$ = std::move($1); }
    | KW_FALSE                           { $$ = std::move($1); }
    ;

/* PropositionSymbol = PredicateSymbol = FunctionSymbol = String. */
symbol
    : WORD                               { $$ = std::move($1); }
    | STRING                             { $$ = std::move($1); }
    ;

/* -- Termes -------------------------------------------------------------- */

/* Term = Variable | FunctionalTerm | ActionExpression
 *      | IdentifyingExpression | Constant | Sequence | Set. */
term
    : VARIABLE                           { $$ = node(Kind::Variable, @1, std::move($1)); }
    | constant                           { $$ = std::move($1); }
    | functional                         { $$ = std::move($1); }
    | action_expression                  { $$ = std::move($1); }
    | identifying                        { $$ = std::move($1); }
    | sequence                           { $$ = std::move($1); }
    | set                                { $$ = std::move($1); }
    ;

terms
    : %empty                             { }
    | terms1                             { $$ = std::move($1); }
    ;

terms1
    : term                               { $$.push_back(std::move($1)); }
    | terms1 term                        { $1.push_back(std::move($2)); $$ = std::move($1); }
    ;

/* Constant = NumericalConstant | String | DateTime. */
constant
    : WORD                               { $$ = node(Kind::Symbol, @1, std::move($1)); }
    | reserved                           { $$ = node(Kind::Symbol, @1, std::move($1)); }
    | STRING                             { $$ = node(Kind::String, @1, std::move($1)); }
    | INTEGER                            { $$ = node(Kind::Integer, @1, std::move($1)); }
    | FLOAT                              { $$ = node(Kind::Float, @1, std::move($1)); }
    | DATETIME                           { $$ = node(Kind::DateTime, @1, std::move($1)); }
    ;

/* Nu, à la place d'un terme, un mot réservé est un mot comme un autre. */
reserved
    : KW_ACTION                          { $$ = std::move($1); }
    | KW_SEMI                            { $$ = std::move($1); }
    | KW_BAR                             { $$ = std::move($1); }
    | KW_DONE                            { $$ = std::move($1); }
    | KW_FEASIBLE                        { $$ = std::move($1); }
    | KW_RESULT                          { $$ = std::move($1); }
    | KW_EQUALS                          { $$ = std::move($1); }
    | KW_NOT                             { $$ = std::move($1); }
    | KW_AND                             { $$ = std::move($1); }
    | KW_OR                              { $$ = std::move($1); }
    | KW_IMPLIES                         { $$ = std::move($1); }
    | KW_EQUIV                           { $$ = std::move($1); }
    | KW_FORALL                          { $$ = std::move($1); }
    | KW_EXISTS                          { $$ = std::move($1); }
    | KW_B                               { $$ = std::move($1); }
    | KW_U                               { $$ = std::move($1); }
    | KW_I                               { $$ = std::move($1); }
    | KW_PG                              { $$ = std::move($1); }
    | KW_IOTA                            { $$ = std::move($1); }
    | KW_ALL                             { $$ = std::move($1); }
    | KW_ANY                             { $$ = std::move($1); }
    | KW_SET                             { $$ = std::move($1); }
    | KW_SEQUENCE                        { $$ = std::move($1); }
    | KW_TRUE                            { $$ = std::move($1); }
    | KW_FALSE                           { $$ = std::move($1); }
    ;

/* FunctionalTerm = "(" FunctionSymbol Term* ")"
 *                | "(" FunctionSymbol Parameter* ")"
 *                | "(" ArithmeticOp Term Term ")" | ... */
functional
    : LPAREN function_symbol RPAREN
      { $$ = node(Kind::Function, @1, std::move($2));
        if (!agentIdentifier(driver, $$)) YYABORT; }
    | LPAREN function_symbol terms1 RPAREN
      { $$ = node(Kind::Function, @1, std::move($3)); $$.text = std::move($2);
        if (!agentIdentifier(driver, $$)) YYABORT; }
    | LPAREN function_symbol parameters RPAREN
      { $$ = std::move($3); $$.text = std::move($2); $$.line = @1.begin.line; $$.column = @1.begin.column;
        if (!agentIdentifier(driver, $$)) YYABORT; }
    ;

function_symbol
    : symbol                             { $$ = std::move($1); }
    | MINUS                              { $$ = std::move($1); }
    ;

/* Parameter = ParameterName ParameterValue ; ParameterValue = Term. */
parameters
    : PARAMETER term
      { $$ = node(Kind::Function, @1);
        $$.names.push_back(std::move($1));
        $$.children.push_back(std::move($2)); }
    | parameters PARAMETER
      { if ($1.param($2)) {
            driver.fail("syntax", "paramètre :" + $2 + " donné deux fois", @2);
            YYABORT;
        } }
      term
      { $1.names.push_back(std::move($2));
        $1.children.push_back(std::move($4));
        $$ = std::move($1); }
    ;

/* ActionExpression = "(" "action" Agent Term ")"
 *                  | "(" "|" ActionExpression ActionExpression ")"
 *                  | "(" ";" ActionExpression ActionExpression ")".
 * Agent = Term. */
action_expression
    : LPAREN KW_ACTION term term RPAREN
      { $$ = node(Kind::Action, @1, std::move($3), std::move($4)); }
    | LPAREN action_binary_op action_expression action_expression RPAREN
      { $$ = node(keywordKind($2), @1, std::move($3), std::move($4)); }
    ;

action_binary_op
    : KW_SEMI                            { $$ = std::move($1); }
    | KW_BAR                             { $$ = std::move($1); }
    ;

/* IdentifyingExpression = "(" ReferentialOperator Term Wff ")". */
identifying
    : LPAREN referential_op term wff RPAREN
      { $$ = node(keywordKind($2), @1, std::move($3), std::move($4)); }
    ;

referential_op
    : KW_IOTA                            { $$ = std::move($1); }
    | KW_ALL                             { $$ = std::move($1); }
    | KW_ANY                             { $$ = std::move($1); }
    ;

/* Sequence = "(" "sequence" Term* ")". Set = "(" "set" Term* ")". */
sequence
    : LPAREN KW_SEQUENCE terms RPAREN    { $$ = node(Kind::Sequence, @1, std::move($3)); }
    ;

set
    : LPAREN KW_SET terms RPAREN         { $$ = node(Kind::Set, @1, std::move($3)); }
    ;

%%

namespace {

using gagent::sl::SLDriver;
using gagent::sl::SLParser;
using S = SLParser::symbol_kind;

Kind keywordKind(const std::string& word)
{
    static const struct { const char* word; Kind kind; } table[] = {
        {"and", Kind::And},         {"or", Kind::Or},           {"implies", Kind::Implies},
        {"equiv", Kind::Equiv},     {"forall", Kind::Forall},   {"exists", Kind::Exists},
        {"B", Kind::Believes},      {"U", Kind::Uncertain},     {"I", Kind::Intends},
        {"PG", Kind::PersistentGoal},
        {"done", Kind::Done},       {"feasible", Kind::Feasible},
        {"=", Kind::Equals},        {"result", Kind::Result},
        {";", Kind::ActionSequence}, {"|", Kind::ActionAlternative},
        {"iota", Kind::Iota},       {"all", Kind::All},         {"any", Kind::Any},
    };
    for (const auto& entry : table)
        if (word == entry.word) return entry.kind;
    return Kind::Atom;
}

/** (agent-identifier ...) : ses paramètres sont ceux de la norme. Faux, avec l'erreur, sinon. */
bool agentIdentifier(SLDriver& driver, const Node& n)
{
    if (n.text != "agent-identifier") return true;
    auto bad = [&](const Node& where, const std::string& why) {
        Where at;
        at.begin.line = where.line;
        at.begin.column = where.column;
        driver.fail("syntax", "agent-identifier : " + why, at);
        return false;
    };
    auto name = [](const Node& v) { return v.kind == Kind::Symbol || v.kind == Kind::String; };
    if (n.names.empty()) return bad(n, "paramètre :name attendu");
    bool named = false;
    for (std::size_t i = 0; i < n.names.size(); ++i) {
        const std::string& p = n.names[i];
        const Node& v = n.children[i];
        if (p == "name") {
            named = true;
            if (!name(v)) return bad(v, ":name attend un mot ou une chaîne");
        } else if (p == "addresses") {
            if (v.kind != Kind::Sequence) return bad(v, ":addresses attend (sequence ...)");
            for (const auto& a : v.children)
                if (!name(a)) return bad(a, "une adresse est un mot ou une chaîne");
        } else if (p == "resolvers") {
            if (v.kind != Kind::Sequence) return bad(v, ":resolvers attend (sequence ...)");
            for (const auto& a : v.children)
                if (a.kind != Kind::Function || a.text != "agent-identifier")
                    return bad(a, ":resolvers attend des agent-identifier");
        } else if (p.compare(0, 2, "X-") != 0) {
            return bad(v, "paramètre :" + p + " inconnu (:name, :addresses, :resolvers ou :X-...)");
        }
    }
    if (!named) return bad(n, "paramètre :name attendu");
    return true;
}

bool isReserved(SLParser::symbol_kind_type k) { return k >= S::S_KW_ACTION && k <= S::S_KW_FALSE; }
bool isSymbol(SLParser::symbol_kind_type k)   { return k == S::S_WORD || k == S::S_STRING || k == S::S_MINUS; }

/** Ce que prend une construction, pour "<mot> attend ...". */
const char* takes(SLParser::symbol_kind_type head, bool closing)
{
    switch (head) {
    case S::S_KW_NOT:      return closing ? "une formule" : "une seule formule";
    case S::S_KW_AND:
    case S::S_KW_OR:
    case S::S_KW_IMPLIES:
    case S::S_KW_EQUIV:    return "deux formules";
    case S::S_KW_EQUALS:
    case S::S_KW_RESULT:   return "deux termes";
    case S::S_KW_DONE:
    case S::S_KW_FEASIBLE: return "une action, puis au plus une formule";
    case S::S_KW_ACTION:   return "un agent et un terme";
    case S::S_KW_SEMI:
    case S::S_KW_BAR:      return "deux actions";
    case S::S_KW_IOTA:
    case S::S_KW_ALL:
    case S::S_KW_ANY:      return "un terme et une formule";
    case S::S_KW_FORALL:
    case S::S_KW_EXISTS:   return "une variable et une formule";
    case S::S_KW_B:
    case S::S_KW_U:
    case S::S_KW_I:
    case S::S_KW_PG:       return "un agent et une formule";
    default:               return "des termes";
    }
}

const char* const kAction = "une action est attendue : (action agent terme)";

} // namespace

/*
 * La raison d'une erreur de syntaxe, en clair. Bison donne le lexème en
 * cause et ceux qu'il attendait ; le pilote, la parenthèse ouverte et le
 * lexème d'avant.
 */
void gagent::sl::SLParser::report_syntax_error(const context& ctx) const
{
    const symbol_kind_type la = ctx.token();
    symbol_kind_type wanted[symbol_kind::YYNTOKENS];
    const int count = ctx.expected_tokens(wanted, symbol_kind::YYNTOKENS);
    auto expects = [&](symbol_kind_type k) {
        for (int i = 0; i < count; ++i)
            if (wanted[i] == k) return true;
        return false;
    };
    const SLDriver::Seen& prev = driver.previous;
    const std::string raw(driver.last.raw);
    auto say = [&](const std::string& message) { driver.fail("syntax", message, ctx.location()); };

    if (la == S::S_YYEOF)
        return say(prev.kind == S::S_YYEMPTY ? "contenu vide : (expression ...) attendu"
                                             : "parenthèse fermante manquante");
    if (driver.frames.empty())
        return say(prev.kind == S::S_YYEMPTY ? "un contenu commence par une parenthèse : (expression ...)"
                                             : "texte après la fin du contenu");

    const SLDriver::Frame& frame = driver.frames.back();
    const std::size_t depth = driver.frames.size();
    const std::string head(frame.head_raw);
    // Une formule est attendue : true y est lu, un nombre non.
    const bool formula = expects(S::S_KW_TRUE) && !expects(S::S_INTEGER);
    const bool action_only = expects(S::S_LPAREN) && !expects(S::S_WORD) && !expects(S::S_VARIABLE);

    if (la == S::S_RPAREN && prev.kind == S::S_LPAREN)
        return say(depth == 1 ? "contenu sans expression" : "parenthèses vides");

    // Directement dans la parenthèse du contenu.
    if (depth == 1) {
        if (la == S::S_MINUS) return say("un mot ne commence pas par - : " + raw);
        if (isReserved(la))
            return say("mot réservé " + raw + " hors de sa parenthèse : un contenu s'écrit ((" + raw +
                       " ...)), avec ses parenthèses extérieures");
        return say("une proposition, une action ou une expression référentielle est attendue, pas un terme"
                   " : un contenu s'écrit ((p ...)), avec ses parenthèses extérieures");
    }

    // Juste après une parenthèse : le symbole de tête.
    if (prev.kind == S::S_LPAREN) {
        if (expects(S::S_KW_ACTION) && !expects(S::S_WORD) && !expects(S::S_KW_NOT) && !expects(S::S_KW_SET)) {
            if (!isReserved(la) && la != S::S_WORD && la != S::S_STRING)
                return say("action attendu après la parenthèse");
            driver.fail("syntax", kAction, prev.where);
            return;
        }
        const bool in_formula = expects(S::S_KW_NOT);
        if (isReserved(la))
            return say(std::string(in_formula ? "une formule est attendue, pas un terme ("
                                              : "un terme est attendu, pas une formule (") + raw + ")");
        if (la == S::S_MINUS) return say("un mot ne commence pas par - : " + raw);
        return say(std::string(in_formula ? "un symbole de prédicat" : "un symbole de fonction") +
                   " attendu après la parenthèse");
    }

    if (prev.kind == S::S_PARAMETER && (la == S::S_RPAREN || la == S::S_PARAMETER)) {
        driver.fail("syntax", "paramètre " + std::string(prev.raw) + " sans valeur", prev.where);
        return;
    }
    if (frame.items == 1 && (frame.head == S::S_KW_TRUE || frame.head == S::S_KW_FALSE))
        return say(head + " s'écrit sans parenthèses");
    if (la == S::S_MINUS) return say("un mot ne commence pas par - : " + raw);

    // Dans un prédicat ou un terme fonctionnel.
    if (isSymbol(frame.head)) {
        if (la == S::S_RPAREN)
            return say("prédicat sans terme : une proposition sans argument s'écrit " + head + ", sans parenthèses");
        if (la == S::S_PARAMETER)
            return say(frame.items == 1 ? "paramètre nommé dans un prédicat : réservé aux termes fonctionnels"
                                        : head + " : arguments et paramètres nommés ne se mélangent pas");
        if (frame.named) return say(head + " : un nom de paramètre est attendu (:nom valeur)");
        return say("un terme est attendu");
    }

    // Dans une construction à mot réservé.
    if (la != S::S_RPAREN) {
        if (formula)
            return say(isReserved(la) ? "mot réservé " + raw + " hors de sa parenthèse"
                                      : std::string("une formule est attendue, pas un terme"));
        if (action_only) return say(kAction);
        if (la == S::S_PARAMETER) return say("paramètre " + raw + " hors d'un terme fonctionnel à paramètres");
    }
    say(head + " attend " + takes(frame.head, la == S::S_RPAREN));
}

/* Erreur levée par le lexeur : le pilote la porte déjà. */
void gagent::sl::SLParser::error(const location_type& where, const std::string& message)
{
    driver.fail("syntax", message, where);
}
