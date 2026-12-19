/*
 * SL.cpp - FIPA-SL : lecture, niveaux, imprimeur et constructeurs
 *
 * Le texte est lu par l'analyseur Flex/Bison (fipa_sl.l, fipa_sl.y), qui
 * rend l'arbre. Le niveau (SL0, SL1...) est vérifié ensuite, sur l'arbre.
 */

#include <gagent/content/SL.hpp>

#include "SLDriver.hpp"

#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace gagent {
namespace sl {

namespace {

using Kind = Node::Kind;

// -- Valeurs -------------------------------------------------------------------
// La forme d'un mot ou d'un nombre, pour l'imprimeur, les constructeurs et
// asInteger()/asNumber(), qui reçoivent des noeuds construits à la main. Le
// texte, lui, est découpé par fipa_sl.l.

bool isDigit(char c) { return c >= '0' && c <= '9'; }
bool isHex(char c)   { return isDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
/** Fin d'un mot, d'un nombre, d'une variable ou d'un nom de paramètre. */
bool isDelimiter(char c) { return static_cast<unsigned char>(c) <= 0x20 || c == '(' || c == ')'; }

std::size_t digits(const std::string& s, std::size_t i)
{
    while (i < s.size() && isDigit(s[i])) ++i;
    return i;
}

/** Sign? DecLiteral+ | Sign? "0" ("x"|"X") HexLiteral+ */
bool isInteger(const std::string& s)
{
    std::size_t i = (!s.empty() && (s[0] == '+' || s[0] == '-')) ? 1 : 0;
    if (i + 2 < s.size() && s[i] == '0' && (s[i + 1] == 'x' || s[i + 1] == 'X')) {
        for (std::size_t k = i + 2; k < s.size(); ++k)
            if (!isHex(s[k])) return false;
        return true;
    }
    return i < s.size() && digits(s, i) == s.size();
}

/** Sign? (chiffres "." chiffres) Exposant? | Sign? chiffres Exposant */
bool isFloat(const std::string& s)
{
    std::size_t i = (!s.empty() && (s[0] == '+' || s[0] == '-')) ? 1 : 0;
    const std::size_t a = digits(s, i);
    std::size_t j = a;
    bool dot = false;
    std::size_t frac = 0;
    if (j < s.size() && s[j] == '.') {
        dot = true;
        const std::size_t b = digits(s, j + 1);
        frac = b - (j + 1);
        j = b;
    }
    if (a == i && frac == 0) return false;   // aucun chiffre
    bool exponent = false;
    if (j < s.size() && (s[j] == 'e' || s[j] == 'E')) {
        ++j;
        if (j < s.size() && (s[j] == '+' || s[j] == '-')) ++j;
        const std::size_t e = digits(s, j);
        if (e == j) return false;
        j = e;
        exponent = true;
    }
    return j == s.size() && (dot || exponent);
}

/** Vrai si <s> doit être un nombre ou une date : chiffre, ou signe ou point suivi d'un chiffre. */
bool startsLikeNumber(const std::string& s)
{
    if (s.empty()) return false;
    std::size_t i = (s[0] == '+' || s[0] == '-') ? 1 : 0;
    if (i < s.size() && s[i] == '.') ++i;
    return i < s.size() && isDigit(s[i]);
}

/** Suite d'octets valide après ? ou : (et corps d'un mot). */
bool isBody(const std::string& s)
{
    if (s.empty()) return false;
    for (char c : s)
        if (isDelimiter(c)) return false;
    return true;
}

/** Les mots réservés : ceux de fipa_sl.l. */
const char* const kReserved[] = {
    "action", ";", "|", "done", "feasible", "result", "=", "not", "and", "or", "implies", "equiv",
    "forall", "exists", "B", "U", "I", "PG", "iota", "all", "any", "set", "sequence", "true", "false",
};
bool reserved(const std::string& w)
{
    for (const char* r : kReserved)
        if (w == r) return true;
    return false;
}

// -- Niveaux --------------------------------------------------------------------

/** Ce qu'un noeud demande au-delà de SL0. */
struct Construct {
    Level       level = Level::SL0;
    std::string name;    ///< Error::construct
    std::string what;    ///< pour le message
};

Construct constructOf(const Node& n)
{
    switch (n.kind) {
    case Kind::Not:      return {Level::SL1, "not", "connecteur not"};
    case Kind::And:      return {Level::SL1, "and", "connecteur and"};
    case Kind::Or:       return {Level::SL1, "or", "connecteur or"};
    case Kind::Equals:   return {Level::Query, "=", "égalité ="};
    case Kind::Variable: return {Level::Query, "variable", "variable ?" + n.text};
    case Kind::Iota:     return {Level::Query, "iota", "expression référentielle iota"};
    case Kind::All:      return {Level::Query, "all", "expression référentielle all"};
    case Kind::Any:      return {Level::Query, "any", "expression référentielle any"};
    case Kind::Implies:  return {Level::SL2, "implies", "connecteur implies"};
    case Kind::Equiv:    return {Level::SL2, "equiv", "connecteur equiv"};
    case Kind::Forall:   return {Level::SL2, "forall", "quantificateur forall"};
    case Kind::Exists:   return {Level::SL2, "exists", "quantificateur exists"};
    case Kind::Believes:       return {Level::SL2, "B", "opérateur modal B"};
    case Kind::Uncertain:      return {Level::SL2, "U", "opérateur modal U"};
    case Kind::Intends:        return {Level::SL2, "I", "opérateur modal I"};
    case Kind::PersistentGoal: return {Level::SL2, "PG", "opérateur modal PG"};
    case Kind::Feasible:       return {Level::SL2, "feasible", "opérateur d'action feasible"};
    case Kind::ActionSequence:    return {Level::SL2, ";", "suite d'actions ;"};
    case Kind::ActionAlternative: return {Level::SL2, "|", "choix entre actions |"};
    case Kind::Done:
        if (n.children.size() > 1) return {Level::SL2, "done", "done suivi d'une formule"};
        return {};
    default:
        return {};
    }
}

/** Le premier noeud, dans l'ordre du texte, qui dépasse <level> ; nullptr sinon. */
const Node* firstAbove(const Node& n, Level level)
{
    if (constructOf(n).level > level) return &n;
    for (const auto& c : n.children)
        if (const Node* found = firstAbove(c, level)) return found;
    return nullptr;
}

Error unsupported(const Node& n, Level level)
{
    const Construct c = constructOf(n);
    Error e;
    e.code = "unsupported";
    e.construct = c.name;
    e.message = c.what + " hors du niveau " + levelName(level);
    if (n.line > 0) { e.line = n.line; e.column = n.column; }
    return e;
}

/**
 * Dans <text>, la place du mot de tête de la construction ouverte en
 * <line>:<column> : après la parenthèse et les espaces.
 */
void headPosition(const std::string& text, int& line, int& column)
{
    int l = 1, c = 1;
    std::size_t i = 0;
    auto step = [&] {
        if (text[i] == '\n') { ++l; c = 1; } else ++c;
        ++i;
    };
    while (i < text.size() && (l < line || (l == line && c < column))) step();
    if (i >= text.size() || text[i] != '(') return;
    step();
    while (i < text.size() && isSpace(text[i])) step();
    line = l;
    column = c;
}

// -- Imprimeur ------------------------------------------------------------------

void quote(std::string& out, const std::string& value)
{
    if (!value.empty() && value.back() == '\\') {
        // "...\" se relirait comme un guillemet échappé : chaîne à longueur
        out += '#';
        out += std::to_string(value.size());
        out += '"';
        out += value;
        return;
    }
    out += '"';
    for (char c : value) {
        if (c == '"') out += '\\';
        out += c;
    }
    out += '"';
}

/** Symbole de tête : nu s'il peut l'être sans changer de sens. */
void headSymbol(std::string& out, const std::string& text)
{
    if (isWord(text) && !reserved(text)) out += text;
    else quote(out, text);
}

void write(std::string& out, const Node& n);

void list(std::string& out, const char* head, const Node& n)
{
    out += '(';
    out += head;
    for (const auto& c : n.children) { out += ' '; write(out, c); }
    out += ')';
}

void write(std::string& out, const Node& n)
{
    switch (n.kind) {
    case Kind::Symbol:
        if (isWord(n.text)) out += n.text; else quote(out, n.text);
        break;
    case Kind::String:   quote(out, n.text); break;
    case Kind::Integer:
    case Kind::Float:
    case Kind::DateTime: out += n.text; break;
    case Kind::Variable: out += '?'; out += n.text; break;
    case Kind::Set:      list(out, "set", n); break;
    case Kind::Sequence: list(out, "sequence", n); break;
    case Kind::Function:
        out += '(';
        headSymbol(out, n.text);
        for (std::size_t i = 0; i < n.children.size(); ++i) {
            out += ' ';
            if (i < n.names.size()) { out += ':'; out += n.names[i]; out += ' '; }
            write(out, n.children[i]);
        }
        out += ')';
        break;
    case Kind::Action:   list(out, "action", n); break;
    case Kind::ActionSequence:    list(out, ";", n); break;
    case Kind::ActionAlternative: list(out, "|", n); break;
    case Kind::True:     out += "true"; break;
    case Kind::False:    out += "false"; break;
    case Kind::Atom:
        if (n.children.empty()) { headSymbol(out, n.text); break; }
        out += '(';
        headSymbol(out, n.text);
        for (const auto& c : n.children) { out += ' '; write(out, c); }
        out += ')';
        break;
    case Kind::Equals:   list(out, "=", n); break;
    case Kind::Result:   list(out, "result", n); break;
    case Kind::Done:     list(out, "done", n); break;
    case Kind::Not:      list(out, "not", n); break;
    case Kind::And:      list(out, "and", n); break;
    case Kind::Or:       list(out, "or", n); break;
    case Kind::Implies:  list(out, "implies", n); break;
    case Kind::Equiv:    list(out, "equiv", n); break;
    case Kind::Forall:   list(out, "forall", n); break;
    case Kind::Exists:   list(out, "exists", n); break;
    case Kind::Believes:       list(out, "B", n); break;
    case Kind::Uncertain:      list(out, "U", n); break;
    case Kind::Intends:        list(out, "I", n); break;
    case Kind::PersistentGoal: list(out, "PG", n); break;
    case Kind::Feasible: list(out, "feasible", n); break;
    case Kind::Iota:     list(out, "iota", n); break;
    case Kind::All:      list(out, "all", n); break;
    case Kind::Any:      list(out, "any", n); break;
    }
}

Node make(Kind kind, std::string text = "", std::vector<Node> children = {})
{
    Node n;
    n.kind = kind;
    n.text = std::move(text);
    n.children = std::move(children);
    return n;
}

Node pair(Kind kind, Node a, Node b)
{
    Node n;
    n.kind = kind;
    n.children.push_back(std::move(a));
    n.children.push_back(std::move(b));
    return n;
}

} // namespace

// -- API ------------------------------------------------------------------------

const Node* Node::param(const std::string& name) const
{
    for (std::size_t i = 0; i < names.size() && i < children.size(); ++i)
        if (names[i] == name) return &children[i];
    return nullptr;
}

bool operator==(const Node& a, const Node& b)
{
    return a.kind == b.kind && a.text == b.text && a.names == b.names && a.children == b.children;
}

std::string Error::toString() const
{
    std::string out = code;
    if (!construct.empty()) out += " " + construct;
    out += ", ligne " + std::to_string(line) + ", colonne " + std::to_string(column) + " : " + message;
    return out;
}

Parsed parse(const std::string& text, const Limits& limits)
{
    Parsed out;
    if (text.size() > limits.max_bytes) {
        Error e;
        e.code = "too-large";
        e.message = "contenu de " + std::to_string(text.size()) + " octets, plus de " +
                    std::to_string(limits.max_bytes);
        out.error = e;
        return out;
    }
    SLDriver driver(text, limits);
    if (driver.parse()) out.expressions = std::move(driver.result);
    else out.error = std::move(driver.error);
    return out;
}

Parsed parse(const std::string& text, Level level, const Limits& limits)
{
    Parsed out = parse(text, limits);
    if (!out) return out;
    for (const auto& e : out.expressions) {
        const Node* above = firstAbove(e, level);
        if (!above) continue;
        Error error = unsupported(*above, level);
        // Comme pour une erreur de syntaxe : la place du mot, pas de sa parenthèse.
        if (above->kind != Kind::Variable) headPosition(text, error.line, error.column);
        out.expressions.clear();
        out.error = std::move(error);
        break;
    }
    return out;
}

const char* levelName(Level level)
{
    switch (level) {
    case Level::SL0:   return "SL0";
    case Level::SL1:   return "SL1";
    case Level::Query: return "query";
    case Level::SL2:   break;
    }
    return "SL2";
}

std::optional<Level> levelFromName(const std::string& name)
{
    for (Level level : {Level::SL0, Level::SL1, Level::Query, Level::SL2})
        if (name == levelName(level)) return level;
    return std::nullopt;
}

Level levelOf(const Node& node)
{
    Level level = constructOf(node).level;
    for (const auto& c : node.children) {
        if (level == Level::SL2) break;
        const Level inner = levelOf(c);
        if (inner > level) level = inner;
    }
    return level;
}

Level levelOf(const std::vector<Node>& content)
{
    Level level = Level::SL0;
    for (const auto& e : content) {
        const Level inner = levelOf(e);
        if (inner > level) level = inner;
    }
    return level;
}

std::optional<Error> check(const Node& node, Level level)
{
    if (const Node* above = firstAbove(node, level)) return unsupported(*above, level);
    return std::nullopt;
}

std::optional<Error> check(const std::vector<Node>& content, Level level)
{
    for (const auto& e : content)
        if (auto error = check(e, level)) return error;
    return std::nullopt;
}

std::string print(const Node& node)
{
    std::string out;
    write(out, node);
    return out;
}

std::string print(const std::vector<Node>& content)
{
    std::string out = "(";
    for (std::size_t i = 0; i < content.size(); ++i) {
        if (i) out += ' ';
        write(out, content[i]);
    }
    out += ')';
    return out;
}

bool isWord(const std::string& word)
{
    if (!isBody(word)) return false;
    const char c = word[0];
    if (c == '#' || c == ':' || c == '-' || c == '?' || c == '"') return false;
    return !startsLikeNumber(word);
}

Node symbol(const std::string& word)   { return make(Kind::Symbol, word); }
Node string(const std::string& value)  { return make(Kind::String, value); }
Node integer(long long value)          { return make(Kind::Integer, std::to_string(value)); }

Node real(double value)
{
    if (!std::isfinite(value)) throw std::invalid_argument("sl::real : nombre fini attendu");
    std::string text;
    for (int precision : {15, 16, 17}) {
        std::ostringstream os;
        os.imbue(std::locale::classic());
        os.precision(precision);
        os << value;
        text = os.str();
        std::istringstream is(text);
        is.imbue(std::locale::classic());
        double back = 0;
        if (is >> back && back == value) break;
    }
    if (text.find_first_of(".e") == std::string::npos) text += ".0";
    return make(Kind::Float, text);
}

Node variable(const std::string& name)
{
    if (!isBody(name)) throw std::invalid_argument("sl::variable : nom invalide '" + name + "'");
    return make(Kind::Variable, name);
}

Node set(std::vector<Node> elements)      { return make(Kind::Set, "", std::move(elements)); }
Node sequence(std::vector<Node> elements) { return make(Kind::Sequence, "", std::move(elements)); }

Node function(const std::string& name, std::vector<Node> arguments)
{
    return make(Kind::Function, name, std::move(arguments));
}

Node function(const std::string& name, std::vector<std::pair<std::string, Node>> parameters)
{
    Node n = make(Kind::Function, name);
    for (auto& p : parameters) {
        if (!isBody(p.first)) throw std::invalid_argument("sl::function : paramètre invalide '" + p.first + "'");
        if (n.param(p.first)) throw std::invalid_argument("sl::function : paramètre '" + p.first + "' donné deux fois");
        n.names.push_back(p.first);
        n.children.push_back(std::move(p.second));
    }
    return n;
}

Node action(Node agent, Node term) { return pair(Kind::Action, std::move(agent), std::move(term)); }
Node actionSequence(Node a, Node b)    { return pair(Kind::ActionSequence, std::move(a), std::move(b)); }
Node actionAlternative(Node a, Node b) { return pair(Kind::ActionAlternative, std::move(a), std::move(b)); }

Node agent(const AgentIdentifier& aid)
{
    std::vector<std::pair<std::string, Node>> p;
    p.emplace_back("name", symbol(aid.name));
    if (!aid.addresses.empty()) {
        std::vector<Node> a;
        for (const auto& address : aid.addresses) a.push_back(symbol(address));
        p.emplace_back("addresses", sequence(std::move(a)));
    }
    return function("agent-identifier", std::move(p));
}

Node truth(bool value) { return make(value ? Kind::True : Kind::False); }
Node atom(const std::string& name, std::vector<Node> terms) { return make(Kind::Atom, name, std::move(terms)); }
Node equals(Node a, Node b)      { return pair(Kind::Equals, std::move(a), std::move(b)); }
Node result(Node a, Node b)      { return pair(Kind::Result, std::move(a), std::move(b)); }
Node done(Node action)           { Node n = make(Kind::Done); n.children.push_back(std::move(action)); return n; }
Node done(Node action, Node f)   { return pair(Kind::Done, std::move(action), std::move(f)); }
Node feasible(Node action)       { Node n = make(Kind::Feasible); n.children.push_back(std::move(action)); return n; }
Node feasible(Node action, Node f) { return pair(Kind::Feasible, std::move(action), std::move(f)); }
Node negation(Node f)            { Node n = make(Kind::Not); n.children.push_back(std::move(f)); return n; }
Node implies(Node f, Node g)     { return pair(Kind::Implies, std::move(f), std::move(g)); }
Node equiv(Node f, Node g)       { return pair(Kind::Equiv, std::move(f), std::move(g)); }
Node forall(Node variable, Node f) { return pair(Kind::Forall, std::move(variable), std::move(f)); }
Node exists(Node variable, Node f) { return pair(Kind::Exists, std::move(variable), std::move(f)); }
Node believes(Node agent, Node f)       { return pair(Kind::Believes, std::move(agent), std::move(f)); }
Node uncertain(Node agent, Node f)      { return pair(Kind::Uncertain, std::move(agent), std::move(f)); }
Node intends(Node agent, Node f)        { return pair(Kind::Intends, std::move(agent), std::move(f)); }
Node persistentGoal(Node agent, Node f) { return pair(Kind::PersistentGoal, std::move(agent), std::move(f)); }
Node conjunction(Node f, Node g) { return pair(Kind::And, std::move(f), std::move(g)); }
Node disjunction(Node f, Node g) { return pair(Kind::Or, std::move(f), std::move(g)); }
Node iota(Node term, Node formula) { return pair(Kind::Iota, std::move(term), std::move(formula)); }
Node all(Node term, Node formula)  { return pair(Kind::All, std::move(term), std::move(formula)); }
Node any(Node term, Node formula)  { return pair(Kind::Any, std::move(term), std::move(formula)); }

std::optional<long long> asInteger(const Node& node)
{
    if (node.kind != Kind::Integer || !isInteger(node.text)) return std::nullopt;
    const std::string& t = node.text;
    const std::size_t sign = (t[0] == '+' || t[0] == '-') ? 1 : 0;
    const bool hex = t.size() > sign + 2 && t[sign] == '0' && (t[sign + 1] == 'x' || t[sign + 1] == 'X');
    // Le signe est repris à part : strtoll ne lit pas "-0x1F" en base 16 partout pareil.
    std::string body = t.substr(hex ? sign + 2 : sign);
    if (t[0] == '-') body.insert(0, 1, '-');
    errno = 0;
    char* stop = nullptr;
    const long long v = std::strtoll(body.c_str(), &stop, hex ? 16 : 10);
    if (errno == ERANGE || !stop || *stop) return std::nullopt;
    return v;
}

std::optional<double> asNumber(const Node& node)
{
    if (node.kind == Kind::Integer) {
        if (auto v = asInteger(node)) return static_cast<double>(*v);
        if (node.text.find_first_of("xX") != std::string::npos) return std::nullopt;
    } else if (node.kind != Kind::Float || !isFloat(node.text)) {
        return std::nullopt;
    }
    std::string t = node.text;
    if (t[0] == '+') t.erase(0, 1);
    const bool negative = t[0] == '-';
    if (negative) t.erase(0, 1);
    if (t[0] == '.') t.insert(0, 1, '0');
    std::istringstream is(t);
    is.imbue(std::locale::classic());
    double v = 0;
    if (!(is >> v) || !std::isfinite(v)) return std::nullopt;
    return negative ? -v : v;
}

std::optional<AgentIdentifier> asAgent(const Node& node)
{
    if (node.kind != Kind::Function || node.text != "agent-identifier") return std::nullopt;
    const Node* name = node.param("name");
    if (!name || (name->kind != Kind::Symbol && name->kind != Kind::String)) return std::nullopt;
    AgentIdentifier aid(name->text);
    if (const Node* addresses = node.param("addresses"))
        for (const auto& a : addresses->children) aid.addresses.push_back(a.text);
    return aid;
}

std::string queryIf(const Node& proposition) { return "(" + print(proposition) + ")"; }

std::string answerIf(const Node& proposition, bool value)
{
    return value ? queryIf(proposition) : "((not " + print(proposition) + "))";
}

std::optional<Node> single(const std::string& content, const Limits& limits)
{
    Parsed r = parse(content, limits);
    if (!r || r.expressions.size() != 1) return std::nullopt;
    return std::move(r.expressions.front());
}

std::optional<bool> readAnswerIf(const std::string& content, const Node& proposition, const Limits& limits)
{
    const auto e = single(content, limits);
    if (!e) return std::nullopt;
    if (*e == proposition) return true;
    if (e->kind == Kind::Not && e->children.size() == 1 && e->children[0] == proposition) return false;
    // La question niait déjà : (not p) demandé, p répondu.
    if (proposition.kind == Kind::Not && proposition.children.size() == 1 && proposition.children[0] == *e)
        return false;
    return std::nullopt;
}

std::string queryRef(const Node& identifying) { return "(" + print(identifying) + ")"; }

std::string answerRef(const Node& identifying, const Node& value)
{
    return "((= " + print(identifying) + " " + print(value) + "))";
}

std::optional<RefAnswer> readAnswerRef(const std::string& content, const Limits& limits)
{
    auto e = single(content, limits);
    if (!e || e->kind != Kind::Equals || e->children.size() != 2 || !e->children[0].isIdentifying())
        return std::nullopt;
    RefAnswer out;
    out.expression = std::move(e->children[0]);
    out.value = std::move(e->children[1]);
    return out;
}

std::string Language::validate(const std::string& text, const std::string&) const
{
    const Parsed r = parse(text, level_, limits_);
    return r ? "" : r.error->toString();
}

std::shared_ptr<const messaging::ContentLanguage> language(const Limits& limits)
{
    return std::make_shared<Language>(limits);
}

std::shared_ptr<const messaging::ContentLanguage> language(Level level, const Limits& limits)
{
    return std::make_shared<Language>(level, limits);
}

} // namespace sl
} // namespace gagent
