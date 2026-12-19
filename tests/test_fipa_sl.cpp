/*
 * test_fipa_sl.cpp - Langue de contenu FIPA-SL
 *
 * Le fichier tests/data/fipa-sl/examples.txt est joué en entier : chaque cas
 * accepté est lu, imprimé et relu, à chaque niveau ; chaque cas refusé l'est
 * avec son code. Puis l'arbre, les constructeurs, les niveaux, les bornes,
 * plusieurs threads, le protocole Query et le refus automatique
 * (NOT_UNDERSTOOD), en temps virtuel, 10 ms par trajet.
 */

#include <gagent/content/SL.hpp>
#include <gagent/core/Agent.hpp>
#include <gagent/core/Behaviour.hpp>
#include <gagent/core/Executor.hpp>
#include <gagent/protocols/Query.hpp>
#include <gagent/protocols/Request.hpp>

#include <chrono>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace gagent;
using namespace gagent::protocols;
using namespace std::chrono_literals;
using P = ACLMessage::Performative;
using K = sl::Node::Kind;

#ifndef GAGENT_SOURCE_DIR
#error "GAGENT_SOURCE_DIR doit être défini par CMake"
#endif

static int g_ok = 0, g_fail = 0;
static void check(bool cond, const std::string& label)
{
    std::cout << "  [" << (cond ? "OK  " : "FAIL") << "] " << label << "\n";
    cond ? g_ok++ : g_fail++;
}
static void same(const std::string& got, const std::string& want, const std::string& label)
{
    check(got == want, label);
    if (got != want) std::cout << "    attendu '" << want << "'\n    obtenu  '" << got << "'\n";
}

/** Le code du refus de <text>, avec sa construction ; "" s'il est accepté. */
static std::string refusal(const std::string& text, const sl::Limits& limits = sl::Limits())
{
    const auto r = sl::parse(text, limits);
    if (r) return "";
    return r.error->construct.empty() ? r.error->code : r.error->code + " " + r.error->construct;
}
/** Lu puis imprimé ; l'erreur si le texte est refusé. */
static std::string reprint(const std::string& text)
{
    const auto r = sl::parse(text);
    return r ? sl::print(r.expressions) : "refus : " + r.error->toString();
}

// -- 1. Fichier d'exemples --------------------------------------------------------

struct Case {
    std::string name, expect, code, construct, content, printed;
    bool has_content = false, has_printed = false;
    int line = 0, column = 0;
    sl::Limits limits;
    sl::Level level = sl::Level::SL2;    // ligne "level"
    sl::Level needs = sl::Level::SL0;    // ligne "needs"
    bool has_needs = false;
    int file_line = 0;
};

static const sl::Level kLevels[] = {sl::Level::SL0, sl::Level::SL1, sl::Level::Query, sl::Level::SL2};

static std::vector<std::string> words(const std::string& s)
{
    std::vector<std::string> out;
    std::size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && s[i] == ' ') ++i;
        std::size_t j = i;
        while (j < s.size() && s[j] != ' ') ++j;
        if (j > i) out.push_back(s.substr(i, j - i));
        i = j;
    }
    return out;
}

/** Lit le fichier ; <problems> reçoit les lignes qui ne suivent pas le format. */
static std::vector<Case> readExamples(const std::string& path, std::vector<std::string>& problems)
{
    std::vector<Case> cases;
    std::ifstream in(path, std::ios::binary);
    if (!in) { problems.push_back("fichier illisible : " + path); return cases; }
    std::string l;
    int no = 0;
    auto bad = [&](const std::string& why) { problems.push_back("ligne " + std::to_string(no) + " : " + why); };
    auto append = [](std::string& to, bool& has, const std::string& line) {
        if (has) to += '\n';
        has = true;
        if (line.size() > 2) to += line.substr(2);
    };
    while (std::getline(in, l)) {
        ++no;
        if (l.empty() || l[0] == '#') continue;
        if (l.compare(0, 5, "case ") == 0) {
            Case c;
            c.name = l.substr(5);
            c.file_line = no;
            cases.push_back(c);
            continue;
        }
        if (cases.empty()) { bad("avant le premier cas"); continue; }
        Case& c = cases.back();
        if (l[0] == '|' && (l.size() == 1 || l[1] == ' ')) { append(c.content, c.has_content, l); continue; }
        if (l[0] == '>' && (l.size() == 1 || l[1] == ' ')) { append(c.printed, c.has_printed, l); continue; }
        const auto w = words(l);
        try {
        if (w[0] == "accept" && w.size() == 1) {
            c.expect = "accept";
        } else if (w[0] == "refuse" && (w.size() == 2 || w.size() == 3)) {
            c.expect = "refuse";
            c.code = w[1];
            if (w.size() == 3) c.construct = w[2];
        } else if (w[0] == "limits" && w.size() >= 2) {
            for (std::size_t i = 1; i < w.size(); ++i) {
                if (w[i].compare(0, 6, "depth=") == 0) c.limits.max_depth = std::stoul(w[i].substr(6));
                else if (w[i].compare(0, 6, "bytes=") == 0) c.limits.max_bytes = std::stoul(w[i].substr(6));
                else bad("borne inconnue " + w[i]);
            }
        } else if ((w[0] == "level" || w[0] == "needs") && w.size() == 2) {
            const auto level = sl::levelFromName(w[1]);
            if (!level) bad("niveau inconnu " + w[1]);
            else if (w[0] == "level") c.level = *level;
            else { c.needs = *level; c.has_needs = true; }
        } else if (w[0] == "at" && w.size() == 2 && w[1].find(':') != std::string::npos) {
            c.line = std::stoi(w[1]);
            c.column = std::stoi(w[1].substr(w[1].find(':') + 1));
        } else {
            bad("ligne non reconnue : " + l);
        }
        } catch (const std::exception&) {
            bad("nombre attendu : " + l);
        }
    }
    return cases;
}

static void test_examples()
{
    std::cout << "\n--- 1. Fichier d'exemples ---\n";
    std::vector<std::string> problems;
    const auto cases = readExamples(std::string(GAGENT_SOURCE_DIR) + "/tests/data/fipa-sl/examples.txt", problems);
    for (const auto& p : problems) std::cout << "    " << p << "\n";
    check(problems.empty(), "le fichier suit son format");

    std::set<std::string> names, codes, constructs;
    int accepted = 0, refused = 0;
    int accepted_at[4] = {0, 0, 0, 0}, refused_at[4] = {0, 0, 0, 0};
    for (const auto& c : cases) {
        const std::string label = c.name + " (ligne " + std::to_string(c.file_line) + ")";
        if (!names.insert(c.name).second || c.name.find(' ') != std::string::npos || !c.has_content ||
            c.expect.empty() || (c.expect == "refuse" && (c.has_printed || c.has_needs)) || c.needs > c.level) {
            check(false, label + " : cas mal formé ou nom en double");
            continue;
        }
        const auto r = sl::parse(c.content, c.level, c.limits);
        if (c.expect == "accept") {
            ++accepted;
            if (!r) { check(false, label + " : refusé, " + r.error->toString()); continue; }
            const std::string want = c.has_printed ? c.printed : c.content;
            const std::string got = sl::print(r.expressions);
            const auto again = sl::parse(got, c.level, c.has_printed ? sl::Limits() : c.limits);
            const bool stable = again && sl::print(again.expressions) == got && again.expressions == r.expressions;
            // Le niveau : accepté à partir de "needs", refusé (unsupported) en dessous.
            bool levels = sl::levelOf(r.expressions) == c.needs;
            for (int i = 0; i < 4; ++i) {
                const auto at = sl::parse(c.content, kLevels[i], c.limits);
                const auto on_tree = sl::check(r.expressions, kLevels[i]);
                if (kLevels[i] >= c.needs) {
                    ++accepted_at[i];
                    levels = levels && at.ok() && at.expressions == r.expressions && !on_tree;
                } else {
                    ++refused_at[i];
                    levels = levels && !at && at.error->code == "unsupported" && !at.error->construct.empty() &&
                             at.expressions.empty() && on_tree && on_tree->construct == at.error->construct;
                    if (!at) constructs.insert(at.error->construct);
                }
            }
            check(got == want && stable && levels, "accepté : " + label);
            if (got != want) std::cout << "    attendu '" << want << "'\n    obtenu  '" << got << "'\n";
            else if (!stable) std::cout << "    le texte imprimé ne se relit pas à l'identique\n";
            else if (!levels) std::cout << "    niveau : " << sl::levelName(sl::levelOf(r.expressions)) << ", attendu "
                                        << sl::levelName(c.needs) << "\n";
        } else {
            ++refused;
            if (r) { check(false, label + " : accepté, " + sl::print(r.expressions)); continue; }
            const auto& e = *r.error;
            codes.insert(e.code);
            if (!e.construct.empty()) constructs.insert(e.construct);
            const bool ok = e.code == c.code && e.construct == c.construct && r.expressions.empty() &&
                            !e.message.empty() && (c.line == 0 || (e.line == c.line && e.column == c.column));
            check(ok, "refusé  : " + label + " : " + e.toString());
            if (!ok) std::cout << "    attendu " << c.code << " " << c.construct << " en "
                               << c.line << ":" << c.column << "\n";
        }
    }
    check(accepted >= 150 && refused >= 180,
          std::to_string(accepted) + " cas acceptés, " + std::to_string(refused) + " refusés");
    for (int i = 0; i < 4; ++i)
        check(accepted_at[i] >= 60 && (refused_at[i] >= 30 || kLevels[i] == sl::Level::SL2),
              std::string("contenus bien formés relus au niveau ") + sl::levelName(kLevels[i]) + " : " +
              std::to_string(accepted_at[i]) + " acceptés, " + std::to_string(refused_at[i]) + " refusés");
    check(codes == std::set<std::string>({"syntax", "unsupported", "too-large", "too-deep"}),
          "les quatre codes de refus sont couverts");
    check(constructs == std::set<std::string>({"not", "and", "or", "=", "variable", "iota", "all", "any",
                                                "forall", "exists", "implies", "equiv", "feasible", "done",
                                                ";", "|", "B", "U", "I", "PG"}),
          "chaque construction propre à un niveau est couverte");
}

// -- 2. Arbre ---------------------------------------------------------------------

static void test_tree()
{
    std::cout << "\n--- 2. Arbre ---\n";
    const auto r = sl::parse("((on a \"b \\\"c\\\"\" 12 -1.5e3 20261219T101500000Z ?x)\n"
                             " (done (action (agent-identifier :name bob :addresses (sequence tcp://h:1 tcp://h:2))\n"
                             "               (move :from a :to (pos 1 2))))\n"
                             " door-open true (not (or p (= (iota ?y (q ?y)) (set 1 (sequence))))))");
    check(r.ok() && r.expressions.size() == 5, "cinq expressions lues");
    if (!r || r.expressions.size() != 5) return;
    const auto& on = r.expressions[0];
    check(on.kind == K::Atom && on.text == "on" && on.children.size() == 6 && on.isFormula() && !on.isTerm(),
          "prédicat : Atom, son symbole, ses termes");
    const auto& t = on.children;
    check(t[0].kind == K::Symbol && t[0].text == "a" && t[0].isTerm(), "mot : Symbol");
    check(t[1].kind == K::String && t[1].text == "b \"c\"", "chaîne : String, guillemets échappés décodés");
    check(t[2].kind == K::Integer && sl::asInteger(t[2]) == 12LL && sl::asNumber(t[2]) == 12.0, "entier : Integer, sa valeur");
    check(t[3].kind == K::Float && t[3].text == "-1.5e3" && sl::asNumber(t[3]) == -1500.0 && !sl::asInteger(t[3]),
          "flottant : Float, son texte et sa valeur");
    check(t[4].kind == K::DateTime && t[4].text == "20261219T101500000Z" && !sl::asNumber(t[4]), "date : DateTime");
    check(t[5].kind == K::Variable && t[5].text == "x", "variable : Variable, sans le ?");
    check(on.line == 1 && on.column == 2 && t[5].line == 1 && t[5].column == 48, "positions sur la première ligne");

    const auto& done = r.expressions[1];
    check(done.kind == K::Done && done.children.size() == 1 && done.children[0].kind == K::Action &&
          done.line == 2 && done.column == 2, "done : une action, position sur la deuxième ligne");
    const auto& act = done.children[0];
    const auto aid = sl::asAgent(act.children[0]);
    check(aid && aid->name == "bob" && aid->addresses == std::vector<std::string>({"tcp://h:1", "tcp://h:2"}),
          "agent-identifier : nom et adresses");
    const auto& move = act.children[1];
    check(move.kind == K::Function && move.text == "move" && move.names == std::vector<std::string>({"from", "to"}) &&
          move.param("from") && move.param("from")->text == "a" && move.param("to")->kind == K::Function &&
          move.param("to")->names.empty() && !move.param("via") && move.line == 3 && move.column == 16,
          "paramètres nommés : noms dans l'ordre, valeurs par param()");
    check(r.expressions[2].kind == K::Atom && r.expressions[2].children.empty() && r.expressions[3].kind == K::True,
          "symbole de proposition et true");
    const auto& neg = r.expressions[4];
    check(neg.kind == K::Not && neg.children[0].kind == K::Or && neg.children[0].children[1].kind == K::Equals,
          "not, or, = imbriqués");
    const auto& eq = neg.children[0].children[1];
    check(eq.children[0].kind == K::Iota && eq.children[0].isIdentifying() && eq.children[0].children[0].kind == K::Variable &&
          eq.children[0].children[1].kind == K::Atom && eq.children[1].kind == K::Set &&
          eq.children[1].children[1].kind == K::Sequence, "iota : terme et formule ; set et sequence");

    check(sl::asInteger(sl::parse("((v 0x1F))").expressions[0].children[0]) == 31LL &&
          sl::asInteger(sl::parse("((v -0xff))").expressions[0].children[0]) == -255LL &&
          sl::asInteger(sl::parse("((v +7))").expressions[0].children[0]) == 7LL, "entiers signés et hexadécimaux");
    const auto big = sl::parse("((v 99999999999999999999 .5 3. +1.0e+2))").expressions[0].children;
    check(!sl::asInteger(big[0]) && sl::asNumber(big[0]) == 1e20 && sl::asNumber(big[1]) == 0.5 &&
          sl::asNumber(big[2]) == 3.0 && sl::asNumber(big[3]) == 100.0, "entier hors de long long ; formes de flottants");
    check(!sl::asAgent(on) && !sl::asAgent(sl::function("agent-identifier", {sl::symbol("x")})),
          "asAgent : nullopt pour un autre terme");

    auto copy = r.expressions;
    check(copy == r.expressions, "copie égale");
    copy[0].line = 99;
    check(copy == r.expressions, "les positions ne comptent pas dans l'égalité");
    copy[0].children[0].text = "z";
    check(copy != r.expressions, "un terme changé : arbres différents");

    const auto e = sl::parse("((p a)\n   (forall ?x (q ?x)))", sl::Level::SL1);
    check(!e && e.error->code == "unsupported" && e.error->construct == "forall" && e.error->line == 2 &&
          e.error->column == 5 && e.expressions.empty(), "erreur : code, construction, ligne et colonne");
    same(e.error ? e.error->toString() : "",
         "unsupported forall, ligne 2, colonne 5 : quantificateur forall hors du niveau SL1",
         "erreur : son texte");

    // SL2
    const auto s = sl::parse("((forall ?x (implies (B ?x (p a)) (exists ?y (equiv q (U bob r)))))\n"
                             " (feasible (; (action a (f)) (| (action b (g)) (action c (h)))) (I a (PG b p)))\n"
                             " (done (action a (f)) q) (feasible (action a (f))))");
    check(s.ok() && s.expressions.size() == 4, "SL2 : quatre expressions lues");
    if (!s || s.expressions.size() != 4) return;
    const auto& fa = s.expressions[0];
    check(fa.kind == K::Forall && fa.isFormula() && !fa.isTerm() && fa.children.size() == 2 &&
          fa.children[0].kind == K::Variable && fa.children[0].text == "x" && fa.children[0].column == 10 &&
          fa.line == 1 && fa.column == 2, "forall : la variable, puis la formule");
    const auto& imp = fa.children[1];
    check(imp.kind == K::Implies && imp.children[0].kind == K::Believes && imp.children[0].children[0].kind == K::Variable &&
          imp.children[0].children[1].kind == K::Atom && imp.children[1].kind == K::Exists &&
          imp.children[1].children[1].kind == K::Equiv && imp.children[1].children[1].children[1].kind == K::Uncertain,
          "implies, B, exists, equiv, U imbriqués");
    const auto& fe = s.expressions[1];
    check(fe.kind == K::Feasible && fe.children.size() == 2 && fe.children[0].kind == K::ActionSequence &&
          fe.children[0].isTerm() && fe.children[0].isAction() && !fe.children[0].isFormula() &&
          fe.children[0].children[0].kind == K::Action && fe.children[0].children[1].kind == K::ActionAlternative &&
          fe.children[1].kind == K::Intends && fe.children[1].children[1].kind == K::PersistentGoal &&
          fe.line == 2 && fe.children[0].column == 12, "feasible : suite et choix d'actions, puis I et PG");
    check(s.expressions[2].kind == K::Done && s.expressions[2].children.size() == 2 &&
          s.expressions[2].children[1].kind == K::Atom && s.expressions[3].kind == K::Feasible &&
          s.expressions[3].children.size() == 1 && s.expressions[3].children[0].isAction(),
          "done suivi d'une formule ; feasible sans formule");
    const auto m = sl::parse("((= (- 3 1) 2))");
    check(m.ok() && m.expressions[0].children[0].kind == K::Function && m.expressions[0].children[0].text == "-",
          "(- 3 1) : terme fonctionnel de symbole -");
}

// -- 3. Constructeurs et imprimeur --------------------------------------------------

static void test_build()
{
    std::cout << "\n--- 3. Constructeurs et imprimeur ---\n";
    using namespace sl;
    same(print(atom("on", {symbol("a"), string("big table"), integer(-3), real(1.5), variable("x")})),
         "(on a \"big table\" -3 1.5 ?x)", "prédicat et constantes");
    same(print(real(2)) + " " + print(real(0.1)) + " " + print(real(-1e300)) + " " + print(real(1.0 / 3)),
         "2.0 0.1 -1e+300 0.3333333333333333", "flottants : toujours relus comme des flottants, sans perte");
    check(asNumber(real(1.0 / 3)) == 1.0 / 3 && sl::parse("((v " + print(real(-1e300)) + "))").ok(), "flottant relu : même valeur");
    same(print(integer(std::numeric_limits<long long>::min())), "-9223372036854775808", "plus petit entier");
    check(asInteger(integer(std::numeric_limits<long long>::min())) == std::numeric_limits<long long>::min(), "et sa valeur relue");
    same(print(function("point", {{"x", integer(1)}, {"y", integer(2)}})), "(point :x 1 :y 2)", "paramètres nommés");
    same(print(function("f")) + print(set()) + print(sequence({symbol("a")})), "(f)(set)(sequence a)", "terme sans argument, ensembles");
    AgentIdentifier bob("bob");
    bob.addresses = {"tcp://h:1"};
    same(print(action(agent(bob), function("open", {symbol("door")}))),
         "(action (agent-identifier :name bob :addresses (sequence tcp://h:1)) (open door))", "action et agent");
    check(asAgent(agent(bob)) && asAgent(agent(bob))->name == "bob" && asAgent(agent(bob))->addresses == bob.addresses,
          "agent : aller et retour");
    same(print(conjunction(disjunction(atom("p"), negation(atom("q"))), truth(false))), "(and (or p (not q)) false)", "connecteurs");
    same(print(done(action(symbol("bob"), function("f")))) + print(result(function("f"), integer(1))),
         "(done (action bob (f)))(result (f) 1)", "done et result");
    same(print(equals(iota(variable("x"), atom("p", {variable("x")})), symbol("a"))) +
         print(any(variable("x"), atom("p"))), "(= (iota ?x (p ?x)) a)(any ?x p)", "iota, any, =");
    same(print(std::vector<Node>{atom("p", {symbol("a")}), atom("q")}), "((p a) q)", "contenu : entre parenthèses");
    const Node f = action(symbol("a"), function("f")), g = action(symbol("b"), function("g"));
    same(print(implies(atom("p"), equiv(atom("q"), truth(true)))), "(implies p (equiv q true))", "implies, equiv");
    same(print(forall(variable("x"), exists(variable("y"), atom("p", {variable("x"), variable("y")})))),
         "(forall ?x (exists ?y (p ?x ?y)))", "forall, exists");
    same(print(believes(symbol("bob"), uncertain(symbol("al"), atom("p")))) +
         print(intends(agent(AgentIdentifier("bob")), persistentGoal(variable("a"), atom("q")))),
         "(B bob (U al p))(I (agent-identifier :name bob) (PG ?a q))", "B, U, I, PG");
    same(print(feasible(f)) + print(feasible(f, atom("p"))) + print(done(g, negation(atom("p")))),
         "(feasible (action a (f)))(feasible (action a (f)) p)(done (action b (g)) (not p))",
         "feasible, done suivi d'une formule");
    same(print(actionSequence(f, actionAlternative(g, f))), "(; (action a (f)) (| (action b (g)) (action a (f))))",
         "suite et choix d'actions");
    same(print(function("-", {integer(3), integer(1)})) + print(function("+", {integer(3), integer(1)})),
         "(\"-\" 3 1)(+ 3 1)", "symbole - : entre guillemets, ce n'est pas un mot");

    // Ce qui ne peut pas s'écrire nu est mis entre guillemets, et se relit.
    same(print(atom("p", {symbol("two words"), symbol("12"), symbol(""), symbol("-a"), symbol("?x"), symbol("a(b")})),
         "(p \"two words\" \"12\" \"\" \"-a\" \"?x\" \"a(b\")", "symbole qui n'est pas un mot : entre guillemets");
    same(print(atom("and", {symbol("and")})) + print(function("set", {symbol("a")})) + print(atom("B")),
         "(\"and\" and)(\"set\" a)\"B\"", "mot réservé en tête : entre guillemets");
    same(print(string("a\\")) + print(string("a\\\"b")) + print(string("")), "#2\"a\\\"a\\\\\"b\"\"\"",
         "chaîne finissant par \\ : à longueur");
    check(isWord("a") && isWord("tcp://h:1") && isWord("+") && isWord("a\"b") && !isWord("") && !isWord("a b") &&
          !isWord("1a") && !isWord("-a") && !isWord("+1") && !isWord(".5") && !isWord("?x") && !isWord(":p") &&
          !isWord("#a") && !isWord("\"a") && !isWord("a)") && !isWord("a\tb"), "isWord");

    // Tout arbre construit s'imprime, se relit et se réimprime à l'identique.
    const std::vector<Node> built = {
        atom("p", {symbol("two words"), string("x\\"), string("q\"\\\"\\"), symbol("a\\"), real(1e-7), integer(0)}),
        atom("or", {function("not", {symbol("true")})}), atom("a b"), atom("true"),
        action(agent(AgentIdentifier("alice smith")), function("go", {{"to", string("")}})),
        all(sequence({variable("x"), variable("y")}), conjunction(atom("p", {variable("x")}), truth(true))),
        forall(variable("x"), implies(believes(variable("x"), atom("forall")), feasible(actionSequence(f, g), atom("B")))),
        actionAlternative(f, actionSequence(g, f)), done(f, exists(variable("y"), equiv(atom("p"), truth(false)))),
        atom("p", {function("-", {real(-1.5)}), function("forall", {symbol("B"), symbol(";")}), actionSequence(f, g)}),
        intends(function("-"), persistentGoal(symbol("|"), uncertain(string("U"), atom(";")))),
    };
    const std::string text = print(built);
    const auto back = sl::parse(text);
    check(back.ok() && print(back.expressions) == text, "arbres construits : imprimés, relus, réimprimés à l'identique");
    if (!back) std::cout << "    " << text << "\n    " << back.error->toString() << "\n";
    check(back.ok() && back.expressions[0].children[1].text == "x\\" && back.expressions[0].children[2].text == "q\"\\\"\\" &&
          back.expressions[0].children[3].text == "a\\" && back.expressions[2].text == "a b" &&
          back.expressions[3].kind == K::Atom, "et les valeurs sont les mêmes");

    int refused = 0;
    try { real(std::numeric_limits<double>::infinity()); } catch (const std::invalid_argument&) { ++refused; }
    try { real(std::numeric_limits<double>::quiet_NaN()); } catch (const std::invalid_argument&) { ++refused; }
    try { variable(""); } catch (const std::invalid_argument&) { ++refused; }
    try { variable("a b"); } catch (const std::invalid_argument&) { ++refused; }
    try { function("f", {{"x y", integer(1)}}); } catch (const std::invalid_argument&) { ++refused; }
    try { function("f", {{"x", integer(1)}, {"x", integer(2)}}); } catch (const std::invalid_argument&) { ++refused; }
    check(refused == 6, "constructeurs : nombre non fini, nom de variable ou de paramètre impossible refusés");
}

// -- 4. Bornes et texte hostile -----------------------------------------------------

static void test_limits()
{
    std::cout << "\n--- 4. Bornes et texte hostile ---\n";
    const std::string head = "((p \"", tail = "\"))";
    const std::string full = head + std::string(65536 - head.size() - tail.size(), 'x') + tail;
    check(full.size() == 65536 && refusal(full).empty(), "65536 octets : accepté");
    check(refusal(full + " ") == "too-large", "65537 octets : too-large");
    sl::Limits wide;
    wide.max_bytes = 1 << 20;
    check(refusal(full + " ", wide).empty(), "borne relevée : accepté");

    std::string open_nots = "(", open_terms = "((p ";
    for (int i = 0; i < 12000; ++i) { open_nots += "(not "; open_terms += "(f "; }
    check(refusal(open_nots) == "too-deep" && refusal(open_terms) == "too-deep",
          "12000 formules ou termes imbriqués : too-deep, pas de débordement de pile");
    check(refusal(std::string(60000, '(')) == "syntax", "60000 parenthèses ouvrantes : refusé dès la troisième");
    std::string nots = "(";
    for (int i = 0; i < 100; ++i) nots += "(not ";
    check(refusal(nots + "p" + std::string(101, ')')) == "too-deep", "cent not imbriqués : too-deep");
    sl::Limits deep;
    deep.max_depth = 200;
    check(refusal(nots + "p" + std::string(101, ')'), deep).empty(), "borne relevée : accepté");
    sl::Limits none;
    none.max_depth = 0;
    check(refusal("(p)", none) == "too-deep" && refusal("", none) == "syntax", "profondeur 0 : tout contenu est refusé");
    none.max_bytes = 0;
    check(refusal("(p)", none) == "too-large" && refusal("", none) == "syntax", "taille 0 : de même");

    check(refusal("((p #99999999999999999999999999\"a))") == "syntax" && refusal("((p #4294967296\"a))") == "syntax" &&
          refusal("((p #18446744073709551615\"a))") == "syntax", "chaîne à longueur démesurée : refusée sans allocation");
    check(refusal("((p " + std::string(60000, '9') + "))").empty(), "entier de 60000 chiffres : accepté tel quel");
    check(refusal(std::string("((p a\x01" "b))")) == "syntax" && refusal(std::string("((p a))\0", 8)) == "syntax" &&
          refusal(std::string("((p \0))", 7)) == "syntax", "caractère de contrôle ou nul hors d'une chaîne : refusé");
    const auto nul = sl::parse(std::string("((p \"a\0b\x01\"))", 12));
    check(nul.ok() && nul.expressions[0].children[0].text == std::string("a\0b\x01", 4) &&
          sl::print(nul.expressions) == std::string("((p \"a\0b\x01\"))", 12), "dans une chaîne : gardés");
    same(reprint("((p a)\r\n\t(q b))\r\n"), "((p a) (q b))", "CR, LF et tabulation : des espaces");
    const auto pos = sl::parse("((p a)\r\n (q -))");
    check(!pos && pos.error->line == 2 && pos.error->column == 5, "position après CR LF");
    const auto utf = sl::parse("((é \"é\" -))");
    check(!utf && utf.error->line == 1 && utf.error->column == 11, "colonne comptée en octets");
    check(refusal("\xff\xfe") == "syntax" && refusal("((\xff\xfe \xc3))").empty(), "octets hors UTF-8 : un mot comme un autre");
    check(refusal(std::string(1000, ')')) == "syntax" && refusal("((p a))" + std::string(1000, ')')) == "syntax",
          "parenthèses fermantes en trop");
}

// -- 4b. Niveaux --------------------------------------------------------------------

static void test_levels()
{
    std::cout << "\n--- 4b. Niveaux ---\n";
    using namespace sl;
    check(std::string(levelName(Level::SL0)) + levelName(Level::SL1) + levelName(Level::Query) + levelName(Level::SL2) ==
          "SL0SL1querySL2" && levelFromName("SL1") == Level::SL1 && levelFromName("query") == Level::Query &&
          !levelFromName("sl1") && !levelFromName(""), "noms des niveaux");
    check(Level::SL0 < Level::SL1 && Level::SL1 < Level::Query && Level::Query < Level::SL2, "du plus étroit au plus large");

    const Node p = atom("p", {symbol("a")});
    const Node act = action(symbol("bob"), function("f"));
    check(levelOf(p) == Level::SL0 && levelOf(done(act)) == Level::SL0 && levelOf(result(act, integer(1))) == Level::SL0 &&
          levelOf(negation(p)) == Level::SL1 && levelOf(disjunction(p, p)) == Level::SL1 &&
          levelOf(atom("p", {variable("x")})) == Level::Query && levelOf(equals(symbol("a"), symbol("b"))) == Level::Query &&
          levelOf(any(symbol("a"), p)) == Level::Query && levelOf(implies(p, p)) == Level::SL2 &&
          levelOf(done(act, p)) == Level::SL2 && levelOf(feasible(act)) == Level::SL2 &&
          levelOf(atom("q", {actionSequence(act, act)})) == Level::SL2 && levelOf(believes(symbol("a"), p)) == Level::SL2,
          "levelOf : le plus petit niveau d'un arbre");
    check(levelOf(std::vector<Node>{p, negation(p)}) == Level::SL1 && levelOf(std::vector<Node>{}) == Level::SL0 &&
          levelOf(std::vector<Node>{negation(p), forall(variable("x"), p), p}) == Level::SL2, "levelOf : un contenu");

    const Node deep = conjunction(p, negation(exists(variable("x"), atom("q", {variable("x")}))));
    check(!check(deep, Level::SL2), "check : rien au-dessus de SL2");
    const auto a0 = check(deep, Level::SL0), a1 = check(deep, Level::SL1), aq = check(deep, Level::Query);
    check(a0 && a0->code == "unsupported" && a0->construct == "and" && a1 && a1->construct == "exists" &&
          aq && aq->construct == "exists", "check : la première construction au-dessus du niveau");
    same(aq ? aq->toString() : "", "unsupported exists, ligne 1, colonne 1 : quantificateur exists hors du niveau query",
         "check sur un arbre construit : pas de position");
    const auto v = check(std::vector<Node>{p, atom("q", {variable("long-name")})}, Level::SL1);
    same(v ? v->construct + " / " + v->message : "", "variable / variable ?long-name hors du niveau SL1", "check : une variable");

    // À la lecture : la position du mot, et l'erreur de syntaxe d'abord.
    const auto r = sl::parse("((p a)\n\t( and p (B bob q)))", Level::SL0);
    check(!r && r.error->construct == "and" && r.error->line == 2 && r.error->column == 4, "lecture au niveau SL0 : and, en 2:4");
    const auto r1 = sl::parse("((p a)\n\t( and p (B bob q)))", Level::SL1);
    check(!r1 && r1.error->construct == "B" && r1.error->line == 2 && r1.error->column == 11, "au niveau SL1 : B, en 2:11");
    check(sl::parse("((p a)\n\t( and p (B bob q)))", Level::SL2).ok() && sl::parse("((p a)\n\t( and p (B bob q)))").ok(),
          "au niveau SL2, et sans niveau : accepté");
    const auto syn = sl::parse("((not p)", Level::SL0);
    check(!syn && syn.error->code == "syntax", "mal formé et au-dessus du niveau : syntax");
    Limits small;
    small.max_bytes = 4;
    check(sl::parse("((not p))", Level::SL0, small).error->code == "too-large", "trop long et au-dessus du niveau : too-large");
    const auto var = sl::parse("((p \"?y\" ?x))", Level::SL1);
    check(!var && var.error->construct == "variable" && var.error->column == 10, "variable : sa position");
}

// -- 4c. Plusieurs threads -----------------------------------------------------------

static void test_threads()
{
    std::cout << "\n--- 4c. Plusieurs threads ---\n";
    const std::vector<std::string> texts = {
        "((forall ?x (implies (B ?x (p \"a b\" #2\"c\\)) (exists ?y (q ?x ?y)))))",
        "((= (all ?x (on ?x table)) (set a b (sequence 1 2.5 -0x1F))))",
        "((done (; (action a (f :x 1)) (| (action b (g)) (action c (h)))) (not p)))",
        "((p (f a)",                      // parenthèse manquante
        "((forall x (p x)))",             // mot à la place de la variable
        "((p (agent-identifier :name alice :addresses (sequence tcp://h:1))) (feasible (action a (f))))",
    };
    std::vector<std::string> want;
    for (const auto& t : texts) want.push_back(reprint(t));
    const int threads = 8, rounds = 200;
    std::vector<int> wrong(threads, 0);
    std::vector<std::thread> pool;
    for (int i = 0; i < threads; ++i)
        pool.emplace_back([&, i] {
            for (int k = 0; k < rounds; ++k) {
                const std::size_t n = static_cast<std::size_t>(i + k) % texts.size();
                if (reprint(texts[n]) != want[n]) ++wrong[i];
                if (sl::parse(texts[n], sl::Level::SL1).ok()) ++wrong[i];   // aucun n'est du SL1
            }
        });
    for (auto& t : pool) t.join();
    int total = 0;
    for (int w : wrong) total += w;
    check(total == 0, "huit threads lisent en même temps : mêmes résultats qu'un seul");
    check(want[3].find("refus : syntax") == 0 && want[4].find("refus : syntax") == 0 && want[0][0] == '(',
          "et ces résultats sont ceux attendus");
}

// -- 5. Aides du protocole Query -------------------------------------------------------

static void test_query_helpers()
{
    std::cout << "\n--- 5. Aides pour Query ---\n";
    using namespace sl;
    const Node open = atom("open", {symbol("door")});
    same(queryIf(open), "((open door))", "query-if : la proposition");
    same(answerIf(open, true), "((open door))", "réponse vraie : la proposition");
    same(answerIf(open, false), "((not (open door)))", "réponse fausse : sa négation");
    check(readAnswerIf("((open door))", open) == true && readAnswerIf(" ( (not (open   door)) ) ", open) == false,
          "réponse lue, quels que soient les espaces");
    check(!readAnswerIf("((open window))", open) && !readAnswerIf("((open door) (p))", open) &&
          !readAnswerIf("true", open) && !readAnswerIf("((B a (open door)))", open),
          "autre proposition, plusieurs expressions ou contenu invalide : nullopt");
    check(readAnswerIf("((not (open door)))", negation(open)) == true && readAnswerIf("((open door))", negation(open)) == false,
          "question niée : (not p) la confirme, p la dément");
    same(queryIf(atom("door-open")), "(door-open)", "symbole de proposition");

    const Node on = all(variable("x"), atom("on", {variable("x"), symbol("table")}));
    same(queryRef(on), "((all ?x (on ?x table)))", "query-ref : l'expression référentielle");
    same(answerRef(on, set({symbol("a"), symbol("b")})), "((= (all ?x (on ?x table)) (set a b)))", "réponse : = et la valeur");
    const auto a = readAnswerRef("((= (all ?x (on ?x table)) (set a b)))");
    check(a && a->expression == on && a->value.kind == K::Set && a->value.children.size() == 2 &&
          a->value.children[1].text == "b", "réponse lue : l'expression et sa valeur");
    const auto one = readAnswerRef(answerRef(iota(variable("x"), atom("age", {symbol("ann"), variable("x")})), integer(42)));
    check(one && one->expression.kind == K::Iota && asInteger(one->value) == 42LL, "iota : une valeur");
    check(!readAnswerRef("((= a b))") && !readAnswerRef("((p a))") && !readAnswerRef("(= (all ?x p) a)") &&
          !readAnswerRef("((= (all ?x p) a) (q))") && !readAnswerRef("((= (all ?x p)") ,
          "autre forme : nullopt");
    const auto q = single("((all ?x (on ?x table)))");
    check(q && q->isIdentifying() && *q == on && !single("(p q)") && !single("((forall x (p x)))") &&
          single("((forall ?x (p ?x)))") == forall(variable("x"), atom("p", {variable("x")})),
          "single : la seule expression d'un contenu");
    sl::Limits tight;
    tight.max_depth = 2;
    check(!single("((all ?x (on ?x table)))", tight) && !readAnswerRef("((= (all ?x p) a))", tight) &&
          !readAnswerIf("((not (open door)))", open, tight), "les bornes s'appliquent aux lectures");
}

// -- 6. Dans un message ACL, et registre --------------------------------------------------

static void test_acl_and_registry()
{
    std::cout << "\n--- 6. Message ACL et registre ---\n";
    int n = 0;
    for (const std::string content : {
             "((= (all ?x (on ?x table)) (set a b)))",
             "((say \"he said \\\"hi\\\"\" \"C:\\dir\\\\x\" #2\"a\\))",
             "((say \"line one\nline two\ttab\"))",
             "((action (agent-identifier :name bob :addresses (sequence tcp://h:1)) (move :from a :to b)))"}) {
        ACLMessage m(P::QUERY_REF);
        m.setSender(AgentIdentifier{"alice"});
        m.addReceiver(AgentIdentifier{"bob"});
        m.setLanguage(sl::FIPA_SL);
        m.setContent(content);
        const auto back = ACLMessage::parse(m.toString());
        check(back && back->getContent() == content && back->getLanguage() == "fipa-sl" && sl::parse(back->getContent()).ok(),
              "aller et retour dans un message ACL, contenu " + std::to_string(++n));
    }

    messaging::ContentLanguages r;
    r.add(sl::language());
    check(r.has("fipa-sl") && r.names() == std::vector<std::string>({"fipa-sl"}), "langue enregistrée sous fipa-sl");
    ACLMessage m(P::QUERY_IF);
    m.setLanguage("fipa-sl");
    m.setContent("((p a))");
    check(!r.problem(m), "contenu valide : compris");
    m.setContent("((B bob (p a)))");
    check(!r.problem(m), "toute la langue est comprise : opérateur modal");
    m.setContent("((B bob (p a))");
    same(r.problem(m).value_or(""), "(invalid-content syntax, ligne 1, colonne 15 : parenthèse fermante manquante)",
         "contenu mal formé : la raison");
    m.setContent("");
    same(r.problem(m).value_or(""), "(invalid-content syntax, ligne 1, colonne 1 : contenu vide : (expression ...) attendu)",
         "contenu vide : refusé");

    messaging::ContentLanguages narrow, sl0;
    narrow.add(sl::language(sl::Level::Query));
    sl0.add(std::make_shared<sl::Language>(sl::Level::SL0));
    m.setContent("((B bob (p a)))");
    same(narrow.problem(m).value_or(""),
         "(invalid-content unsupported B, ligne 1, colonne 3 : opérateur modal B hors du niveau query)",
         "niveau choisi à l'enregistrement : au-dessus, la raison");
    m.setContent("((= (all ?x (p ?x)) (set a)))");
    check(!narrow.problem(m), "niveau query : ce que lisait gAgent 3.6.0");
    same(sl0.problem(m).value_or(""), "(invalid-content unsupported =, ligne 1, colonne 3 : égalité = hors du niveau SL0)",
         "niveau SL0 : l'égalité est refusée");
    sl::Limits two;
    two.max_depth = 2;
    messaging::ContentLanguages both;
    both.add(sl::language(sl::Level::SL1, two));
    m.setContent("((not p))");
    check(!both.problem(m), "niveau et bornes ensemble : accepté");
    m.setContent("((not (p a)))");
    same(both.problem(m).value_or(""), "(invalid-content too-deep, ligne 1, colonne 7 : plus de 2 parenthèses imbriquées)",
         "niveau et bornes ensemble : trop profond");
    m.setContent("((B bob (p a)))");
    m.setLanguage("");
    check(!r.problem(m), "sans :language : rien n'est vérifié");

    // Les noms des profils de la norme désignent la même langue.
    m.setContent("((p a))");
    bool profiles = true;
    for (const char* name : {"fipa-sl0", "fipa-sl1", "fipa-sl2"}) {
        m.setLanguage(name);
        profiles = profiles && !r.problem(m) && r.has(name);
    }
    check(profiles && r.names() == std::vector<std::string>({"fipa-sl"}),
          "fipa-sl0, fipa-sl1 et fipa-sl2 reconnus, sans être publiés comme des langues à part");
    m.setLanguage("fipa-sl0");
    check(!sl0.problem(m), "registre SL0 : fipa-sl0 reconnu");
    m.setLanguage("fipa-sl2");
    same(sl0.problem(m).value_or(""), "(unsupported-language fipa-sl2)",
         "registre SL0 : fipa-sl2 est au-dessus de son niveau");
    m.setLanguage("fipa-sl3");
    same(r.problem(m).value_or(""), "(unsupported-language fipa-sl3)", "autre nom : langue inconnue");

    sl::Limits small;
    small.max_bytes = 8;
    messaging::ContentLanguages tight;
    tight.add(std::make_shared<sl::Language>(small));
    m.setLanguage("fipa-sl");
    m.setContent("((p abc))");
    same(tight.problem(m).value_or(""), "(invalid-content too-large, ligne 1, colonne 1 : contenu de 9 octets, plus de 8)",
         "bornes choisies à l'enregistrement");
}

// -- 7. De bout en bout : Query en fipa-sl ----------------------------------------------

struct Node_ : Agent {
    std::function<void(Agent*)> s;
    Node_(const std::string& name, std::function<void(Agent*)> f) : s(std::move(f)) { setAgentName(name); }
    void setup() override { s(this); }
};
static std::string at()
{
    return "@" + std::to_string(time::toMicros(time::currentClock().now()) / 1000) + " ";
}
static void simulate(std::vector<Node_*> nodes)
{
    SimExecutor::Options o;
    o.seed = 3;
    o.default_link.delay = laws::constant(10ms);
    SimExecutor sim(o);
    for (auto* n : nodes) sim.add(*n);
    sim.runUntil(time::fromMicros(20'000'000));
}

struct Ask : QueryInitiator {
    std::string& log; std::string lang;
    Ask(Agent* a, std::string& l, P kind, const std::string& q, std::string language)
        : QueryInitiator(a, "alice", "bob", kind, q, "", 5000), log(l), lang(std::move(language)) {}
    void prepareRequest(ACLMessage& q) override { q.setLanguage(lang); }
    void handleInform(const ACLMessage& m) override { log += m.getContent() + "[" + m.getLanguage() + "]" + at(); }
    void handleRefuse(const ACLMessage& m) override { log += "refus " + m.getContent() + at(); }
    void handleNotUnderstood(const ACLMessage& m) override { log += m.getContent() + "[" + m.getLanguage() + "]" + at(); }
    void handleTimeout() override { log += "échéance" + at(); }
};

/** Connaît les blocs posés sur la table, et l'état de la porte. */
struct Answer : QueryParticipant {
    int seen = 0;
    explicit Answer(Agent* a) : QueryParticipant(a, "bob", 0) {}
    ACLMessage handleQuery(const ACLMessage& q) override {
        ++seen;
        const auto e = sl::single(q.getContent());
        if (!e) return answer(q, "libre");   // langue non enregistrée : texte libre
        if (q.getPerformative() == P::QUERY_IF)
            return answer(q, sl::answerIf(*e, *e == sl::atom("open", {sl::symbol("door")})));
        if (e->kind == K::All && e->children[1].text == "on")
            return answer(q, sl::answerRef(*e, sl::set({sl::symbol("a"), sl::symbol("b")})));
        return q.createReply(P::REFUSE);
    }
};

static std::string ask(P kind, const std::string& q, int& seen, const std::string& lang = "fipa-sl",
                       bool registered = true, sl::Level level = sl::Level::SL2)
{
    std::string log;
    Answer* b = nullptr;
    Node_ alice("alice", [&](Agent* a) { a->addBehaviour(new Ask(a, log, kind, q, lang)); });
    Node_ bob("bob", [&](Agent* a) {
        if (registered) a->languages().add(level == sl::Level::SL2 ? sl::language() : sl::language(level));
        a->addBehaviour(b = new Answer(a));
    });
    simulate({&alice, &bob});
    seen = b->seen;
    return log;
}

static void test_end_to_end()
{
    std::cout << "\n--- 7. Query en fipa-sl, de bout en bout ---\n";
    int seen = -1;
    const sl::Node on = sl::all(sl::variable("x"), sl::atom("on", {sl::variable("x"), sl::symbol("table")}));
    const std::string got = ask(P::QUERY_REF, sl::queryRef(on), seen);
    same(got, "((= (all ?x (on ?x table)) (set a b)))[fipa-sl]@20 ", "query-ref valide : la réponse, en fipa-sl");
    const auto a = sl::readAnswerRef(got.substr(0, got.find('[')));
    check(seen == 1 && a && a->expression == on && a->value == sl::set({sl::symbol("a"), sl::symbol("b")}),
          "réponse lue par readAnswerRef");

    const sl::Node open = sl::atom("open", {sl::symbol("door")});
    same(ask(P::QUERY_IF, sl::queryIf(open), seen), "((open door))[fipa-sl]@20 ", "query-if : vrai");
    same(ask(P::QUERY_IF, "((open window))", seen), "((not (open window)))[fipa-sl]@20 ", "query-if : faux");
    same(ask(P::QUERY_REF, "((iota ?x (p ?x)))", seen), "refus @20 ", "question valide que l'agent refuse : son code décide");
    check(seen == 1, "handleQuery() est appelée");

    same(ask(P::QUERY_IF, "((forall ?x (open ?x)))", seen), "((not (forall ?x (open ?x))))[fipa-sl]@20 ",
         "forall : compris, la réponse");
    check(seen == 1, "handleQuery() est appelée");
    same(ask(P::QUERY_IF, "((forall ?x (open ?x)))", seen, "fipa-sl", true, sl::Level::Query),
         "(invalid-content unsupported forall, ligne 1, colonne 3 : quantificateur forall hors du niveau query)[]@20 ",
         "forall, agent au niveau query : not-understood");
    check(seen == 0, "handleQuery() n'est pas appelée");
    same(ask(P::QUERY_IF, "((B alice (open door)))", seen, "fipa-sl", true, sl::Level::SL1),
         "(invalid-content unsupported B, ligne 1, colonne 3 : opérateur modal B hors du niveau SL1)[]@20 ",
         "opérateur modal, agent au niveau SL1 : not-understood");
    same(ask(P::QUERY_IF, "((forall x (open x)))", seen),
         "(invalid-content syntax, ligne 1, colonne 10 : forall attend une variable et une formule)[]@20 ",
         "forall mal formé : not-understood");
    same(ask(P::QUERY_REF, "((all ?x (on ?x table))", seen),
         "(invalid-content syntax, ligne 1, colonne 24 : parenthèse fermante manquante)[]@20 ",
         "parenthèse manquante : not-understood");
    check(ask(P::QUERY_REF, "(all ?x (on ?x table))", seen)
              .find("(invalid-content syntax, ligne 1, colonne 2 : mot réservé all hors de sa parenthèse") == 0,
          "parenthèses extérieures oubliées : not-understood");
    std::string deep = "((all ?x ";
    for (int i = 0; i < 100; ++i) deep += "(not ";
    same(ask(P::QUERY_REF, deep + "p" + std::string(102, ')'), seen),
         "(invalid-content too-deep, ligne 1, colonne 320 : plus de 64 parenthèses imbriquées)[]@20 ",
         "trop profond : not-understood");
    check(seen == 0, "aucun de ces contenus n'atteint handleQuery()");

    same(ask(P::QUERY_REF, "(x)", seen, "scheme"), "(unsupported-language scheme)[]@20 ", "autre langue : not-understood");
    same(ask(P::QUERY_IF, "la porte est-elle ouverte ?", seen, ""), "libre[]@20 ", "sans :language : transmise");
    same(ask(P::QUERY_IF, "la porte est-elle ouverte ?", seen, "fipa-sl", false), "libre[fipa-sl]@20 ",
         "langue non enregistrée : un texte libre étiqueté fipa-sl passe comme avant");
    check(seen == 1, "handleQuery() est appelée");
}

int main()
{
    std::cout << "=== test_fipa_sl ===\n";
    test_examples();
    test_tree();
    test_build();
    test_limits();
    test_levels();
    test_threads();
    test_query_helpers();
    test_acl_and_registry();
    test_end_to_end();
    std::cout << "\n=== " << g_ok << " OK, " << g_fail << " FAIL ===\n";
    return g_fail == 0 ? 0 : 1;
}
