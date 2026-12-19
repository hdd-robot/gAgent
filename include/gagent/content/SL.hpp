/*
 * SL.hpp - Langue de contenu FIPA-SL (FIPA SC00008I) : SL0, SL1 et SL2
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
 * Toute la langue est lue, par un analyseur Flex/Bison (src/content/fipa_sl.l
 * et fipa_sl.y) :
 *   SL0  action, done, result, propositions atomiques, true, false, termes
 *        fonctionnels (arguments, ou paramètres nommés :nom valeur),
 *        agent-identifier, set, sequence, mots, chaînes, nombres, dates
 *   SL1  not, and, or
 *   SL2  l'égalité =, les variables ?x, iota, all, any, implies, equiv,
 *        forall, exists, les opérateurs modaux B, U, I, PG, feasible, done
 *        suivi d'une formule, les suites d'actions ; et les choix |
 *
 * Un niveau (sl::Level) restreint ce qui est accepté : au-dessus, le contenu
 * est refusé avec le code "unsupported" et le nom de la construction.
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

/**
 * Vrai pour "fipa-sl" et pour les noms des profils de la norme, "fipa-sl0",
 * "fipa-sl1" et "fipa-sl2" : la même langue, plus ou moins large.
 */
inline bool isLanguageName(const std::string& name) {
    return name == FIPA_SL || name == "fipa-sl0" || name == "fipa-sl1" || name == "fipa-sl2";
}

/**
 * Niveau de la langue, du plus étroit au plus large. Un contenu qui emploie
 * une construction d'un niveau plus large est refusé ("unsupported").
 */
enum class Level {
    SL0,     ///< propositions atomiques, actions, done, result, termes
    SL1,     ///< SL0, et not, and, or
    Query,   ///< SL1, et =, variables, iota, all, any : le sous-ensemble de gAgent 3.6.0
    SL2      ///< toute la langue
};

/** "SL0", "SL1", "query" ou "SL2". */
const char* levelName(Level level);
/** Le niveau de ce nom, ou nullopt. */
std::optional<Level> levelFromName(const std::string& name);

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
        ActionSequence,     ///< (; action action) : l'une puis l'autre
        ActionAlternative,  ///< (| action action) : l'une ou l'autre
        // Formules
        True, False,
        Atom,       ///< text seul (symbole de proposition), ou (text termes...)
        Equals,     ///< (= a b)
        Result,     ///< (result a b)
        Done,       ///< (done action) ou (done action f)
        Not,        ///< (not f)
        And,        ///< (and f g)
        Or,         ///< (or f g)
        Implies,    ///< (implies f g)
        Equiv,      ///< (equiv f g)
        Forall,     ///< (forall ?x f) : children[0] la variable, children[1] la formule
        Exists,     ///< (exists ?x f)
        Believes,   ///< (B agent f) : children[0] l'agent, children[1] la formule
        Uncertain,  ///< (U agent f)
        Intends,    ///< (I agent f)
        PersistentGoal, ///< (PG agent f)
        Feasible,   ///< (feasible action) ou (feasible action f)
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

    bool isTerm() const        { return kind <= Kind::ActionAlternative; }
    bool isFormula() const     { return kind >= Kind::True && kind <= Kind::Feasible; }
    bool isIdentifying() const { return kind >= Kind::Iota; }
    /** Action, suite d'actions ou choix entre actions. */
    bool isAction() const      { return kind >= Kind::Action && kind <= Kind::ActionAlternative; }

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
     * "unsupported"  construction au-dessus du niveau demandé : construct la nomme
     *                (not, =, variable, forall, B, ;...)
     * "too-large"    plus de Limits::max_bytes octets
     * "too-deep"     plus de Limits::max_depth parenthèses imbriquées
     */
    std::string code;
    std::string construct;
    std::string message;
    int line = 1, column = 1;   ///< colonne comptée en octets

    /** "unsupported forall, ligne 1, colonne 3 : quantificateur forall hors du niveau SL1" */
    std::string toString() const;
};

/** Résultat de parse() : les expressions du contenu, ou l'erreur. */
struct Parsed {
    std::vector<Node>    expressions;
    std::optional<Error> error;
    bool ok() const { return !error; }
    explicit operator bool() const { return ok(); }
};

/** Lit un contenu "(expression ...)" : toute la langue (SL2). Ne lève pas d'exception. */
Parsed parse(const std::string& text, const Limits& limits = Limits());
/** De même, et refuse ("unsupported") ce qui dépasse <level>. */
Parsed parse(const std::string& text, Level level, const Limits& limits = Limits());

/** Le plus petit niveau qui accepte ce noeud, ce contenu. */
Level levelOf(const Node& node);
Level levelOf(const std::vector<Node>& content);
/** La première construction au-dessus de <level> ("unsupported"), ou nullopt. */
std::optional<Error> check(const Node& node, Level level);
std::optional<Error> check(const std::vector<Node>& content, Level level);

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
/** (; a b) : a puis b. */
Node actionSequence(Node a, Node b);
/** (| a b) : a ou b. */
Node actionAlternative(Node a, Node b);
/** (agent-identifier :name ... :addresses (sequence ...)) */
Node agent(const AgentIdentifier& aid);

Node truth(bool value);
/** Symbole de proposition, ou prédicat avec ses termes. */
Node atom(const std::string& name, std::vector<Node> terms = {});
Node equals(Node a, Node b);
Node result(Node a, Node b);
Node done(Node action);
/** (done action f) : l'action vient d'être faite, et f était vraie juste avant. */
Node done(Node action, Node f);
Node feasible(Node action);
/** (feasible action f) : l'action peut être faite, et f sera vraie juste après. */
Node feasible(Node action, Node f);
Node negation(Node f);
Node conjunction(Node f, Node g);
Node disjunction(Node f, Node g);
Node implies(Node f, Node g);
Node equiv(Node f, Node g);
/** (forall ?x f), (exists ?x f) : <variable> est un noeud Variable. */
Node forall(Node variable, Node f);
Node exists(Node variable, Node f);
/** (B agent f), (U agent f), (I agent f), (PG agent f). */
Node believes(Node agent, Node f);
Node uncertain(Node agent, Node f);
Node intends(Node agent, Node f);
Node persistentGoal(Node agent, Node f);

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
 * La langue "fipa-sl" pour Agent::languages() : un contenu mal formé, ou
 * au-dessus du niveau choisi (SL2 par défaut : toute la langue), reçoit
 * NOT_UNDERSTOOD, (invalid-content <Error::toString()>).
 */
class Language : public messaging::ContentLanguage {
public:
    explicit Language(const Limits& limits = Limits()) : limits_(limits) {}
    explicit Language(Level level, const Limits& limits = Limits()) : limits_(limits), level_(level) {}
    std::string name() const override { return FIPA_SL; }
    /** Les profils que ce niveau couvre : "fipa-sl0", puis "fipa-sl1" et "fipa-sl2". */
    std::vector<std::string> aliases() const override {
        std::vector<std::string> out{"fipa-sl0"};
        if (level_ >= Level::SL1) out.push_back("fipa-sl1");
        if (level_ >= Level::SL2) out.push_back("fipa-sl2");
        return out;
    }
    std::string validate(const std::string& text, const std::string& ontology) const override;

private:
    Limits limits_;
    Level  level_ = Level::SL2;
};

/** languages().add(sl::language()); */
std::shared_ptr<const messaging::ContentLanguage> language(const Limits& limits = Limits());
/** languages().add(sl::language(sl::Level::SL1)); */
std::shared_ptr<const messaging::ContentLanguage> language(Level level, const Limits& limits = Limits());

} // namespace sl
} // namespace gagent

#endif /* GAGENT_CONTENT_SL_HPP_ */
