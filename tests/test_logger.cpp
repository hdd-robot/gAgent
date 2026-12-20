/*
 * test_logger.cpp - Journal JSON : enveloppe, valeurs typées, fichiers par
 *                   processus, contenus entiers, secrets, identifiant des messages
 *
 *   1. enveloppe fixe (schema, ts, mono_us, seq, agent, pid, level, event),
 *      valeurs typées, contexte, champs en conflit avec l'enveloppe
 *   2. JSON inactif : LOG_JSON ne calcule aucun champ
 *   3. Logger::hideSecret() : journal JSON et journal texte
 *   4. LOG_WARNING / LOG_ERROR / LOG_CRITICAL : une ligne JSON "log"
 *   5. un fichier par processus (dossier), écrit sans tampon ; contenu de
 *      plus de 64 Kio écrit à part ; fichier unique : contenu entier
 *   6. X-gagent-msg-id : aller-retour du texte ACL, message sans identifiant
 *   7. envoi et réception par ZeroMQ : même "msg", contenu non coupé
 *   8. file d'envoi pleine : une seule ligne acl_drop, qui nomme le message
 *   9. GAGENT_RUN : champ de contexte "run" de toutes les lignes
 */

#include <gagent/messaging/ACLMessage.hpp>
#include <gagent/messaging/AclMQ.hpp>
#include <gagent/utils/Logger.hpp>

#include <nlohmann/json.hpp>

#include <cerrno>
#include <clocale>
#include <csignal>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

using namespace gagent;
using namespace gagent::messaging;
namespace fs = std::filesystem;

static int g_failed = 0;

static void check(bool ok, const std::string& what)
{
    std::cout << "  [" << (ok ? "OK  " : "FAIL") << "] " << what << "\n";
    if (!ok) ++g_failed;
}

static bool has(const std::string& text, const std::string& part)
{
    return text.find(part) != std::string::npos;
}

static std::string slurp(const fs::path& p)
{
    std::ifstream f(p, std::ios::binary);
    std::ostringstream s;
    s << f.rdbuf();
    return s.str();
}

static std::vector<std::string> linesOf(const std::string& text)
{
    std::vector<std::string> out;
    std::istringstream in(text);
    for (std::string l; std::getline(in, l);) out.push_back(l);
    return out;
}

/** Les lignes JSON écrites par `body`. */
template <class F>
static std::string captured(F body)
{
    std::ostringstream out;
    Logger::getInstance().setJsonSink(&out);
    body();
    Logger::getInstance().setJsonSink(nullptr);
    return out.str();
}

/** Vrai si chaque ligne de `text` est un objet JSON, en UTF-8 valide. */
static bool validJson(const std::string& text)
{
    auto lines = linesOf(text);
    if (lines.empty()) return false;
    for (const auto& l : lines) {
        auto j = nlohmann::json::parse(l, nullptr, false);
        if (!j.is_object()) return false;
    }
    return true;
}

static const char* ENVELOPE =
    R"(\{"schema":1,"ts":"\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d\.\d{3}Z","mono_us":\d+,"seq":\d+,)";

// -- 1. Enveloppe et valeurs typées --------------------------------------------

static void test_envelope()
{
    std::cout << "\n--- 1. Enveloppe, valeurs typées, contexte ---\n";

    std::string t = captured([] {
        LOG_JSON("un", {"to", "bob"}, {"size", std::size_t{1024}}, {"ok", true},
                 {"ratio", 0.5}, {"neg", -3}, LogField::raw("args", "{\"x\":[1,2]}"),
                 {"texte", "a\"b\\c\nd"},
                 LogField::ifSet("absent", ""), LogField::ifSet("present", "oui"));
        LOG_JSON_WARNING("deux", {"subject", "alice"}, {"pid", 7}, {"level", "x"}, {"agent", "zoe"});
        LOG_JSON_ERROR("trois");
    });
    auto l = linesOf(t);
    check(l.size() == 3, "trois lignes");
    if (l.size() != 3) return;

    check(std::regex_match(l[0], std::regex(std::string(ENVELOPE) +
              R"("pid":\d+,"level":"info","event":"un","to":"bob","size":1024,"ok":true,)"
              R"("ratio":0\.5,"neg":-3,"args":\{"x":\[1,2\]\},"texte":"a\\"b\\\\c\\nd","present":"oui"\})")),
          "enveloppe dans l'ordre, nombres, booléen, JSON brut, texte protégé, champ vide omis");
    check(has(l[0], "\"seq\":0,") && has(l[1], "\"seq\":1,") && has(l[2], "\"seq\":2,"),
          "seq compte les lignes du processus");
    check(has(l[0], "\"pid\":" + std::to_string(::getpid()) + ","), "pid du processus");
    check(std::regex_match(l[1], std::regex(std::string(ENVELOPE) +
              R"("pid":\d+,"level":"warning","event":"deux","subject":"alice","_pid":7,"_level":"x","_agent":"zoe"\})")),
          "processus sans agent : pas de champ agent ; pid, level et agent de l'événement deviennent _pid, _level, _agent");
    check(has(l[2], "\"level\":\"error\",\"event\":\"trois\"}"), "LOG_JSON_ERROR : niveau error, sans champ");

    Logger::setAgent("bob");
    Logger::setContext({{"run", "r-1"}, {"trial", 3}});
    t = captured([] {
        LOG_JSON("quatre", {"k", "v"}, {"run", "autre"});
        LOG_JSON("cinq", {"subject", "carol"}, {"agent", "carol"});
    });
    Logger::setContext({});
    Logger::setAgent("");
    l = linesOf(t);
    check(l.size() == 2 &&
          has(l[0], "\"agent\":\"bob\",\"pid\":") &&
          has(l[0], "\"event\":\"quatre\",\"run\":\"r-1\",\"trial\":3,\"k\":\"v\",\"_run\":\"autre\"}"),
          "agent du processus, puis contexte, puis champs ; champ en conflit avec le contexte : _run");
    check(l.size() == 2 && has(l[1], "\"agent\":\"bob\",\"pid\":") &&
          has(l[1], "\"trial\":3,\"subject\":\"carol\",\"_agent\":\"carol\"}"),
          "agent reste celui qui écrit ; l'agent dont parle l'événement est dans subject");

    t = captured([] { LOG_JSON("six", {"k", "v"}); });
    check(!has(t, "run") && !has(t, "\"agent\""), "contexte et agent retirés");

    // Appel direct, forme d'origine : des paires de textes.
    t = captured([] {
        const std::string v = "valeur";
        Logger::getInstance().logJson("sept", {{"a", "x"}, {"b", v}, {"c", std::to_string(4)}});
    });
    check(has(t, "\"event\":\"sept\",\"a\":\"x\",\"b\":\"valeur\",\"c\":\"4\"}"),
          "logJson(event, {{\"k\", \"v\"}...}) : inchangé, valeurs en texte");
}

// -- 2. Coût quand le JSON est inactif -----------------------------------------

static int g_computed = 0;
static std::string costly() { ++g_computed; return "x"; }

static void test_inactive()
{
    std::cout << "\n--- 2. JSON inactif ---\n";
    if (Logger::jsonActive()) {
        std::cout << "  (GAGENT_LOG ou GAGENT_LOG_DIR défini : non vérifié)\n";
        return;
    }
    g_computed = 0;
    for (int i = 0; i < 1000; ++i) LOG_JSON("jamais", {"k", costly()});
    check(g_computed == 0, "LOG_JSON inactif : aucun champ calculé");
    std::string t = captured([] { LOG_JSON("actif", {"k", costly()}); });
    check(g_computed == 1 && has(t, "\"k\":\"x\""), "LOG_JSON actif : champ calculé une fois");
}

// -- 3. Secrets ----------------------------------------------------------------

static void test_secrets(const fs::path& dir)
{
    std::cout << "\n--- 3. Logger::hideSecret ---\n";
    const std::string key = "sk-\"secret\"\\42";
    Logger::hideSecret(key);
    Logger::hideSecret("");            // ignoré
    Logger::hideSecret("jeton-9");

    std::string t = captured([&] {
        LOG_JSON("appel", {"subject", "a-jeton-9"}, {"url", "https://x/?k=" + key + "&t=jeton-9"},
                 LogField::raw("args", "{\"key\":\"sk-\\\"secret\\\"\\\\42\",\"n\":1}"),
                 {"autre", "rien à cacher"});
    });
    check(!has(t, "secret") && !has(t, "jeton-9"), "aucune valeur déclarée dans la ligne JSON");
    check(has(t, "\"subject\":\"a-***\"") && has(t, "\"url\":\"https://x/?k=***&t=***\"") &&
          has(t, "\"args\":{\"key\":\"***\",\"n\":1}") && has(t, "\"autre\":\"rien à cacher\""),
          "remplacées par *** : texte, JSON brut ; le reste est intact");

    const fs::path text = dir / "texte.log";
    Logger::getInstance().setLogFile(text.string());
    std::string t2 = captured([&] { LOG_ERROR("clé refusée : " + key + " (jeton-9)"); });
    std::string file = slurp(text);
    check(has(file, "clé refusée : *** (***)") && !has(file, "secret"), "journal texte : ***");
    check(has(t2, "\"message\":\"clé refusée : *** (***)\""), "et la ligne JSON de l'erreur aussi");

    Logger::clearSecrets();
    t = captured([&] { LOG_JSON("apres", {"k", "jeton-9"}); });
    check(has(t, "jeton-9"), "clearSecrets() : plus rien n'est caché");

    // Un secret qui ressemble à un nombre ou à un booléen : la ligne reste du JSON.
    Logger::hideSecret("8080");
    Logger::hideSecret("true");
    t = captured([] {
        LOG_JSON("num", {"port", 8080}, {"ok", true}, {"ratio", 8080.5}, {"url", "http://h:8080/true"},
                 LogField::raw("args", "{\"port\":8080,\"s\":\"p8080\",\"t\":true,\"l\":[8080,\"8080\"]}"),
                 LogField::raw("n", "8080"), LogField::raw("b", "true"));
    });
    check(validJson(t), "secret en forme de nombre ou de booléen : chaque ligne reste du JSON valide");
    check(has(t, "\"port\":8080,\"ok\":true,\"ratio\":8080.5,\"url\":\"http://h:***/***\"") &&
          has(t, "\"args\":{\"port\":8080,\"s\":\"p***\",\"t\":true,\"l\":[8080,\"***\"]},\"n\":8080,\"b\":true}"),
          "nombres et booléens intacts ; seuls les textes sont masqués, y compris dans le JSON brut");
    Logger::clearSecrets();

    // Secrets qui se contiennent ou se chevauchent : rien ne dépasse.
    Logger::hideSecret("abc");
    Logger::hideSecret("abcdef");
    Logger::hideSecret("defgh");
    t = captured([] { LOG_JSON("chev", {"k", "x abcdefgh y abc z defgh"}); });
    check(has(t, "\"k\":\"x *** y *** z ***\""),
          "secrets contenus l'un dans l'autre ou qui se chevauchent : la zone entière est masquée");
    Logger::clearSecrets();
}

// -- 3b. Lignes toujours valides -------------------------------------------------

static void test_valid_lines()
{
    std::cout << "\n--- 3b. Noms de champs, octets hors UTF-8, locale ---\n";

    std::string t = captured([] {
        LOG_JSON("noms", {"pid", 1}, {"_pid", 2}, {"k", "a"}, {"k", "b"}, {"k", "c"},
                 {"a\"b\\c", "v"}, {"seq", 9});
    });
    check(validJson(t), "noms en double ou avec guillemet : ligne JSON valide");
    check(has(t, "\"_pid\":1,\"_pid_2\":2,\"k\":\"a\",\"k_2\":\"b\",\"k_3\":\"c\",\"a\\\"b\\\\c\":\"v\",\"_seq\":9}"),
          "aucun nom deux fois dans une ligne (_pid, _pid_2 ; k, k_2, k_3) ; nom protégé");

    t = captured([] {
        LOG_JSON("octets", {"texte", std::string("caf\xE9 \xFF\xFE fin")},
                 {"coupe", std::string("\xE2\x82")}, {"bon", "été €"});
    });
    check(validJson(t), "octets hors UTF-8 : ligne JSON valide");
    check(has(t, "\"texte\":\"caf\xEF\xBF\xBD \xEF\xBF\xBD\xEF\xBF\xBD fin\"") &&
          has(t, "\"bon\":\"été €\"") && !has(t, "\xE9 ") && !has(t, "\xFF"),
          "chaque octet invalide devient U+FFFD ; le texte UTF-8 est gardé tel quel");

    t = captured([] { LOG_JSON("brut", LogField::raw("pas_json", "{oups"), LogField::raw("vide", "")); });
    check(validJson(t) && has(t, "\"pas_json\":\"{oups\",\"vide\":null}"),
          "raw() qui n'est pas du JSON : écrit comme un texte, la ligne reste valide");

    // Locale à virgule décimale : les nombres gardent leur point.
    const char* comma = nullptr;
    for (const char* name : {"fr_FR.UTF-8", "fr_FR.utf8", "de_DE.UTF-8", "fr_BE.UTF-8", "fr_CA.UTF-8",
                             "es_ES.UTF-8", "it_IT.UTF-8"}) {
        if (!std::setlocale(LC_ALL, name)) continue;
        char probe[16];
        snprintf(probe, sizeof(probe), "%g", 1.5);
        if (std::string(probe) == "1,5") { comma = name; break; }
    }
    t = captured([] { LOG_JSON("locale", {"ratio", 1.5}, {"petit", 2.5e-7}, {"grand", 123456.75f}, {"n", 12}); });
    std::setlocale(LC_ALL, "C");
    check(validJson(t) && has(t, "\"ratio\":1.5,") && has(t, "\"grand\":123456.75,") && has(t, "\"n\":12}"),
          std::string("nombres avec un point, quelle que soit la locale (") +
              (comma ? comma : "aucune locale à virgule installée : essai en locale C") + ")");
    nlohmann::json j = nlohmann::json::parse(t, nullptr, false);
    check(!j.is_discarded() && j["petit"] == 2.5e-7, "et le nombre se relit à l'identique");
}

// -- 4. Journal texte -> JSON ---------------------------------------------------

static void test_text_to_json()
{
    std::cout << "\n--- 4. LOG_WARNING, LOG_ERROR, LOG_CRITICAL en JSON ---\n";
    std::string t = captured([] {
        LOG_INFO("information");
        LOG_WARNING("attention");
        LOG_ERROR("erreur \"grave\"");
        LOG_CRITICAL("fin");
    });
    auto l = linesOf(t);
    check(l.size() == 3 && !has(t, "information"), "INFO reste dans le journal texte seul");
    check(l.size() == 3 &&
          has(l[0], "\"level\":\"warning\",\"event\":\"log\",\"source\":\"operator()\",\"message\":\"attention\"}") &&
          has(l[1], "\"level\":\"error\",\"event\":\"log\"") && has(l[1], "\"message\":\"erreur \\\"grave\\\"\"") &&
          has(l[2], "\"level\":\"critical\",\"event\":\"log\""),
          "événement log : level, source, message");
}

// -- 5. Un fichier par processus, contenus entiers ------------------------------

static void test_directory(const fs::path& dir)
{
    std::cout << "\n--- 5. Un fichier par processus ---\n";
    const fs::path logs = dir / "logs" / "run1";      // créé au besoin
    auto& L = Logger::getInstance();
    check(L.setJsonDir(logs.string()) && L.jsonEnabled(), "setJsonDir crée le dossier");

    const std::string prog = program_invocation_short_name;
    const std::string me   = std::to_string(::getpid());
    LOG_JSON("parent", {"n", 1});
    const fs::path mine = logs / (prog + "-" + me + ".jsonl");
    check(fs::exists(mine), "sans agent : <programme>-<pid>.jsonl");

    Logger::setAgent("alice/1");
    LOG_JSON("parent", {"n", 2});
    const fs::path named = logs / ("alice_1-" + me + ".jsonl");
    check(fs::exists(named) && !fs::exists(mine) && linesOf(slurp(named)).size() == 2,
          "agent connu : le fichier devient <agent>-<pid>.jsonl, avec ses lignes");

    // Deux fils : l'un finit normalement, l'autre est tué juste après sa ligne.
    const std::string big(100 * 1000, 'z');
    pid_t tidy = fork();
    if (tidy == 0) {
        Logger::setAgent("bob");
        LOG_JSON("fils", {"content", big}, {"petit", std::string(Logger::BLOB_THRESHOLD, 'p')});
        LOG_JSON("fils", {"content", big}, {"content_size", 7});
        _exit(0);
    }
    pid_t killed = fork();
    if (killed == 0) {
        LOG_JSON("dernier_mot", {"k", "v"});
        ::raise(SIGKILL);
        _exit(0);
    }
    int st = 0;
    waitpid(tidy, &st, 0);
    waitpid(killed, &st, 0);
    check(WIFSIGNALED(st), "le second fils a été tué");

    const std::string bob = slurp(logs / ("bob-" + std::to_string(tidy) + ".jsonl"));
    auto bl = linesOf(bob);
    check(bl.size() == 2 && has(bl[0], "\"seq\":0,\"agent\":\"bob\",\"pid\":" + std::to_string(tidy)) &&
          has(bl[1], "\"seq\":1,"),
          "le fils a son fichier, son agent, son pid et son compteur");
    check(linesOf(slurp(named)).size() == 2, "rien du fils dans le fichier du parent");

    // Contenu de plus de 64 Kio : à part, la ligne garde le hash et la taille.
    std::smatch m;
    const bool blob = bl.size() == 2 &&
        std::regex_search(bl[0], m, std::regex(R"re("content_blob":"([0-9a-f]{16})","content_size":100000,)re"));
    check(blob && !has(bl[0], "zzzz"), "plus de 64 Kio : content_blob et content_size à la place du contenu");
    if (blob) {
        check(slurp(logs / "blobs" / m[1].str()) == big, "blobs/<hash> : le contenu entier");
        check(has(bl[1], "\"content_blob\":\"" + m[1].str() + "\""), "même contenu : même fichier");
        int n = 0;
        for (auto& e : fs::directory_iterator(logs / "blobs")) { (void)e; ++n; }
        check(n == 1, "écrit une seule fois, sous un nom provisoire puis renommé : aucun fichier partiel ne reste");
        check(has(bl[1], "\"content_size\":100000,\"content_size_2\":7}") && validJson(bob),
              "un champ content_size de l'événement ne double pas celui du contenu : content_size_2");
    }
    check(bl.size() == 2 && has(bl[0], "\"petit\":\"pppp"), "64 Kio juste : dans la ligne");

    const std::string last = slurp(logs / (prog + "-" + std::to_string(killed) + ".jsonl"));
    check(has(last, "\"event\":\"dernier_mot\"") && last.back() == '\n',
          "processus tué juste après : sa ligne est dans le fichier, entière");

    // Fichier unique : tout dans la ligne, quelle que soit la taille.
    const fs::path one = dir / "tout.jsonl";
    check(L.setJsonFile(one.string()), "setJsonFile");
    LOG_JSON("gros", {"content", big});
    pid_t child = fork();
    if (child == 0) { LOG_JSON("fils", {"k", "v"}); _exit(0); }
    waitpid(child, &st, 0);
    auto ol = linesOf(slurp(one));
    check(ol.size() == 2 && has(ol[0], big) && has(ol[1], "\"pid\":" + std::to_string(child)),
          "fichier unique : contenu entier, et les lignes du fils à la suite");
    check(!L.setJsonDir((one / "sous").string()), "dossier impossible à créer : refusé");

    L.close();
    Logger::setAgent("");
    check(!L.jsonEnabled(), "close() : JSON désactivé");
}

// -- 6. Identifiant de message dans le texte ACL --------------------------------

static void test_message_id_text()
{
    std::cout << "\n--- 6. X-gagent-msg-id ---\n";
    ACLMessage m(ACLMessage::Performative::REQUEST);
    m.setSender(AgentIdentifier{"alice"});
    m.addReceiver(AgentIdentifier{"bob"});
    m.setContent("(do it)");
    check(m.getMessageId().empty(), "message neuf : pas d'identifiant");

    const std::string id = acl_new_message_id();
    m.setUserParameter(ACLMessage::MESSAGE_ID_PARAMETER, id);
    const std::string text = m.toString();
    auto back = ACLMessage::parse(text);
    check(has(text, ":X-gagent-msg-id") && back && back->getMessageId() == id,
          "aller-retour du texte : identifiant conservé (" + id + ")");
    check(back && back->toString() == text, "et le texte se réécrit à l'identique");
    check(m.createReply(ACLMessage::Performative::INFORM).getMessageId().empty(),
          "une réponse ne reprend pas l'identifiant de la demande");

    auto foreign = ACLMessage::parse("(inform :sender (agent-identifier :name x@autre) "
                                     ":receiver (set (agent-identifier :name bob)) :content \"salut\")");
    check(foreign && foreign->getMessageId().empty() && foreign->getContent() == "salut",
          "message sans identifiant (autre plateforme) : accepté");

    std::set<std::string> ids;
    std::size_t longest = 0;
    bool shaped = true;
    const std::regex shape("m[0-9a-z]+-[0-9a-z]+-[0-9a-z]+");
    for (int i = 0; i < 1000; ++i) {
        const std::string one = acl_new_message_id();
        shaped  = shaped && std::regex_match(one, shape);
        longest = std::max(longest, one.size());
        ids.insert(one);
    }
    check(ids.size() == 1000 && shaped, "identifiants neufs tous différents, en base 36 : " + *ids.begin());
    check(longest <= 24, "identifiant court (" + std::to_string(longest) + " octets au plus)");
}

/** Après fork(), le fils ne redonne aucun identifiant du parent. */
static void test_message_id_fork()
{
    std::cout << "\n--- 6b. X-gagent-msg-id après fork() ---\n";
    const std::string before = acl_new_message_id();
    const std::string parent_prefix = before.substr(0, before.rfind('-'));
    int fds[2];
    if (pipe(fds) != 0) { check(false, "pipe"); return; }
    pid_t child = fork();
    if (child == 0) {
        std::string all;
        for (int i = 0; i < 50; ++i) all += acl_new_message_id() + "\n";
        ssize_t w = ::write(fds[1], all.data(), all.size());
        _exit(w == static_cast<ssize_t>(all.size()) ? 0 : 1);
    }
    ::close(fds[1]);
    std::string got;
    char buf[4096];
    for (ssize_t n; (n = ::read(fds[0], buf, sizeof(buf))) > 0;) got.append(buf, static_cast<std::size_t>(n));
    ::close(fds[0]);
    int st = 0;
    waitpid(child, &st, 0);
    std::set<std::string> mine, theirs;
    for (int i = 0; i < 50; ++i) mine.insert(acl_new_message_id());
    for (const auto& l : linesOf(got)) theirs.insert(l);
    bool disjoint = true, own_prefix = true;
    for (const auto& id : theirs) {
        disjoint   = disjoint && mine.count(id) == 0 && id != before;
        own_prefix = own_prefix && id.substr(0, id.rfind('-')) != parent_prefix;
    }
    check(theirs.size() == 50 && disjoint, "le fils et le parent ne donnent jamais le même identifiant");
    check(own_prefix && theirs.count(*theirs.begin()) && has(got, "-1\n"),
          "le fils a son propre préfixe (pid, aléa) et repart de 1");
    check(has(*mine.begin(), parent_prefix + "-"), "le parent garde le sien");
}

// -- 7. ZeroMQ : même identifiant à l'envoi et à la réception -------------------

static void test_zmq()
{
    std::cout << "\n--- 7. Envoi et réception par ZeroMQ ---\n";
    const std::string sink = std::to_string(::getpid()) + "-logsink";
    acl_unlink(sink);
    acl_bind(sink);

    const std::string content(500, 'c');
    std::optional<ACLMessage> got1, got2;
    std::string t = captured([&] {
        ACLMessage m(ACLMessage::Performative::REQUEST);
        m.setSender(AgentIdentifier{"alice"});
        m.addReceiver(AgentIdentifier{sink});
        m.setConversationId("conv-7");
        m.setReplyWith("q1");
        m.setContent(content);
        acl_send(sink, m);
        got1 = acl_receive(sink, 3000);

        ACLMessage r(ACLMessage::Performative::INFORM);
        r.setSender(AgentIdentifier{"alice"});
        r.addReceiver(AgentIdentifier{sink});
        r.setInReplyTo("q1");
        r.setUserParameter(ACLMessage::MESSAGE_ID_PARAMETER, "deja-pose");
        acl_send(sink, r);
        got2 = acl_receive(sink, 3000);
    });
    acl_unlink(sink);

    check(got1 && !got1->getMessageId().empty() && got1->getContent() == content,
          "le message reçu porte un identifiant");
    check(got2 && got2->getMessageId() == "deja-pose", "un identifiant déjà posé est gardé");

    std::string send, recv;
    for (const auto& l : linesOf(t)) {
        if (has(l, "\"event\":\"acl_send\"") && has(l, "conv-7")) send = l;
        if (has(l, "\"event\":\"acl_recv\"") && has(l, "conv-7")) recv = l;
    }
    const std::string msg = got1 ? "\"msg\":\"" + got1->getMessageId() + "\"" : "?";
    check(has(send, msg) && has(recv, msg), "acl_send et acl_recv : même champ msg");
    check(has(send, "\"content\":\"" + content + "\"") && has(recv, "\"content\":\"" + content + "\""),
          "contenu de 500 caractères : entier des deux côtés");
    check(has(send, "\"reply_with\":\"q1\"") && !has(send, "in_reply_to") &&
          has(t, "\"msg\":\"deja-pose\",\"in_reply_to\":\"q1\"") ,
          "reply_with et in_reply_to seulement quand ils existent");
}

// -- 8. File d'envoi pleine : une seule ligne acl_drop, avec le message ---------

static void test_queue_full()
{
    std::cout << "\n--- 8. File d'envoi pleine ---\n";
    // Personne ne lit cette file : elle se remplit, puis chaque envoi échoue.
    const std::string nobody = std::to_string(::getpid()) + "-personne";
    int failed = 0;
    std::string t = captured([&] {
        for (int i = 0; i < 1300 && failed < 3; ++i) {
            ACLMessage m(ACLMessage::Performative::INFORM);
            m.setSender(AgentIdentifier{"alice"});
            m.addReceiver(AgentIdentifier{nobody});
            m.setConversationId("plein");
            if (!acl_send(nobody, m)) ++failed;
        }
    });
    std::vector<std::string> drops;
    for (const auto& l : linesOf(t))
        if (has(l, "\"event\":\"acl_drop\"")) drops.push_back(l);
    check(failed == 3, "la file se remplit : trois envois refusés");
    check(static_cast<int>(drops.size()) == failed, "une seule ligne acl_drop par envoi refusé");
    bool whole = !drops.empty();
    for (const auto& l : drops)
        whole = whole && has(l, "\"reason\":\"send-queue-full\"") && has(l, "\"msg\":\"m") &&
                has(l, "\"conv\":\"plein\"") && has(l, "\"level\":\"warning\"");
    check(whole && !has(t, "not-sent"), "raison send-queue-full, avec msg et la conversation");
    check(drops.size() == 3 && has(drops[0], "\"dropped\":1}") && has(drops[2], "\"dropped\":3}"),
          "dropped compte les messages perdus vers ce destinataire");
}

// -- 9. GAGENT_RUN ---------------------------------------------------------------

/** Ce programme, relancé avec GAGENT_RUN et GAGENT_LOG : écrit trois lignes. */
static int run_child()
{
    LOG_JSON("un", {"k", "v"}, {"run", "champ"});
    Logger::setContext({{"trial", 3}});
    LOG_JSON("deux");
    Logger::setContext({{"run", "explicite"}});
    LOG_JSON("trois");
    return 0;
}

static void test_run_variable(const fs::path& dir, const char* self)
{
    std::cout << "\n--- 9. GAGENT_RUN ---\n";
    const fs::path out = dir / "run.jsonl";
    pid_t child = fork();
    if (child == 0) {
        ::setenv("GAGENT_RUN", "essai-7", 1);
        ::setenv("GAGENT_LOG", out.c_str(), 1);
        ::unsetenv("GAGENT_LOG_DIR");
        ::execl(self, self, "--run-child", static_cast<char*>(nullptr));
        _exit(127);
    }
    int st = 0;
    waitpid(child, &st, 0);
    auto l = linesOf(slurp(out));
    check(WIFEXITED(st) && WEXITSTATUS(st) == 0 && l.size() == 3, "le programme relancé a écrit trois lignes");
    if (l.size() != 3) return;
    check(has(l[0], "\"event\":\"un\",\"run\":\"essai-7\",\"k\":\"v\",\"_run\":\"champ\"}"),
          "GAGENT_RUN : champ run juste après l'enveloppe ; un champ run de l'événement devient _run");
    check(has(l[1], "\"event\":\"deux\",\"run\":\"essai-7\",\"trial\":3}"),
          "il précède les champs de setContext()");
    check(has(l[2], "\"event\":\"trois\",\"run\":\"explicite\"}") && !has(l[2], "essai-7"),
          "un run posé par setContext() le remplace");
}

// -- 10. setenv() au début de main() ----------------------------------------------

/** Ce programme, relancé sans variable : il les pose lui-même, puis écrit. */
static int setenv_child(const std::string& mode, const char* path)
{
    ::setenv(mode == "dir" ? "GAGENT_LOG_DIR" : "GAGENT_LOG", path, 1);
    ::setenv("GAGENT_RUN", "pose-dans-main", 1);
    LOG_JSON("premier", {"k", "v"});
    LOG_JSON("second");
    return 0;
}

static void test_setenv_in_main(const fs::path& dir, const char* self)
{
    std::cout << "\n--- 10. setenv() dans main(), avant le premier LOG_JSON ---\n";
    for (const std::string mode : {"file", "dir"}) {
        const fs::path out = dir / ("setenv-" + mode);
        pid_t child = fork();
        if (child == 0) {
            ::unsetenv("GAGENT_LOG");
            ::unsetenv("GAGENT_LOG_DIR");
            ::unsetenv("GAGENT_RUN");
            ::execl(self, self, "--setenv-child", mode.c_str(), out.c_str(), static_cast<char*>(nullptr));
            _exit(127);
        }
        int st = 0;
        waitpid(child, &st, 0);
        std::string text;
        if (mode == "file") text = slurp(out);
        else if (fs::is_directory(out))
            for (const auto& e : fs::directory_iterator(out))
                if (e.path().extension() == ".jsonl") text += slurp(e.path());
        auto l = linesOf(text);
        check(WIFEXITED(st) && WEXITSTATUS(st) == 0 && l.size() == 2 &&
              has(l[0], "\"event\":\"premier\",\"run\":\"pose-dans-main\",\"k\":\"v\"}") &&
              has(l[1], "\"seq\":1,"),
              std::string(mode == "dir" ? "GAGENT_LOG_DIR" : "GAGENT_LOG") +
                  " posé par setenv() dans main() : le journal est écrit dès la première ligne");
    }
}

int main(int argc, char** argv)
{
    if (argc > 1 && std::string(argv[1]) == "--run-child") return run_child();
    if (argc > 3 && std::string(argv[1]) == "--setenv-child") return setenv_child(argv[2], argv[3]);
    std::cout << "=== test_logger ===\n";
    const fs::path dir = fs::temp_directory_path() /
                         ("gagent-test-logger-" + std::to_string(::getpid()));
    fs::remove_all(dir);
    fs::create_directories(dir);

    test_inactive();
    test_envelope();
    test_secrets(dir);
    test_valid_lines();
    test_text_to_json();
    test_directory(dir);       // fork() : avant les fils de ZeroMQ
    test_run_variable(dir, argv[0]);
    test_setenv_in_main(dir, argv[0]);
    test_message_id_text();
    test_message_id_fork();
    test_zmq();
    test_queue_full();

    fs::remove_all(dir);
    std::cout << "\n" << (g_failed ? "ÉCHEC" : "SUCCÈS") << " (" << g_failed << " échec(s))\n";
    return g_failed ? 1 : 0;
}
