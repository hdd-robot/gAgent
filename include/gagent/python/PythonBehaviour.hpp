/*
 * PythonBehaviour.hpp - Behaviour dont la logique est déléguée à un script Python
 *
 * Le script reçoit des événements en JSON sur stdin (une ligne par
 * événement) et renvoie des actions en JSON sur stdout. Il peut appeler
 * n'importe quel LLM ; l'agent n'attend jamais le script : un thread
 * lecteur remet chaque réponse au thread de l'agent.
 *
 * -- Protocole v2 -----------------------------------------------------------
 *
 *  C++ -> Python : chaque événement porte un "id".
 *    {"event":"start","id":0,"protocol":2,"system_prompt":"...","model":"...",
 *     "max_tokens":200,"max_history":20}
 *    {"event":"message","id":7,"msg":{"performative":"request","sender":"alice",...}}
 *    {"event":"tick","id":8}
 *    {"event":"timeout","id":7}      réponse à 7 non reçue à temps : elle sera ignorée
 *    {"event":"stop","id":9}
 *
 *  Python -> C++ : une réponse rappelle l'id et porte une LISTE d'actions ;
 *  sans "re", ce sont des actions spontanées.
 *    {"re":7,"actions":[{"action":"send","to":"bob","msg":{...}}, ...]}
 *    {"actions":[{"action":"send",...}]}
 *
 *  Actions : noop, send (to, msg), delete, suspend, wake, call (outil).
 *
 * -- Outils (PythonConfig::tools) --------------------------------------------
 *
 *  L'événement start liste les outils au format MCP :
 *    {"event":"start",...,"tools":[{"name":"add","description":"...",
 *                                   "inputSchema":{...}}]}
 *  Le script appelle un outil par une action ; call_id est choisi par le
 *  script et rappelé dans le résultat :
 *    {"action":"call","tool":"add","args":{"a":2,"b":3},"call_id":"c1"}
 *  Le résultat est un événement, auquel le script répond comme aux autres :
 *    {"event":"tool_result","id":12,"call_id":"c1","tool":"add","ok":true,"content":5}
 *    {"event":"tool_result","id":13,"call_id":"c2","tool":"add","ok":false,
 *     "error":"argument manquant : b"}
 *  Outil inconnu, arguments invalides, exception : ok=false et la raison.
 *
 *  Garde-fou : un outil world_effect n'est exécuté que si les validateurs
 *  du registre l'acceptent ; sinon ok=false, "rejected_by" et la raison :
 *    {"event":"tool_result",...,"ok":false,"rejected_by":"capacite",
 *     "error":"refusé par capacite : B est plein"}
 *  Avec validate_send, un message refusé n'est pas envoyé et le script reçoit
 *    {"event":"action_rejected","id":14,"action":"send","args":{"to":...,"msg":...},
 *     "rejected_by":"...","error":"refusé par ... : ..."}
 *  Traces : action_validated, action_rejected.
 *  Un outil long_running s'exécute sur un worker (runAsync) ; en simulation,
 *  son résultat arrive après sim_duration. Au rejeu, les outils s'exécutent
 *  réellement : seules les réponses du LLM viennent de la cassette.
 *
 *  Une réponse arrivée après l'expiration de sa requête est ignorée et
 *  tracée (llm_late_response) : une réponse n'est jamais attribuée au
 *  mauvais événement.
 *
 * -- Protocole v1 (compatibilité) -------------------------------------------
 *
 *  Un script v1 répond {"action":...} sans id, exactement une fois par
 *  événement. Il reste accepté (avertissement python_protocol_v1) : un seul
 *  événement en vol à la fois, et après une expiration, la réponse tardive
 *  suivante est écartée - le décalage ne se propage plus.
 *
 * -- Usage -------------------------------------------------------------------
 *
 *  PythonConfig cfg;
 *  cfg.script     = "mon_agent.py";
 *  cfg.python     = "/home/moi/venvs/llm/bin/python";   // venv, conda...
 *  cfg.env["OPENAI_API_KEY"] = cle;
 *  addBehaviour(new PythonBehaviour(this, "mon-agent", cfg));
 *
 *  PythonBehaviour s'exécute sur le thread de l'agent (behaviour
 *  coopératif). Refusé en simulation : le script n'est pas déterministe.
 */

#ifndef GAGENT_PYTHON_PYTHONBEHAVIOUR_HPP_
#define GAGENT_PYTHON_PYTHONBEHAVIOUR_HPP_

#include <gagent/core/Behaviour.hpp>
#include <gagent/messaging/ACLMessage.hpp>
#include <gagent/tools/ToolRegistry.hpp>

#include <atomic>
#include <cstdint>
#include <deque>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <sys/types.h>
#include <thread>
#include <vector>

namespace gagent {
namespace python {

/** Lancement et réglages du script. */
struct PythonConfig {
    /** Chemin du script. */
    std::string script;
    /** Interpréteur : nom cherché dans le PATH, ou chemin (venv, conda). */
    std::string python = "python3";
    /** Arguments passés au script, après son chemin. */
    std::vector<std::string> args;
    /**
     * Variables ajoutées (ou remplacées) dans l'environnement du script. La
     * valeur de celles dont le nom contient KEY, TOKEN, SECRET ou PASSWORD
     * (majuscules ou minuscules) est déclarée à Logger::hideSecret() au
     * démarrage du behaviour (Logger::hideSecretVariables()) : elle
     * n'apparaît dans aucun journal.
     */
    std::map<std::string, std::string> env;
    /** Si vrai, le script ne reçoit que les variables de <env> (et PATH). */
    bool clear_env = false;
    /** Répertoire de travail du script (vide : celui de l'agent). */
    std::string cwd;

    /** Délai de réponse par événement, en ms. */
    int request_timeout_ms = 30000;
    /** Période des événements tick sans message (0 : pas de tick). */
    int tick_ms = 200;

    /**
     * Enregistrement (mode réel) : chaque échange terminé est ajouté à ce
     * fichier 'cassette' (une ligne JSON : question sans ce qui varie
     * d'une exécution à l'autre, réponse, temps de réponse).
     */
    std::string record_path;

    /**
     * Rejeu (simulation) : aucun script n'est lancé ; chaque question est
     * cherchée dans cette cassette et sa réponse livrée après le temps de
     * réponse enregistré (en temps virtuel). Question absente :
     * llm_replay_miss, puis expiration comme sans réponse.
     */
    std::string replay_path;
    /** Si présent, remplace le temps de réponse enregistré au rejeu. */
    std::optional<laws::DelayLaw> replay_latency;

    /** Outils proposés au script (action call) ; absent : aucun. */
    std::shared_ptr<tools::ToolRegistry> tools;
    /**
     * Soumettre aussi les messages ACL envoyés par le script (action send)
     * aux validateurs de <tools>, comme une action 'send' (args : to, msg).
     * Refus : message non envoyé, événement action_rejected au script.
     */
    bool validate_send = false;

    // Envoyé au script dans l'événement start
    std::string system_prompt;
    std::string model       = "gpt-4o-mini";
    int         max_tokens  = 200;
    int         max_history = 20;
};

class PythonBehaviour : public Behaviour {
public:
    /** Constructeur 1.x, conservé : interpréteur 'python3' du PATH. */
    PythonBehaviour(Agent*             ag,
                    const std::string& my_name,
                    const std::string& script_path,
                    const std::string& system_prompt = "",
                    const std::string& model         = "gpt-4o-mini",
                    int                max_tokens     = 200,
                    int                max_history    = 20,
                    int                tick_ms        = 200);

    /** Constructeur 2.0 : configuration complète. */
    PythonBehaviour(Agent* ag, const std::string& my_name, PythonConfig cfg);

    ~PythonBehaviour() override;

    void onStart() override;
    void action()  override;
    void onEnd()   override;
    bool done()    override { return done_; }

    // Lisibles depuis n'importe quel thread (supervision, tests).
    /** Version du protocole parlée par le script (0 : pas encore connue). */
    int protocolVersion() const { return protocol_.load(); }
    /** Code de sortie du script s'il s'est terminé (-1 sinon). */
    int exitStatus() const { return exit_status_.load(); }

private:
    struct Pending {
        std::uint64_t   id;
        std::string     kind;
        time::TimePoint deadline;
        time::TimePoint sent_at;
        std::string     request;      // question canonique (cassette)
        std::string     conv_id;      // identifiants d'origine du message
        std::string     reply_with;
    };

    /** Ajoute un échange à la cassette (response_json : liste d'actions ou "null"). */
    void record(const Pending& p, const std::string& response_json);

    // Rejeu
    struct ReplayEntry {
        std::string   response;      // liste d'actions JSON, ou "null"
        std::int64_t  latency_us = 0;
        std::string   conv_id;       // identifiants de l'enregistrement
        std::string   reply_with;
    };
    struct ReplayInFlight {
        std::uint64_t id;
        std::shared_ptr<AsyncResult<bool>> done;
        ReplayEntry   entry;
        std::string   conv_id;       // identifiants de la conversation courante
        std::string   reply_with;
    };
    void loadCassette();
    void replayRequest(const Pending& p);
    void deliverReplays();

    void spawn();
    void startReader();
    void stopProcess();

    /** Envoie un événement (le met en file si le script v1 est occupé). */
    void submit(const std::string& kind, std::string json_without_id);
    void flushQueue();
    void writeLine(const std::string& line);

    // Sur le thread de l'agent (via post) :
    void onLine(const std::string& line);
    void onEof();
    void expireRequests();
    void runActions(const std::string& json_actions_array);
    void runAction(const std::string& json_action);

    // Outils
    struct ToolInFlight {
        std::string tool, call_id;
        std::shared_ptr<AsyncResult<tools::ToolResult>> result;
    };
    std::string startPayload() const;
    void callTool(const std::string& tool, const std::string& call_id,
                  const std::string& args_json);
    void sendToolResult(const std::string& tool, const std::string& call_id,
                        const tools::ToolResult& r);
    void deliverTools();
    std::vector<ToolInFlight> tool_inflight_;

    std::string my_name_;
    PythonConfig cfg_;
    std::atomic<bool> done_{false};

    pid_t py_pid_  = -1;
    int   to_py_   = -1;
    int   from_py_ = -1;
    std::thread       reader_;
    std::atomic<bool> stopping_{false};

    std::atomic<int> protocol_{0};       // 0 inconnu, 1 ou 2
    std::atomic<int> exit_status_{-1};
    std::uint64_t next_id_ = 0;
    std::map<std::uint64_t, Pending> pending_;   // en vol, par id
    std::set<std::uint64_t> expired_;            // v2 : réponses à ignorer
    int v1_late_to_skip_ = 0;                    // v1 : réponses tardives à écarter
    std::deque<std::pair<std::string, std::string>> queue_;  // v1 : (type, contenu) en attente
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);  // gardé par les closures postées
    std::unique_ptr<std::ofstream> record_;                        // cassette en écriture
    bool replaying_ = false;
    std::map<std::string, std::deque<ReplayEntry>> cassette_;      // question canonique -> réponses
    std::vector<ReplayInFlight> replay_inflight_;
    std::optional<time::TimePoint> next_tick_;
    bool v1_warned_ = false;
};

} // namespace python
} // namespace gagent

#endif /* GAGENT_PYTHON_PYTHONBEHAVIOUR_HPP_ */
