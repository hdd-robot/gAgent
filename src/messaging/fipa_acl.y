%skeleton "lalr1.cc"
%require "3.2"

%define api.namespace {gagent}
%define api.parser.class {FipaAclParser}
%define api.token.constructor
%define api.value.type variant
%define parse.error verbose
%define parse.assert

%code requires {
#include <string>
#include <vector>
#include <gagent/messaging/ACLMessage.hpp>

namespace gagent {
    class FipaAclDriver;
}
}

%param { FipaAclDriver& driver }
%param { void* scanner }

%locations

%code {
#include "FipaAclDriver.hpp"

namespace gagent {
    FipaAclParser::symbol_type yylex(FipaAclDriver& driver, void* scanner);
}
}

/* -- Tokens ------------------------------------------------ */

%token END 0 "end of input"
%token LPAREN "("
%token RPAREN ")"

/* Performatives */
%token <std::string> KW_ACCEPT_PROPOSAL   "accept-proposal"
%token <std::string> KW_AGREE             "agree"
%token <std::string> KW_CANCEL            "cancel"
%token <std::string> KW_CFP               "cfp"
%token <std::string> KW_CONFIRM           "confirm"
%token <std::string> KW_DISCONFIRM        "disconfirm"
%token <std::string> KW_FAILURE           "failure"
%token <std::string> KW_INFORM            "inform"
%token <std::string> KW_INFORM_IF         "inform-if"
%token <std::string> KW_INFORM_REF        "inform-ref"
%token <std::string> KW_NOT_UNDERSTOOD    "not-understood"
%token <std::string> KW_PROPAGATE         "propagate"
%token <std::string> KW_PROPOSE           "propose"
%token <std::string> KW_PROXY             "proxy"
%token <std::string> KW_QUERY_IF          "query-if"
%token <std::string> KW_QUERY_REF         "query-ref"
%token <std::string> KW_REFUSE            "refuse"
%token <std::string> KW_REJECT_PROPOSAL   "reject-proposal"
%token <std::string> KW_REQUEST           "request"
%token <std::string> KW_REQUEST_WHEN      "request-when"
%token <std::string> KW_REQUEST_WHENEVER  "request-whenever"
%token <std::string> KW_SUBSCRIBE         "subscribe"

/* Mots-clés structurels */
%token <std::string> KW_AGENT_IDENTIFIER  "agent-identifier"
%token <std::string> KW_SET               "set"
%token <std::string> KW_SEQUENCE          "sequence"

/* Paramètres de message */
%token PARAM_SENDER         ":sender"
%token PARAM_RECEIVER       ":receiver"
%token PARAM_CONTENT        ":content"
%token PARAM_REPLY_WITH     ":reply-with"
%token PARAM_IN_REPLY_TO    ":in-reply-to"
%token PARAM_REPLY_BY       ":reply-by"
%token PARAM_REPLY_TO       ":reply-to"
%token PARAM_LANGUAGE       ":language"
%token PARAM_ENCODING       ":encoding"
%token PARAM_ONTOLOGY       ":ontology"
%token PARAM_PROTOCOL       ":protocol"
%token PARAM_CONVERSATION_ID ":conversation-id"
%token PARAM_NAME           ":name"
%token PARAM_ADDRESSES      ":addresses"
%token PARAM_RESOLVERS      ":resolvers"

/* Valeurs */
%token <std::string> WORD   "word"
%token <std::string> STRING "string"
/* Date FIPA (SC00070), telle qu'écrite */
%token <std::string> DATETIME "date-time"
/* Paramètre défini par l'utilisateur : son nom, "X-..." */
%token <std::string> USER_PARAM "user-defined parameter"

/* -- Types des non-terminaux ------------------------------- */

%type <ACLMessage::Performative>       performative
%type <AgentIdentifier>                agent_identifier agent_id_params
%type <std::vector<AgentIdentifier>>   agent_list receiver_spec reply_to_spec
%type <std::string>                    expression nested_exprs nested word keyword value
%type <std::vector<std::string>>       url_list
%type <std::vector<AgentIdentifier>>   resolver_list

%%

/* -- Grammaire FIPA ACL ------------------------------------ */

start
    : message END
    ;

message
    : LPAREN performative params RPAREN
      { driver.result.setPerformative($2); }
    ;

performative
    : KW_ACCEPT_PROPOSAL   { $$ = ACLMessage::Performative::ACCEPT_PROPOSAL; }
    | KW_AGREE             { $$ = ACLMessage::Performative::AGREE; }
    | KW_CANCEL            { $$ = ACLMessage::Performative::CANCEL; }
    | KW_CFP               { $$ = ACLMessage::Performative::CFP; }
    | KW_CONFIRM           { $$ = ACLMessage::Performative::CONFIRM; }
    | KW_DISCONFIRM        { $$ = ACLMessage::Performative::DISCONFIRM; }
    | KW_FAILURE           { $$ = ACLMessage::Performative::FAILURE; }
    | KW_INFORM            { $$ = ACLMessage::Performative::INFORM; }
    | KW_INFORM_IF         { $$ = ACLMessage::Performative::INFORM_IF; }
    | KW_INFORM_REF        { $$ = ACLMessage::Performative::INFORM_REF; }
    | KW_NOT_UNDERSTOOD    { $$ = ACLMessage::Performative::NOT_UNDERSTOOD; }
    | KW_PROPAGATE         { $$ = ACLMessage::Performative::PROPAGATE; }
    | KW_PROPOSE           { $$ = ACLMessage::Performative::PROPOSE; }
    | KW_PROXY             { $$ = ACLMessage::Performative::PROXY; }
    | KW_QUERY_IF          { $$ = ACLMessage::Performative::QUERY_IF; }
    | KW_QUERY_REF         { $$ = ACLMessage::Performative::QUERY_REF; }
    | KW_REFUSE            { $$ = ACLMessage::Performative::REFUSE; }
    | KW_REJECT_PROPOSAL   { $$ = ACLMessage::Performative::REJECT_PROPOSAL; }
    | KW_REQUEST           { $$ = ACLMessage::Performative::REQUEST; }
    | KW_REQUEST_WHEN      { $$ = ACLMessage::Performative::REQUEST_WHEN; }
    | KW_REQUEST_WHENEVER  { $$ = ACLMessage::Performative::REQUEST_WHENEVER; }
    | KW_SUBSCRIBE         { $$ = ACLMessage::Performative::SUBSCRIBE; }
    ;

params
    : %empty
    | params param
    ;

param
    : PARAM_SENDER agent_identifier
      { driver.result.setSender(std::move($2)); }
    | PARAM_RECEIVER receiver_spec
      { for (auto& r : $2) driver.result.addReceiver(std::move(r)); }
    | PARAM_CONTENT expression
      { driver.result.setContent($2); }
    | PARAM_LANGUAGE expression
      { driver.result.setLanguage($2); }
    | PARAM_ENCODING expression
      { driver.result.setEncoding($2); }
    | PARAM_ONTOLOGY expression
      { driver.result.setOntology($2); }
    | PARAM_PROTOCOL value
      { driver.result.setProtocol($2); }
    | PARAM_CONVERSATION_ID expression
      { driver.result.setConversationId($2); }
    | PARAM_REPLY_WITH expression
      { driver.result.setReplyWith($2); }
    | PARAM_IN_REPLY_TO expression
      { driver.result.setInReplyTo($2); }
    | PARAM_REPLY_BY expression
      { driver.result.setReplyBy($2); }
    | PARAM_REPLY_TO reply_to_spec
      { driver.result.clearReplyTo();
        for (auto& r : $2) driver.result.addReplyTo(std::move(r)); }
    | USER_PARAM expression
      { driver.result.setUserParameter($1, std::move($2)); }
    ;

/* Un mot ; une date en a aussi la forme, et un mot réservé (un nom d'acte,
 * "set"...) est un mot comme un autre là où une valeur est attendue. */
word
    : WORD                              { $$ = std::move($1); }
    | DATETIME                          { $$ = std::move($1); }
    | keyword                           { $$ = std::move($1); }
    ;

keyword
    : KW_ACCEPT_PROPOSAL   { $$ = std::move($1); }
    | KW_AGREE             { $$ = std::move($1); }
    | KW_CANCEL            { $$ = std::move($1); }
    | KW_CFP               { $$ = std::move($1); }
    | KW_CONFIRM           { $$ = std::move($1); }
    | KW_DISCONFIRM        { $$ = std::move($1); }
    | KW_FAILURE           { $$ = std::move($1); }
    | KW_INFORM            { $$ = std::move($1); }
    | KW_INFORM_IF         { $$ = std::move($1); }
    | KW_INFORM_REF        { $$ = std::move($1); }
    | KW_NOT_UNDERSTOOD    { $$ = std::move($1); }
    | KW_PROPAGATE         { $$ = std::move($1); }
    | KW_PROPOSE           { $$ = std::move($1); }
    | KW_PROXY             { $$ = std::move($1); }
    | KW_QUERY_IF          { $$ = std::move($1); }
    | KW_QUERY_REF         { $$ = std::move($1); }
    | KW_REFUSE            { $$ = std::move($1); }
    | KW_REJECT_PROPOSAL   { $$ = std::move($1); }
    | KW_REQUEST           { $$ = std::move($1); }
    | KW_REQUEST_WHEN      { $$ = std::move($1); }
    | KW_REQUEST_WHENEVER  { $$ = std::move($1); }
    | KW_SUBSCRIBE         { $$ = std::move($1); }
    | KW_AGENT_IDENTIFIER  { $$ = std::move($1); }
    | KW_SET               { $$ = std::move($1); }
    | KW_SEQUENCE          { $$ = std::move($1); }
    ;

/* Un nom d'agent, de protocole : un mot, ou une chaîne s'il a des caractères spéciaux. */
value
    : word                              { $$ = std::move($1); }
    | STRING                            { $$ = std::move($1); }
    ;

reply_to_spec
    : receiver_spec
      { $$ = std::move($1); }
    | LPAREN KW_SET RPAREN
      { $$ = std::vector<AgentIdentifier>{}; }
    ;

receiver_spec
    : agent_identifier
      { $$ = std::vector<AgentIdentifier>{std::move($1)}; }
    | LPAREN KW_SET agent_list RPAREN
      { $$ = std::move($3); }
    ;

agent_list
    : agent_identifier
      { $$ = std::vector<AgentIdentifier>{std::move($1)}; }
    | agent_list agent_identifier
      { $1.push_back(std::move($2)); $$ = std::move($1); }
    ;

agent_identifier
    : LPAREN KW_AGENT_IDENTIFIER PARAM_NAME value agent_id_params RPAREN
      { $$ = std::move($5); $$.name = std::move($4); }
    ;

agent_id_params
    : %empty
      { $$ = AgentIdentifier{}; }
    | agent_id_params PARAM_ADDRESSES LPAREN KW_SEQUENCE url_list RPAREN
      { $$ = std::move($1); $$.addresses = std::move($5); }
    | agent_id_params PARAM_RESOLVERS LPAREN KW_SEQUENCE resolver_list RPAREN
      { $$ = std::move($1); $$.resolvers = std::move($5); }
    ;

url_list
    : %empty                            { $$ = std::vector<std::string>{}; }
    | url_list value                    { $1.push_back(std::move($2)); $$ = std::move($1); }
    ;

resolver_list
    : %empty                            { $$ = std::vector<AgentIdentifier>{}; }
    | resolver_list agent_identifier    { $1.push_back(std::move($2)); $$ = std::move($1); }
    ;

expression
    : word                              { $$ = std::move($1); }
    | STRING                            { $$ = std::move($1); }
    | LPAREN nested_exprs RPAREN        { $$ = std::move($2); $$ += ')'; }
    ;

/* Le texte entre parenthèses, parenthèse ouvrante comprise : chaque élément
 * est ajouté à la suite, sans recopier ce qui précède. */
nested_exprs
    : %empty                            { $$ = "("; }
    | nested_exprs nested
      { $$ = std::move($1); if ($$.size() > 1) $$ += ' '; $$ += $2; }
    ;

/* Dans un contenu écrit sans guillemets, une chaîne reste une chaîne. */
nested
    : word                              { $$ = std::move($1); }
    | STRING                            { $$ = FipaAclDriver::quote($1); }
    | LPAREN nested_exprs RPAREN        { $$ = std::move($2); $$ += ')'; }
    ;

%%

void gagent::FipaAclParser::error(const location_type& loc, const std::string& msg)
{
    driver.parseError = msg + " [ligne " + std::to_string(loc.begin.line)
                      + ", col " + std::to_string(loc.begin.column) + "]";
}
