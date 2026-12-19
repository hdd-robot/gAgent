/*
 * SL.hpp - Langue de contenu FIPA-SL (FIPA SC00008I), sous-ensemble
 *
 *   #include <gagent/content/SL.hpp>
 *   using namespace gagent;
 *
 *   void setup() override {
 *       languages().add(sl::language());     // l'agent comprend "fipa-sl"
 *       addBehaviour(new MonServeur(this, "bob"));
 *   }
 *
 *   auto r = sl::parse("((all ?x (on ?x table)))");
 *   if (!r) std::cerr << r.error->toString() << "\n";
 *   else    std::cout << sl::print(r.expressions) << "\n";
 *
 * C'est la syntaxe de FIPA-SL qui est suivie, pas sa sémantique : ni
 * conditions de faisabilité, ni effet rationnel, ni raisonnement.
 *
 * Accepté :
 *   SL0  action, done, result, propositions atomiques, true, false, termes
 *        fonctionnels (arguments, ou paramètres nommés :nom valeur),
 *        agent-identifier, set, sequence, mots, chaînes, nombres, dates
 *   SL1  not, and, or
 *   SL2  iota, all, any, et l'égalité = ; variables ?x
 *
 * Refusé (code "unsupported") : forall, exists, implies, equiv, feasible,
 * done avec une formule, les suites d'actions ; et |, les opérateurs modaux
 * B, U, I, PG.
 *
 * Un contenu est une suite d'expressions entre parenthèses : "((p a))" est la
 * proposition (p a), alors que "(p a)" est la suite des deux propositions p
 * et a.
 */

#ifndef GAGENT_CONTENT_SL_HPP_
#define GAGENT_CONTENT_SL_HPP_

#include <gagent/messaging/AgentIdentifier.hpp>
#include <gagent/messaging/ContentLanguage.hpp>

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace gagent {
namespace sl {

/** Nom de la langue, tel qu'il figure dans :language. */
inline const char* const FIPA_SL = "fipa-sl";

/** Bornes d'un contenu lu. */
struct Limits {
    std::size_t max_bytes = 65536;   ///< taille du texte, en octets
    std::size_t max_depth = 64;      ///< parenthèses imbriquées, celles du contenu comprises
};

/** Un noeud de l'arbre : terme, formule ou expression référentielle. */
struct Node {
    enum class Kind {
        // Termes
        Symbol,     ///< mot nu : text
        String,     ///< chaîne entre guillemets : text, sans guillemets ni échappements
        Integer,    ///< text, tel qu'écrit (12, -3, 0x1F)
        Float,      ///< text, tel qu'écrit (1.5, -2e10)
        DateTime,   ///< text, tel qu'écrit (20261219T101500000Z)
        Variable,   ///< text : le nom, sans le ?
        Set,        ///< (set ...) : children
        Sequence,   ///< (sequence ...) : children
        Function,   ///< (text ...) : children ; avec names, paramètres nommés
        Action,     ///< (action agent terme) : children[0], children[1]
        // Formules
        True, False,
        Atom,       ///< text seul (symbole de proposition), ou (text termes...)
        Equals,     ///< (= a b)
        Result,     ///< (result a b)
        Done,       ///< (done action)
        Not,        ///< (not f)
        And,        ///< (and f g)
        Or,         ///< (or f g)
        // Expressions référentielles : children[0] le terme, children[1] la formule
        Iota, All, Any
    };

    Kind              kind = Kind::Symbol;
    std::string       text;
    std::vector<Node> children;
    /** Function à paramètres nommés : names[i] (sans le :) nomme children[i]. Vide sinon. */
    std::vector<std::string> names;
    /** Position dans le texte lu (à partir de 1) ; 0 pour un noeud construit. */
    int line = 0, column = 0;

    bool isTerm() const        { return kind <= Kind::Action; }
    bool isFormula() const     { return kind >= Kind::True && kind <= Kind::Or; }
    bool isIdentifying() const { return kind >= Kind::Iota; }

    /** Valeur du paramètre nommé `name` (sans le :), ou nullptr. */
    const Node* param(const std::string& name) const;
};

/** Même arbre ; les positions ne comptent pas. */
bool operator==(const Node& a, const Node& b);
inline bool operator!=(const Node& a, const Node& b) { return !(a == b); }

/** Raison d'un refus. */
struct Error {
    /**
     * "syntax"       texte mal formé
     * "unsupported"  construction de FIPA-SL hors du sous-ensemble : construct la nomme
     * "too-large"    plus de Limits::max_bytes octets
     * "too-deep"     plus de Limits::max_depth parenthèses imbriquées
     */
    std::string code;
    std::string construct;
    std::string message;
    int line = 1, column = 1;   ///< colonne comptée en octets

    /** "unsupported forall, ligne 1, colonne 3 : ..." */
    std::string toString() const;
};

/** Résultat de parse() : les expressions du contenu, ou l'erreur. */
struct Parsed {
    std::vector<Node>    expressions;
    std::optional<Error> error;
    bool ok() const { return !error; }
    explicit operator bool() const { return ok(); }
};

/** Lit un contenu "(expression ...)". Ne lève pas d'exception. */
Parsed parse(const std::string& text, const Limits& limits = Limits());

/** Texte canonique d'un noeud. */
std::string print(const Node& node);
/** Texte canonique d'un contenu : les expressions, entre parenthèses. */
std::string print(const std::vector<Node>& content);

/** Vrai si `word` peut s'écrire sans guillemets. */
bool isWord(const std::string& word);

// -- Construire -------------------------------------------------------------------

Node symbol(const std::string& word);
Node string(const std::string& value);
Node integer(long long value);
/** @throws std::invalid_argument si <value> est infini ou n'est pas un nombre */
Node real(double value);
Node variable(const std::string& name);
Node set(std::vector<Node> elements = {});
Node sequence(std::vector<Node> elements = {});
Node function(const std::string& name, std::vector<Node> arguments = {});
/** Terme à paramètres nommés ; les noms sont donnés sans le ':'. */
Node function(const std::string& name, std::vector<std::pair<std::string, Node>> parameters);
Node action(Node agent, Node term);
/** (agent-identifier :name ... :addresses (sequence ...)) */
Node agent(const AgentIdentifier& aid);

Node truth(bool value);
/** Symbole de proposition, ou prédicat avec ses termes. */
Node atom(const std::string& name, std::vector<Node> terms = {});
Node equals(Node a, Node b);
Node result(Node a, Node b);
Node done(Node action);
Node negation(Node f);
Node conjunction(Node f, Node g);
Node disjunction(Node f, Node g);

Node iota(Node term, Node formula);
Node all(Node term, Node formula);
Node any(Node term, Node formula);

// -- Lire les valeurs ---------------------------------------------------------------

/** Valeur d'un Integer ; nullopt pour un autre noeud, ou hors de long long. */
std::optional<long long> asInteger(const Node& node);
/** Valeur d'un Integer ou d'un Float. */
std::optional<double> asNumber(const Node& node);
/** L'agent d'un terme (agent-identifier ...), ou nullopt. */
std::optional<AgentIdentifier> asAgent(const Node& node);

// -- Protocole Query ----------------------------------------------------------------

/** Contenu d'un QUERY_IF : "((p a))". */
std::string queryIf(const Node& proposition);
/** Contenu de la réponse : la proposition, ou sa négation. */
std::string answerIf(const Node& proposition, bool value);
/** Vrai si `content` affirme `proposition`, faux s'il la nie, nullopt sinon. */
std::optional<bool> readAnswerIf(const std::string& content, const Node& proposition,
                                 const Limits& limits = Limits());

/** Contenu d'un QUERY_REF : "((all ?x (p ?x)))". */
std::string queryRef(const Node& identifying);
/** Contenu de la réponse : "((= (all ?x (p ?x)) (set a b)))". */
std::string answerRef(const Node& identifying, const Node& value);

/** Réponse à un QUERY_REF. */
struct RefAnswer {
    Node expression;   ///< l'expression référentielle demandée
    Node value;        ///< sa valeur
};
/** Lit "((= expression valeur))" ; nullopt si `content` n'a pas cette forme. */
std::optional<RefAnswer> readAnswerRef(const std::string& content,
                                       const Limits& limits = Limits());

/** La seule expression de `content`, ou nullopt s'il est invalide ou en compte plusieurs. */
std::optional<Node> single(const std::string& content, const Limits& limits = Limits());

// -- Registre des langues -------------------------------------------------------------

/**
 * La langue "fipa-sl" pour Agent::languages() : un contenu hors du
 * sous-ensemble reçoit NOT_UNDERSTOOD, (invalid-content <Error::toString()>).
 */
class Language : public messaging::ContentLanguage {
public:
    explicit Language(const Limits& limits = Limits()) : limits_(limits) {}
    std::string name() const override { return FIPA_SL; }
    std::string validate(const std::string& text, const std::string& ontology) const override;

private:
    Limits limits_;
};

/** languages().add(sl::language()); */
std::shared_ptr<const messaging::ContentLanguage> language(const Limits& limits = Limits());

} // namespace sl
} // namespace gagent

#endif /* GAGENT_CONTENT_SL_HPP_ */
