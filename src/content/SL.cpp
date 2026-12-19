/*
 * SL.cpp - Lecteur, imprimeur et vérificateur du sous-ensemble de FIPA-SL
 *
 * Lecteur à descente récursive : la profondeur d'appel suit celle des
 * parenthèses, bornée par Limits::max_depth.
 */

#include <gagent/content/SL.hpp>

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

// -- Lexique --------------------------------------------------------------------

bool isDigit(char c) { return c >= '0' && c <= '9'; }
bool isHex(char c)   { return isDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
bool isAlpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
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

/** Sign? AAAAMMJJ "T" HHMMSSmmm Lettre? */
bool isDateTime(const std::string& s)
{
    std::size_t i = (!s.empty() && (s[0] == '+' || s[0] == '-')) ? 1 : 0;
    if (s.size() < i + 18 || s.size() > i + 19) return false;
    for (std::size_t k = 0; k < 18; ++k) {
        const char c = s[i + k];
        if (k == 8 ? c != 'T' : !isDigit(c)) return false;
    }
    return s.size() == i + 18 || isAlpha(s[i + 18]);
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

struct Reserved {
    const char* word;
    const char* unsupported;   ///< nullptr : accepté ; sinon ce que c'est
};
const Reserved kReserved[] = {
    {"action", nullptr},   {"done", nullptr},  {"result", nullptr}, {"=", nullptr},
    {"not", nullptr},      {"and", nullptr},   {"or", nullptr},
    {"iota", nullptr},     {"all", nullptr},   {"any", nullptr},
    {"set", nullptr},      {"sequence", nullptr},
    {"true", nullptr},     {"false", nullptr},
    {"forall", "quantificateur"},  {"exists", "quantificateur"},
    {"implies", "connecteur"},     {"equiv", "connecteur"},
    {"feasible", "opérateur d'action"},
    {";", "suite d'actions"},      {"|", "choix entre actions"},
    {"B", "opérateur modal"},      {"U", "opérateur modal"},
    {"I", "opérateur modal"},      {"PG", "opérateur modal"},
};
const Reserved* reserved(const std::string& w)
{
    for (const auto& r : kReserved)
        if (w == r.word) return &r;
    return nullptr;
}

// -- Lecteur --------------------------------------------------------------------

struct Fail { Error error; };

struct Token {
    enum Type { LP, RP, Word, String, Integer, Float, DateTime, Variable, Param, End };
    Type        type = End;
    std::string text;
    int         line = 1, column = 1;
};

class Reader {
public:
    Reader(const std::string& text, const Limits& limits) : s_(text), limits_(limits) { next(); }

    std::vector<Node> content()
    {
        if (tok_.type != Token::LP)
            fail("syntax", "", tok_.type == Token::End
                     ? "contenu vide : (expression ...) attendu"
                     : "un contenu commence par une parenthèse : (expression ...)");
        open();
        std::vector<Node> out;
        while (tok_.type != Token::RP) out.push_back(formula(true));
        if (out.empty()) fail("syntax", "", "contenu sans expression");
        close();
        if (tok_.type != Token::End) fail("syntax", "", "texte après la fin du contenu");
        return out;
    }

private:
    const std::string& s_;
    const Limits&      limits_;
    std::size_t        pos_ = 0;
    int                line_ = 1, column_ = 1;
    std::size_t        depth_ = 0;
    Token              tok_;

    [[noreturn]] void failAt(int line, int column, const std::string& code,
                             const std::string& construct, const std::string& message) const
    {
        Error e;
        e.code = code; e.construct = construct; e.message = message;
        e.line = line; e.column = column;
        throw Fail{e};
    }
    [[noreturn]] void fail(const std::string& code, const std::string& construct,
                           const std::string& message) const
    {
        failAt(tok_.line, tok_.column, code, construct, message);
    }
    [[noreturn]] void unsupported(const Token& head, const Reserved& r) const
    {
        failAt(head.line, head.column, "unsupported", r.word,
               std::string(r.unsupported) + " " + r.word + " pas encore pris en charge");
    }

    // . lexèmes .

    void advance()
    {
        if (s_[pos_] == '\n') { ++line_; column_ = 1; }
        else ++column_;
        ++pos_;
    }

    void next()
    {
        while (pos_ < s_.size() && isSpace(s_[pos_])) advance();
        tok_ = Token();
        tok_.line = line_; tok_.column = column_;
        if (pos_ >= s_.size()) { tok_.type = Token::End; return; }
        const char c = s_[pos_];
        if (c == '(') { tok_.type = Token::LP; advance(); return; }
        if (c == ')') { tok_.type = Token::RP; advance(); return; }
        if (static_cast<unsigned char>(c) < 0x20) fail("syntax", "", "caractère de contrôle hors d'une chaîne");
        if (c == '"') { quoted(); return; }
        if (c == '#') { counted(); return; }

        std::string raw;
        while (pos_ < s_.size() && !isDelimiter(s_[pos_])) { raw += s_[pos_]; advance(); }
        if (c == '?' || c == ':') {
            tok_.type = c == '?' ? Token::Variable : Token::Param;
            tok_.text = raw.substr(1);
            if (tok_.text.empty())
                fail("syntax", "", c == '?' ? "nom de variable attendu après ?"
                                            : "nom de paramètre attendu après :");
            return;
        }
        tok_.text = raw;
        if (startsLikeNumber(raw)) {
            if (isInteger(raw))       tok_.type = Token::Integer;
            else if (isFloat(raw))    tok_.type = Token::Float;
            else if (isDateTime(raw)) tok_.type = Token::DateTime;
            else fail("syntax", "", "nombre ou date mal formé : " + raw);
            return;
        }
        if (c == '-') fail("syntax", "", "un mot ne commence pas par - : " + raw);
        tok_.type = Token::Word;
    }

    /** "..." : seul \" est un échappement. */
    void quoted()
    {
        tok_.type = Token::String;
        advance();
        for (;;) {
            if (pos_ >= s_.size()) fail("syntax", "", "chaîne non terminée");
            const char c = s_[pos_];
            if (c == '\\' && pos_ + 1 < s_.size() && s_[pos_ + 1] == '"') {
                tok_.text += '"';
                advance(); advance();
            } else if (c == '"') {
                advance();
                return;
            } else {
                tok_.text += c;
                advance();
            }
        }
    }

    /** #n"octets : chaîne de n octets, sans échappement. */
    void counted()
    {
        tok_.type = Token::String;
        advance();
        std::size_t n = 0, count = 0;
        while (pos_ < s_.size() && isDigit(s_[pos_])) {
            n = n * 10 + static_cast<std::size_t>(s_[pos_] - '0');
            if (n > s_.size()) fail("syntax", "", "chaîne à longueur : plus longue que le contenu");
            advance(); ++count;
        }
        if (count == 0 || pos_ >= s_.size() || s_[pos_] != '"')
            fail("syntax", "", "chaîne à longueur mal formée : #n\"octets attendu");
        advance();
        if (s_.size() - pos_ < n) fail("syntax", "", "chaîne à longueur : plus longue que le contenu");
        for (std::size_t k = 0; k < n; ++k) { tok_.text += s_[pos_]; advance(); }
    }

    // . parenthèses .

    void open()
    {
        if (++depth_ > limits_.max_depth)
            fail("too-deep", "", "plus de " + std::to_string(limits_.max_depth) + " parenthèses imbriquées");
        next();
    }
    void close()
    {
        --depth_;
        next();
    }
    /** La parenthèse fermante de <what>, qui attend <expected>. */
    void end(const Token& head, const std::string& expected)
    {
        if (tok_.type == Token::End) fail("syntax", "", "parenthèse fermante manquante");
        if (tok_.type != Token::RP)
            fail("syntax", "", head.text + " attend " + expected);
        close();
    }
    void notEnd(const Token& head, const std::string& expected)
    {
        if (tok_.type == Token::End) fail("syntax", "", "parenthèse fermante manquante");
        if (tok_.type == Token::RP) fail("syntax", "", head.text + " attend " + expected);
    }

    static Node at(Kind kind, const Token& t)
    {
        Node n;
        n.kind = kind; n.line = t.line; n.column = t.column;
        return n;
    }

    /** Après "(" : le symbole de tête. */
    Token head(const char* expected)
    {
        if (tok_.type == Token::End) fail("syntax", "", "parenthèse fermante manquante");
        if (tok_.type == Token::RP) fail("syntax", "", "parenthèses vides");
        if (tok_.type != Token::Word && tok_.type != Token::String)
            fail("syntax", "", std::string(expected) + " attendu après la parenthèse");
        Token h = tok_;
        next();
        return h;
    }

    // . formules .

    /** Une formule ; au premier niveau du contenu, aussi une action ou une expression référentielle. */
    Node formula(bool top)
    {
        const Token start = tok_;
        switch (tok_.type) {
        case Token::End:
            fail("syntax", "", "parenthèse fermante manquante");
        case Token::Word: {
            Node n = at(Kind::Atom, start);
            if (start.text == "true") n.kind = Kind::True;
            else if (start.text == "false") n.kind = Kind::False;
            else if (const Reserved* r = reserved(start.text)) {
                if (r->unsupported) unsupported(start, *r);
                fail("syntax", "", "mot réservé " + start.text + " hors de sa parenthèse" +
                     (top ? " : un contenu s'écrit ((" + start.text + " ...)), avec ses parenthèses extérieures" : ""));
            } else n.text = start.text;
            next();
            return n;
        }
        case Token::String: {
            Node n = at(Kind::Atom, start);
            n.text = start.text;
            next();
            return n;
        }
        case Token::LP:
            break;
        default:
            fail("syntax", "", std::string(top ? "une proposition, une action ou une expression référentielle"
                                               : "une formule") +
                 " est attendue, pas un terme" +
                 (top ? " : un contenu s'écrit ((p ...)), avec ses parenthèses extérieures" : ""));
        }

        open();
        const Token h = head("un symbole de prédicat");
        const Reserved* r = h.type == Token::Word ? reserved(h.text) : nullptr;
        Node n = at(Kind::Atom, start);
        if (!r) {
            n.text = h.text;
            if (tok_.type == Token::RP)
                fail("syntax", "", "prédicat sans terme : une proposition sans argument s'écrit " +
                     h.text + ", sans parenthèses");
            while (tok_.type != Token::RP) {
                if (tok_.type == Token::Param)
                    fail("syntax", "", "paramètre nommé dans un prédicat : réservé aux termes fonctionnels");
                n.children.push_back(term());
            }
            close();
            return n;
        }
        if (r->unsupported) unsupported(h, *r);
        const std::string w = h.text;
        if (w == "not") {
            n.kind = Kind::Not;
            notEnd(h, "une formule");
            n.children.push_back(formula(false));
            end(h, "une seule formule");
        } else if (w == "and" || w == "or") {
            n.kind = w == "and" ? Kind::And : Kind::Or;
            notEnd(h, "deux formules");
            n.children.push_back(formula(false));
            notEnd(h, "deux formules");
            n.children.push_back(formula(false));
            end(h, "deux formules");
        } else if (w == "=" || w == "result") {
            n.kind = w == "=" ? Kind::Equals : Kind::Result;
            notEnd(h, "deux termes");
            n.children.push_back(term());
            notEnd(h, "deux termes");
            n.children.push_back(term());
            end(h, "deux termes");
        } else if (w == "done") {
            n.kind = Kind::Done;
            notEnd(h, "une action");
            n.children.push_back(actionExpression());
            if (tok_.type != Token::RP && tok_.type != Token::End)
                failAt(h.line, h.column, "unsupported", "done",
                       "done suivi d'une formule pas encore pris en charge");
            end(h, "une action");
        } else if (w == "true" || w == "false") {
            fail("syntax", "", w + " s'écrit sans parenthèses");
        } else if (top && w == "action") {
            return action(start);
        } else if (top && (w == "iota" || w == "all" || w == "any")) {
            return identifying(start, w);
        } else {
            failAt(h.line, h.column, "syntax", "",
                   "une formule est attendue, pas un terme (" + w + ")");
        }
        return n;
    }

    // . termes .

    Node term()
    {
        const Token start = tok_;
        Kind leaf = Kind::Symbol;
        switch (tok_.type) {
        case Token::End:      fail("syntax", "", "parenthèse fermante manquante");
        case Token::RP:       fail("syntax", "", "un terme est attendu");
        case Token::Param:    fail("syntax", "", "paramètre :" + start.text + " hors d'un terme fonctionnel à paramètres");
        case Token::Word:     leaf = Kind::Symbol;   break;
        case Token::String:   leaf = Kind::String;   break;
        case Token::Integer:  leaf = Kind::Integer;  break;
        case Token::Float:    leaf = Kind::Float;    break;
        case Token::DateTime: leaf = Kind::DateTime; break;
        case Token::Variable: leaf = Kind::Variable; break;
        case Token::LP: {
            open();
            const Token h = head("un symbole de fonction");
            const Reserved* r = h.type == Token::Word ? reserved(h.text) : nullptr;
            if (!r) return function(start, h);
            if (r->unsupported) unsupported(h, *r);
            const std::string w = h.text;
            if (w == "action") return action(start);
            if (w == "iota" || w == "all" || w == "any") return identifying(start, w);
            if (w == "set" || w == "sequence") {
                Node n = at(w == "set" ? Kind::Set : Kind::Sequence, start);
                while (tok_.type != Token::RP) n.children.push_back(term());
                close();
                return n;
            }
            failAt(h.line, h.column, "syntax", "", "un terme est attendu, pas une formule (" + w + ")");
        }
        }
        Node n = at(leaf, start);
        n.text = start.text;
        next();
        return n;
    }

    /** Après "(symbole" : arguments, ou paramètres nommés. */
    Node function(const Token& start, const Token& h)
    {
        Node n = at(Kind::Function, start);
        n.text = h.text;
        if (tok_.type == Token::Param) {
            while (tok_.type != Token::RP) {
                if (tok_.type == Token::End) fail("syntax", "", "parenthèse fermante manquante");
                if (tok_.type != Token::Param)
                    fail("syntax", "", h.text + " : un nom de paramètre est attendu (:nom valeur)");
                for (const auto& known : n.names)
                    if (known == tok_.text) fail("syntax", "", "paramètre :" + tok_.text + " donné deux fois");
                const Token p = tok_;
                next();
                if (tok_.type == Token::RP || tok_.type == Token::Param)
                    failAt(p.line, p.column, "syntax", "", "paramètre :" + p.text + " sans valeur");
                n.names.push_back(p.text);
                n.children.push_back(term());
            }
        } else {
            while (tok_.type != Token::RP) {
                if (tok_.type == Token::Param)
                    fail("syntax", "", h.text + " : arguments et paramètres nommés ne se mélangent pas");
                n.children.push_back(term());
            }
        }
        close();
        if (n.text == "agent-identifier") checkAgent(n);
        return n;
    }

    void checkAgent(const Node& n) const
    {
        auto bad = [&](const Node& where, const std::string& why) {
            failAt(where.line, where.column, "syntax", "", "agent-identifier : " + why);
        };
        if (n.names.empty()) bad(n, "paramètre :name attendu");
        bool named = false;
        for (std::size_t i = 0; i < n.names.size(); ++i) {
            const std::string& p = n.names[i];
            const Node& v = n.children[i];
            if (p == "name") {
                named = true;
                if (v.kind != Kind::Symbol && v.kind != Kind::String) bad(v, ":name attend un mot ou une chaîne");
            } else if (p == "addresses") {
                if (v.kind != Kind::Sequence) bad(v, ":addresses attend (sequence ...)");
                for (const auto& a : v.children)
                    if (a.kind != Kind::Symbol && a.kind != Kind::String) bad(a, "une adresse est un mot ou une chaîne");
            } else if (p == "resolvers") {
                if (v.kind != Kind::Sequence) bad(v, ":resolvers attend (sequence ...)");
                for (const auto& a : v.children)
                    if (a.kind != Kind::Function || a.text != "agent-identifier")
                        bad(a, ":resolvers attend des agent-identifier");
            } else if (p.compare(0, 2, "X-") != 0) {
                bad(v, "paramètre :" + p + " inconnu (:name, :addresses, :resolvers ou :X-...)");
            }
        }
        if (!named) bad(n, "paramètre :name attendu");
    }

    /** Après "(action". */
    Node action(const Token& start)
    {
        Token h; h.text = "action";
        Node n = at(Kind::Action, start);
        notEnd(h, "un agent et un terme");
        n.children.push_back(term());
        notEnd(h, "un agent et un terme");
        n.children.push_back(term());
        end(h, "un agent et un terme");
        return n;
    }

    /** (action agent terme) ; les suites et les choix sont refusés. */
    Node actionExpression()
    {
        const Token start = tok_;
        if (tok_.type != Token::LP) fail("syntax", "", "une action est attendue : (action agent terme)");
        open();
        const Token h = head("action");
        const Reserved* r = h.type == Token::Word ? reserved(h.text) : nullptr;
        if (r && r->unsupported) unsupported(h, *r);
        if (h.type != Token::Word || h.text != "action")
            failAt(start.line, start.column, "syntax", "", "une action est attendue : (action agent terme)");
        return action(start);
    }

    /** Après "(iota", "(all" ou "(any". */
    Node identifying(const Token& start, const std::string& w)
    {
        Token h; h.text = w;
        Node n = at(w == "iota" ? Kind::Iota : w == "all" ? Kind::All : Kind::Any, start);
        notEnd(h, "un terme et une formule");
        n.children.push_back(term());
        notEnd(h, "un terme et une formule");
        n.children.push_back(formula(false));
        end(h, "un terme et une formule");
        return n;
    }
};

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
    try {
        out.expressions = Reader(text, limits).content();
    } catch (const Fail& f) {
        out.expressions.clear();
        out.error = f.error;
    }
    return out;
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
Node negation(Node f)            { Node n = make(Kind::Not); n.children.push_back(std::move(f)); return n; }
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
    const Parsed r = parse(text, limits_);
    return r ? "" : r.error->toString();
}

std::shared_ptr<const messaging::ContentLanguage> language(const Limits& limits)
{
    return std::make_shared<Language>(limits);
}

} // namespace sl
} // namespace gagent
