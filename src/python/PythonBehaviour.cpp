/*
 * PythonBehaviour.cpp - protocole v2 (identifiants, actions multiples),
 * behaviour coopératif, interpréteur configurable.
 * Voir include/gagent/python/PythonBehaviour.hpp.
 */

#include <gagent/python/PythonBehaviour.hpp>
#include <gagent/core/Executor.hpp>
#include <gagent/utils/Logger.hpp>

#include <nlohmann/json.hpp>

#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <signal.h>
#include <stdexcept>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

extern char** environ;

namespace gagent {
namespace python {

using json = nlohmann::json;

namespace {

/** JSON -> texte, sans lever d'exception sur un UTF-8 invalide. */
std::string dump(const json& j)
{
    return j.dump(-1, ' ', false, json::error_handler_t::replace);
}

json msg_to_json(const ACLMessage& msg)
{
    json j;
    j["performative"] = ACLMessage::performativeToString(msg.getPerformative());
    j["sender"]       = msg.getSender().name;
    j["content"]      = msg.getContent();
    if (!msg.getOntology().empty())       j["ontology"]        = msg.getOntology();
    if (!msg.getLanguage().empty())       j["language"]        = msg.getLanguage();
    if (!msg.getConversationId().empty()) j["conversation_id"] = msg.getConversationId();
    if (!msg.getReplyWith().empty())      j["reply_with"]      = msg.getReplyWith();
    if (!msg.getInReplyTo().empty())      j["in_reply_to"]     = msg.getInReplyTo();
    if (!msg.getProtocol().empty())       j["protocol"]        = msg.getProtocol();
    return j;
}

/**
 * Question canonique : l'événement sans ce qui varie d'une exécution à
 * l'autre (id, conversation_id, reply_with, in_reply_to). Les clés d'un
 * objet nlohmann sont triées : le texte est stable.
 */
std::string canonical(const json& ev)
{
    json c = ev;
    c.erase("id");
    if (c.contains("msg") && c["msg"].is_object()) {
        c["msg"].erase("conversation_id");
        c["msg"].erase("reply_with");
        c["msg"].erase("in_reply_to");
    }
    return dump(c);
}

std::string str_field(const json& o, const char* key)
{
    auto it = o.find(key);
    if (it == o.end() || it->is_null()) return "";
    return it->is_string() ? it->get<std::string>() : dump(*it);
}

} // namespace

/* ------------------------------------------------------------------ */
/* Construction                                                         */
/* ------------------------------------------------------------------ */

PythonBehaviour::PythonBehaviour(Agent*             ag,
                                 const std::string& my_name,
                                 const std::string& script_path,
                                 const std::string& system_prompt,
                                 const std::string& model,
                                 int                max_tokens,
                                 int                max_history,
                                 int                tick_ms)
    : PythonBehaviour(ag, my_name, [&] {
          PythonConfig c;
          c.script        = script_path;
          c.system_prompt = system_prompt;
          c.model         = model;
          c.max_tokens    = max_tokens;
          c.max_history   = max_history;
          c.tick_ms       = tick_ms;
          return c;
      }())
{}

PythonBehaviour::PythonBehaviour(Agent* ag, const std::string& my_name, PythonConfig cfg)
    : Behaviour(ag), my_name_(my_name), cfg_(std::move(cfg))
{
    listen(my_name_);
}

PythonBehaviour::~PythonBehaviour()
{
    *alive_ = false;
    stopProcess();
}

/* ------------------------------------------------------------------ */
/* Cycle de vie                                                         */
/* ------------------------------------------------------------------ */

void PythonBehaviour::onStart()
{
    if (!cfg_.replay_path.empty()) {
        // Rejeu : pas de script ; réponses lues dans la cassette.
        loadCassette();
        replaying_ = true;
        protocol_  = 2;
        submit("start", startPayload());
        return;
    }

    if (this_agent && this_agent->executor() && !this_agent->executor()->allowsThreads())
        throw std::logic_error(
            "PythonBehaviour refusé en simulation : le script n'est pas déterministe");

    // Si le script meurt, write() renvoie EPIPE au lieu de tuer le processus.
    ::signal(SIGPIPE, SIG_IGN);

    if (!cfg_.record_path.empty()) {
        record_ = std::make_unique<std::ofstream>(cfg_.record_path, std::ios::app);
        if (!*record_) {
            std::cerr << "[PythonBehaviour] cassette illisible : " << cfg_.record_path << "\n";
            record_.reset();
        }
    }

    spawn();
    if (py_pid_ < 0) {
        std::cerr << "[PythonBehaviour] impossible de lancer " << cfg_.script << "\n";
        done_ = true;
        return;
    }
    startReader();
    submit("start", startPayload());
}

std::string PythonBehaviour::startPayload() const
{
    json start;
    start["protocol"]      = 2;
    start["system_prompt"] = cfg_.system_prompt;
    start["model"]         = cfg_.model;
    start["max_tokens"]    = cfg_.max_tokens;
    start["max_history"]   = cfg_.max_history;
    if (cfg_.tools && !cfg_.tools->empty())
        start["tools"] = json::parse(cfg_.tools->describe());
    return dump(start);
}

void PythonBehaviour::action()
{
    if (done_) return;

    deliverReplays();
    deliverTools();
    expireRequests();

    // Messages réclamés par aucun autre behaviour de l'agent sur cette file.
    while (auto m = receiveUnclaimed()) {
        json ev;
        ev["msg"] = msg_to_json(*m);
        submit("message", dump(ev));
        if (done_) return;
    }

    const auto t = now();
    if (cfg_.tick_ms > 0) {
        const auto period = std::chrono::milliseconds(cfg_.tick_ms);
        if (!next_tick_) next_tick_ = t + period;
        if (t >= *next_tick_) {
            // Pas de tick tant qu'une requête attend sa réponse.
            if (pending_.empty() && queue_.empty()) submit("tick", "{}");
            next_tick_ = t + period;
        }
    }

    // Réveil : message, réponse du script (post), prochain tick ou expiration.
    std::optional<time::TimePoint> wake = next_tick_;
    for (auto& [id, p] : pending_)
        if (!wake || p.deadline < *wake) wake = p.deadline;
    if (wake) blockUntil(*wake);
    else      block();
}

void PythonBehaviour::onEnd()
{
    if (py_pid_ > 0 && to_py_ >= 0) {
        json stop;
        stop["event"] = "stop";
        stop["id"]    = next_id_++;
        writeLine(dump(stop));
    }
    stopProcess();
}

/* ------------------------------------------------------------------ */
/* Processus Python                                                     */
/* ------------------------------------------------------------------ */

void PythonBehaviour::spawn()
{
    // Tout est préparé avant fork() : dans le fils, seulement des appels
    // sûrs (dup2, close, chdir, execvpe).
    std::vector<std::string> argv_s{cfg_.python, cfg_.script};
    argv_s.insert(argv_s.end(), cfg_.args.begin(), cfg_.args.end());

    std::map<std::string, std::string> env;
    if (!cfg_.clear_env) {
        for (char** e = environ; e && *e; ++e) {
            std::string kv = *e;
            auto eq = kv.find('=');
            if (eq != std::string::npos) env[kv.substr(0, eq)] = kv.substr(eq + 1);
        }
    } else if (const char* path = std::getenv("PATH")) {
        env["PATH"] = path;
    }
    for (auto& [k, v] : cfg_.env) env[k] = v;
    std::vector<std::string> env_s;
    for (auto& [k, v] : env) env_s.push_back(k + "=" + v);

    std::vector<char*> argv, envp;
    for (auto& a : argv_s) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    for (auto& e : env_s) envp.push_back(const_cast<char*>(e.c_str()));
    envp.push_back(nullptr);

    int to_py[2], from_py[2];
    if (::pipe2(to_py, O_CLOEXEC) < 0) { perror("[PythonBehaviour] pipe"); return; }
    if (::pipe2(from_py, O_CLOEXEC) < 0) {
        perror("[PythonBehaviour] pipe");
        ::close(to_py[0]); ::close(to_py[1]);
        return;
    }

    pid_t pid = ::fork();
    if (pid < 0) {
        perror("[PythonBehaviour] fork");
        ::close(to_py[0]); ::close(to_py[1]); ::close(from_py[0]); ::close(from_py[1]);
        return;
    }

    if (pid == 0) {
        ::dup2(to_py[0],   STDIN_FILENO);      // dup2 retire O_CLOEXEC
        ::dup2(from_py[1], STDOUT_FILENO);
        if (!cfg_.cwd.empty() && ::chdir(cfg_.cwd.c_str()) != 0) {
            const char m[] = "[PythonBehaviour] chdir impossible\n";
            (void)!::write(STDERR_FILENO, m, sizeof(m) - 1);
            ::_exit(127);
        }
        ::execvpe(argv[0], argv.data(), envp.data());
        const char m[] = "[PythonBehaviour] exec de l'interpréteur impossible\n";
        (void)!::write(STDERR_FILENO, m, sizeof(m) - 1);
        ::_exit(127);
    }

    ::close(to_py[0]);
    ::close(from_py[1]);
    py_pid_  = pid;
    to_py_   = to_py[1];
    from_py_ = from_py[0];
    LOG_JSON("python_start", {"agent", my_name_}, {"python", cfg_.python},
             {"script", cfg_.script});
}

void PythonBehaviour::startReader()
{
    // Seul thread qui lit la sortie du script ; chaque ligne est remise au
    // thread de l'agent par post(). Le jeton alive_ protège d'une closure
    // exécutée après la destruction du behaviour.
    const int fd = from_py_;
    auto alive = alive_;
    reader_ = std::thread([this, fd, alive] {
        std::string buf;
        char chunk[4096];
        for (;;) {
            ssize_t n = ::read(fd, chunk, sizeof(chunk));
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            buf.append(chunk, std::size_t(n));
            std::size_t nl;
            while ((nl = buf.find('\n')) != std::string::npos) {
                std::string line = buf.substr(0, nl);
                buf.erase(0, nl + 1);
                if (line.empty()) continue;
                this_agent->post([this, alive, line] { if (*alive) onLine(line); });
            }
        }
        this_agent->post([this, alive] { if (*alive) onEof(); });
    });
#ifdef __linux__
    pthread_setname_np(reader_.native_handle(), "gagent-python");
#endif
}

void PythonBehaviour::stopProcess()
{
    if (to_py_ >= 0) { ::close(to_py_); to_py_ = -1; }   // EOF sur stdin du script
    if (py_pid_ > 0) {
        // Laisser le script finir (on_stop), puis l'arrêter s'il traîne.
        int status = 0;
        bool exited = false;
        for (int i = 0; i < 100 && !exited; ++i) {
            pid_t r = ::waitpid(py_pid_, &status, WNOHANG);
            if (r == py_pid_ || r < 0) exited = true;
            else std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        if (!exited) {
            ::kill(py_pid_, SIGTERM);
            ::waitpid(py_pid_, &status, 0);
        }
        if (exit_status_ < 0 && WIFEXITED(status)) exit_status_ = WEXITSTATUS(status);
        py_pid_ = -1;
    }
    if (reader_.joinable()) reader_.join();
    if (from_py_ >= 0) { ::close(from_py_); from_py_ = -1; }
}

/* ------------------------------------------------------------------ */
/* Envoi des événements                                                 */
/* ------------------------------------------------------------------ */

void PythonBehaviour::submit(const std::string& kind, std::string payload)
{
    queue_.emplace_back(kind, std::move(payload));
    flushQueue();
}

void PythonBehaviour::flushQueue()
{
    // Protocole v2 : plusieurs événements en vol. v1, ou version pas encore
    // connue : un seul à la fois (le script répond dans l'ordre, sans id).
    while (!queue_.empty() && !done_) {
        if (protocol_ != 2 && !pending_.empty()) return;
        auto [kind, payload] = std::move(queue_.front());
        queue_.pop_front();

        json ev = payload.empty() ? json::object() : json::parse(payload);
        const std::uint64_t id = next_id_++;
        ev["event"] = kind;
        ev["id"]    = id;
        const auto t = now();
        Pending p{id, kind, t + std::chrono::milliseconds(cfg_.request_timeout_ms), t,
                  canonical(ev), "", ""};
        if (ev.contains("msg")) {
            p.conv_id    = str_field(ev["msg"], "conversation_id");
            p.reply_with = str_field(ev["msg"], "reply_with");
        }
        pending_[id] = p;
        LOG_JSON("llm_request", {"agent", my_name_}, {"id", std::to_string(id)}, {"kind", kind});
        if (replaying_) replayRequest(p);
        else            writeLine(dump(ev));
    }
}

void PythonBehaviour::writeLine(const std::string& line)
{
    if (to_py_ < 0) return;
    std::string out = line + "\n";
    std::size_t off = 0;
    while (off < out.size()) {
        ssize_t r = ::write(to_py_, out.data() + off, out.size() - off);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) {
            if (errno == EPIPE) {
                std::cerr << "[PythonBehaviour] pipe brisé (script terminé)\n";
                done_ = true;
                restart();
            } else {
                perror("[PythonBehaviour] write");
            }
            return;
        }
        off += std::size_t(r);
    }
}

/* ------------------------------------------------------------------ */
/* Réponses (thread de l'agent)                                         */
/* ------------------------------------------------------------------ */

void PythonBehaviour::expireRequests()
{
    const auto t = now();
    for (auto it = pending_.begin(); it != pending_.end();) {
        if (t < it->second.deadline) { ++it; continue; }
        const std::uint64_t id = it->first;
        LOG_JSON("llm_timeout", {"agent", my_name_}, {"id", std::to_string(id)},
                 {"kind", it->second.kind});
        record(it->second, "null");   // au rejeu : même absence de réponse
        // La réponse, si elle arrive, sera ignorée.
        expired_.insert(id);                   // v2 : reconnue par son "re"
        if (protocol_ != 2) ++v1_late_to_skip_; // v1 : prochaine réponse sans id
        if (protocol_ == 2) {
            json ev;
            ev["event"] = "timeout";
            ev["id"]    = id;
            writeLine(dump(ev));
        }
        it = pending_.erase(it);
    }
    flushQueue();
}

void PythonBehaviour::onLine(const std::string& line)
{
    json j;
    try {
        j = json::parse(line);
    } catch (const json::exception&) {
        LOG_JSON("llm_bad_json", {"agent", my_name_}, {"line", line.substr(0, 200)});
        return;
    }
    if (!j.is_object()) {
        LOG_JSON("llm_bad_json", {"agent", my_name_}, {"line", line.substr(0, 200)});
        return;
    }

    try {
    if (j.contains("actions") || j.contains("re")) {          // protocole v2
        if (protocol_ == 0) protocol_ = 2;
        const json actions = j.value("actions", json::array());
        if (j.contains("re")) {
            const std::uint64_t id = j["re"].get<std::uint64_t>();
            if (expired_.erase(id)) {
                LOG_JSON("llm_late_response", {"agent", my_name_}, {"id", std::to_string(id)});
            } else if (pending_.count(id)) {
                record(pending_[id], dump(actions));
                pending_.erase(id);
                LOG_JSON("llm_response", {"agent", my_name_}, {"id", std::to_string(id)},
                         {"actions", std::to_string(actions.size())});
                runActions(dump(actions));
            } else {
                LOG_JSON("llm_unknown_re", {"agent", my_name_}, {"id", std::to_string(id)});
            }
        } else {
            LOG_JSON("llm_spontaneous", {"agent", my_name_},
                     {"actions", std::to_string(actions.size())});
            runActions(dump(actions));
        }
    } else if (j.contains("action")) {                        // protocole v1
        if (protocol_ == 0) protocol_ = 1;
        if (!v1_warned_) {
            v1_warned_ = true;
            LOG_JSON("python_protocol_v1", {"agent", my_name_}, {"script", cfg_.script});
            std::cerr << "[PythonBehaviour] " << cfg_.script
                      << " parle le protocole v1 (sans id) : accepté, à migrer vers v2\n";
        }
        if (v1_late_to_skip_ > 0) {
            --v1_late_to_skip_;
            LOG_JSON("llm_late_response", {"agent", my_name_}, {"id", "v1"});
        } else if (!pending_.empty()) {
            const std::uint64_t id = pending_.begin()->first;   // un seul en vol
            record(pending_.begin()->second, dump(json::array({j})));
            expired_.erase(id);
            pending_.erase(pending_.begin());
            LOG_JSON("llm_response", {"agent", my_name_}, {"id", std::to_string(id)},
                     {"actions", "1"});
            runAction(line);
        } else {
            runAction(line);   // réponse sans requête : traitée comme spontanée
        }
    } else {
        LOG_JSON("llm_bad_json", {"agent", my_name_}, {"line", line.substr(0, 200)});
    }
    } catch (const json::exception&) {   // ex. "re" qui n'est pas un entier
        LOG_JSON("llm_bad_json", {"agent", my_name_}, {"line", line.substr(0, 200)});
    }

    flushQueue();
    restart();   // laisser action() envoyer la suite (tick, file v1)
}

void PythonBehaviour::onEof()
{
    if (py_pid_ > 0) {
        int status = 0;
        for (int i = 0; i < 50; ++i) {
            pid_t r = ::waitpid(py_pid_, &status, WNOHANG);
            if (r == py_pid_) {
                if (WIFEXITED(status))   exit_status_ = WEXITSTATUS(status);
                if (WIFSIGNALED(status)) exit_status_ = 128 + WTERMSIG(status);
                py_pid_ = -1;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    }
    LOG_JSON("python_exit", {"agent", my_name_}, {"status", std::to_string(exit_status_)},
             {"expected", done_ ? "yes" : "no"});
    if (!done_) {
        std::cerr << "[PythonBehaviour] le script " << cfg_.script
                  << " s'est terminé (code " << exit_status_ << ")\n";
        done_ = true;
        restart();
    }
}

void PythonBehaviour::record(const Pending& p, const std::string& response_json)
{
    if (!record_) return;
    json line;
    line["request"]         = json::parse(p.request);
    line["conversation_id"] = p.conv_id;
    line["reply_with"]      = p.reply_with;
    line["response"]        = json::parse(response_json);
    line["latency_us"]      = time::toMicros(now()) - time::toMicros(p.sent_at);
    *record_ << dump(line) << "\n";
    record_->flush();
}

/* ------------------------------------------------------------------ */
/* Rejeu d'une cassette                                                 */
/* ------------------------------------------------------------------ */

void PythonBehaviour::loadCassette()
{
    std::ifstream in(cfg_.replay_path);
    if (!in) throw std::runtime_error("PythonBehaviour : cassette introuvable : " + cfg_.replay_path);
    std::string line;
    std::size_t n = 0, bad = 0;
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        json j = json::parse(line, nullptr, false);
        if (j.is_discarded() || !j.contains("request") || !j.contains("response")) { ++bad; continue; }
        ReplayEntry e;
        e.response   = dump(j["response"]);
        e.latency_us = j.value("latency_us", std::int64_t(0));
        e.conv_id    = j.value("conversation_id", std::string());
        e.reply_with = j.value("reply_with", std::string());
        cassette_[dump(j["request"])].push_back(std::move(e));
        ++n;
    }
    LOG_JSON("llm_replay_open", {"agent", my_name_}, {"path", cfg_.replay_path},
             {"entries", std::to_string(n)}, {"ignored", std::to_string(bad)});
}

void PythonBehaviour::replayRequest(const Pending& p)
{
    auto it = cassette_.find(p.request);
    if (it == cassette_.end() || it->second.empty()) {
        if (p.kind == "tick") {          // le nombre de ticks dépend du déroulement
            pending_.erase(p.id);
            return;
        }
        LOG_JSON("llm_replay_miss", {"agent", my_name_}, {"id", std::to_string(p.id)},
                 {"kind", p.kind}, {"request", p.request.substr(0, 200)});
        return;                          // expirera comme une absence de réponse
    }
    ReplayEntry e = std::move(it->second.front());   // même question : dans l'ordre
    it->second.pop_front();
    if (e.response == "null") return;   // enregistrée sans réponse : expirera aussi

    AsyncOptions opt;
    opt.sim_duration = cfg_.replay_latency ? *cfg_.replay_latency
                                           : laws::constant(time::Duration(e.latency_us));
    opt.label = "llm_replay";
    auto done = runAsync([] { return true; }, opt);
    replay_inflight_.push_back({p.id, done, std::move(e), p.conv_id, p.reply_with});
}

void PythonBehaviour::deliverReplays()
{
    for (auto it = replay_inflight_.begin(); it != replay_inflight_.end();) {
        if (!it->done->ready()) { ++it; continue; }
        if (!pending_.count(it->id)) {   // expirée avant la livraison
            LOG_JSON("llm_late_response", {"agent", my_name_}, {"id", std::to_string(it->id)});
            it = replay_inflight_.erase(it);
            continue;
        }
        // Identifiants de l'enregistrement -> ceux de la conversation courante.
        json actions = json::parse(it->entry.response);
        for (auto& a : actions) {
            if (!a.is_object() || !a.contains("msg") || !a["msg"].is_object()) continue;
            json& m = a["msg"];
            if (!it->entry.conv_id.empty() && m.value("conversation_id", "") == it->entry.conv_id)
                m["conversation_id"] = it->conv_id;
            if (!it->entry.reply_with.empty() && m.value("in_reply_to", "") == it->entry.reply_with)
                m["in_reply_to"] = it->reply_with;
        }
        pending_.erase(it->id);
        LOG_JSON("llm_response", {"agent", my_name_}, {"id", std::to_string(it->id)},
                 {"actions", std::to_string(actions.size())});
        it = replay_inflight_.erase(it);
        runActions(dump(actions));
    }
    flushQueue();
}

void PythonBehaviour::runActions(const std::string& json_actions_array)
{
    const json arr = json::parse(json_actions_array);
    if (!arr.is_array()) return;
    for (const auto& a : arr) runAction(dump(a));
}

void PythonBehaviour::runAction(const std::string& json_action)
{
    const json a = json::parse(json_action);
    const std::string act = str_field(a, "action");

    if (act.empty() || act == "noop") return;
    if (act == "delete")  { done_ = true; restart(); return; }
    if (act == "suspend") { this_agent->doSuspend(); return; }
    if (act == "wake")    { this_agent->doWake(); return; }
    if (act == "call") {
        auto it = a.find("args");
        const json args = (it == a.end() || it->is_null()) ? json::object() : *it;
        callTool(str_field(a, "tool"), str_field(a, "call_id"), dump(args));
        return;
    }
    if (act == "send") {
        const std::string to = str_field(a, "to");
        auto it = a.find("msg");
        if (to.empty() || it == a.end() || !it->is_object()) {
            LOG_JSON("llm_bad_action", {"agent", my_name_}, {"action", json_action.substr(0, 200)});
            return;
        }
        const json& m = *it;
        if (cfg_.validate_send && cfg_.tools) {
            json args;
            args["to"]  = to;
            args["msg"] = m;
            const tools::ToolResult v =
                cfg_.tools->validate(tools::ProposedAction{my_name_, "send", dump(args)});
            if (!v.ok) {
                LOG_JSON("action_rejected", {"agent", my_name_}, {"action", "send"},
                         {"to", to}, {"validator", v.rejected_by}, {"reason", v.error});
                json ev;
                ev["action"]      = "send";
                ev["args"]        = args;
                ev["error"]       = v.error;
                ev["rejected_by"] = v.rejected_by;
                submit("action_rejected", dump(ev));
                return;
            }
            LOG_JSON("action_validated", {"agent", my_name_}, {"action", "send"}, {"to", to},
                     {"validators", std::to_string(cfg_.tools->validatorCount())});
        }
        ACLMessage msg(ACLMessage::stringToPerformative(str_field(m, "performative")));
        msg.setSender(AgentIdentifier{my_name_});
        msg.addReceiver(AgentIdentifier{to});
        msg.setContent(str_field(m, "content"));
        if (auto v = str_field(m, "ontology");        !v.empty()) msg.setOntology(v);
        if (auto v = str_field(m, "language");        !v.empty()) msg.setLanguage(v);
        if (auto v = str_field(m, "conversation_id"); !v.empty()) msg.setConversationId(v);
        if (auto v = str_field(m, "in_reply_to");     !v.empty()) msg.setInReplyTo(v);
        if (auto v = str_field(m, "protocol");        !v.empty()) msg.setProtocol(v);
        this_agent->transport().send(to, msg);
        return;
    }
    LOG_JSON("llm_bad_action", {"agent", my_name_}, {"action", json_action.substr(0, 200)});
}

/* ------------------------------------------------------------------ */
/* Outils                                                               */
/* ------------------------------------------------------------------ */

void PythonBehaviour::callTool(const std::string& tool, const std::string& call_id,
                               const std::string& args_json)
{
    LOG_JSON("tool_call", {"agent", my_name_}, {"tool", tool}, {"call_id", call_id});

    const tools::ToolSpec* spec = cfg_.tools ? cfg_.tools->find(tool) : nullptr;
    if (!spec) {
        sendToolResult(tool, call_id, tools::ToolResult::failure("outil inconnu : " + tool));
        return;
    }
    // Arguments et validateurs vérifiés maintenant, sur le thread de l'agent :
    // un refus ne coûte pas de durée simulée et n'exécute rien.
    tools::ToolRegistry::Prepared p = cfg_.tools->prepare(tool, args_json, my_name_);
    if (!p.ok()) {
        sendToolResult(tool, call_id, p.refusal);
        return;
    }
    if (p.validated)
        LOG_JSON("action_validated", {"agent", my_name_}, {"action", tool}, {"call_id", call_id},
                 {"validators", std::to_string(cfg_.tools->validatorCount())});
    if (!spec->long_running) {
        sendToolResult(tool, call_id, p.run());
        return;
    }
    AsyncOptions opt;
    opt.sim_duration = spec->sim_duration;
    opt.label        = "tool:" + tool;
    auto res = runAsync([run = std::move(p.run)] { return run(); }, opt);
    tool_inflight_.push_back({tool, call_id, std::move(res)});
}

void PythonBehaviour::deliverTools()
{
    // Dans l'ordre des appels : à instant égal, l'ordre ne dépend pas des workers.
    for (auto it = tool_inflight_.begin(); it != tool_inflight_.end();) {
        if (!it->result->ready()) { ++it; continue; }
        tools::ToolResult r;
        try {
            r = it->result->get();
        } catch (const std::exception& e) {
            r = tools::ToolResult::failure(std::string("erreur de l'outil : ") + e.what());
        }
        const ToolInFlight done = std::move(*it);
        it = tool_inflight_.erase(it);
        sendToolResult(done.tool, done.call_id, r);
    }
}

void PythonBehaviour::sendToolResult(const std::string& tool, const std::string& call_id,
                                     const tools::ToolResult& r)
{
    if (!r.rejected_by.empty())
        LOG_JSON("action_rejected", {"agent", my_name_}, {"action", tool}, {"call_id", call_id},
                 {"validator", r.rejected_by}, {"reason", r.error});
    LOG_JSON("tool_result", {"agent", my_name_}, {"tool", tool}, {"call_id", call_id},
             {"ok", r.ok ? "true" : "false"});
    json ev;
    ev["tool"]    = tool;
    ev["call_id"] = call_id;
    ev["ok"]      = r.ok;
    if (r.ok) ev["content"] = json::parse(r.content, nullptr, false);
    else      ev["error"]   = r.error;
    if (!r.rejected_by.empty()) ev["rejected_by"] = r.rejected_by;
    submit("tool_result", dump(ev));
}

} // namespace python
} // namespace gagent
