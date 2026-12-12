/*
 * EnvClient.hpp - Client de l'Environnement gAgent (le tableau blanc)
 *
 * L'environnement tient des entrées : un id, un type (agent, object, ou un
 * nom libre), un auteur, des dates, un numéro de version et des attributs
 * JSON. Trois voies :
 *
 *   écritures   ZeroMQ PUSH -> PULL, non bloquantes, une ligne JSON par
 *               écriture (64 Ko au plus) ; ou par le socket avec accusé
 *               (Options::sync)
 *   lectures    socket Unix (ou TCP) : une commande (une ligne) par
 *               connexion, une réponse JSON (une ligne), puis fermeture
 *   événements  ZeroMQ PUB -> SUB, voir EnvSubscription
 *
 * Commandes de lecture :
 *   GET_AGENTS        {"width":N,"height":N,"agents":[...]} (agentview)
 *   GET_NSAP          {"count":N,"snaps":[{"seq":N,"timestamp":"..."},...]}
 *   GET <id>          {"found":bool,"version":V,"entry":{...}}
 *   QUERY <filtre>    {"version":V,"entries":[...]} ; filtre JSON :
 *                     {"type":"...","id_prefix":"...","where":{"clé":valeur}}
 *   SINCE <n>         {"epoch":E,"version":V,"reset":false,"events":[...]}
 *                     ou, si n est trop ancien : "reset":true et "entries"
 *   JOURNAL [n]       {"epoch":E,"version":V,"size":N,"events":[...]} : les n
 *                     derniers événements gardés (tous sans n)
 *   VERSION           {"epoch":E,"version":V}
 *   PEEK_NSAP <seq>   {"seq":N,"timestamp":"...","version":V,"entries":[...]}
 *   STATS             compteurs
 *   WRITE <json>      {"ok":true,"version":V} ou {"ok":false,"error":"..."}
 *
 * Espaces : un environnement par instance de plateforme (GAGENT_INSTANCE=x :
 * /tmp/gagent_x_env.sock, ipc:///tmp/gagent_x_env.in et .pub). Sans la
 * variable : /tmp/gagent_env.sock, ipc:///tmp/gagent_env.in et .pub.
 *
 * Auteur : c'est l'environnement qui le note, d'après le processus qui
 * écrit (pid donné par le noyau sur le socket local). Un processus prend le
 * nom de son agent à sa première écriture (EnvClient::setDefaultAuthor, posé
 * par Agent) ; ce nom lui reste, et un autre processus vivant ne peut pas le
 * prendre. Sans nom : "pid:<pid>". En TCP, le noyau ne dit rien : l'auteur
 * est "<nom>@<ip>".
 *
 * Diffusion : un canal par espace. Un message diffusé (broadcast) est reçu
 * par tous les abonnés (EnvSubscription, EnvWatchBehaviour), sauf ceux qui
 * s'en retirent (EnvFilter::broadcasts = false).
 *
 * Accès distant : l'environnement lancé avec GAGENT_ENV_PORT=N écoute aussi
 * en TCP (écritures N, événements N+1, lectures N+2) sur GAGENT_ENV_BIND
 * (défaut 127.0.0.1). Un client avec GAGENT_ENV_HOST=ip et GAGENT_ENV_PORT=N
 * passe par TCP.
 */

#ifndef GAGENT_ENVCLIENT_HPP_
#define GAGENT_ENVCLIENT_HPP_

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace gagent {
namespace platform {

/** Où joindre un environnement. */
struct EnvAddress {
    std::string space;               // nom d'espace : l'instance (GAGENT_INSTANCE)
    std::string host;                // client : vide = machine locale
    int         port = 0;            // TCP : écritures port, événements port+1, lectures port+2
    std::string bind = "127.0.0.1";  // environnement : adresse d'écoute TCP

    /** GAGENT_INSTANCE, GAGENT_ENV_HOST, GAGENT_ENV_PORT, GAGENT_ENV_BIND. */
    static EnvAddress fromEnvironment();
    /** Espace local <space> (sans GAGENT_ENV_HOST ni GAGENT_ENV_PORT). */
    static EnvAddress forSpace(const std::string& space);

    /** Lettres, chiffres, '_' et '-', 64 au plus ("" accepté). */
    static bool validSpace(const std::string& space);

    bool remote() const { return !host.empty() && port > 0; }

    std::string socketPath() const;     // /tmp/gagent[_<space>]_env.sock
    std::string ipcWriteEndpoint() const;
    std::string ipcEventEndpoint() const;
    std::string writeEndpoint() const;  // celui du client : ipc, ou tcp si remote()
    std::string eventEndpoint() const;
};

/** Options d'une écriture (EnvClient::Options). */
struct EnvWriteOptions {
    std::string  type;           // "" : type existant, sinon "object"
    std::int64_t ttl_ms = -1;    // < 0 : non précisé ; 0 : sans expiration
    bool         sync   = false; // true : par le socket, attend l'accusé
    std::string  default_id;     // put sans id : id pris si les attributs n'en ont pas
};

class EnvClient {
public:
    /** Taille maximale d'une écriture (la ligne JSON). */
    static constexpr std::size_t MAX_WRITE = 64 * 1024;
    /** Délai d'une lecture par le socket. */
    static constexpr int READ_TIMEOUT_MS = 5000;

    using Options = EnvWriteOptions;

    EnvClient();                          // EnvAddress::fromEnvironment()
    explicit EnvClient(EnvAddress addr);

    const EnvAddress& address() const { return addr_; }

    // -- Lectures : JSON, "" si l'environnement ne répond pas -----------------
    std::string getAgents();
    std::string getNsap();
    std::string get(const std::string& id);
    std::string query(const std::string& filter_json = "{}");
    std::string since(std::uint64_t version);
    std::string peekNsap(int seq);
    std::string stats();
    /** Les n derniers événements du journal (tous si n == 0). */
    std::string journal(std::size_t n = 0);
    /** Numéro de version courant, -1 si l'environnement ne répond pas. */
    std::int64_t version();

    // -- Écritures ------------------------------------------------------------
    // Sans Options::sync : envoi non bloquant, rend false si l'écriture est
    // refusée (trop grande, JSON invalide) ou perdue (file pleine). Avec
    // sync : rend true si l'environnement l'a appliquée.
    //
    // put remplace toute l'entrée. Avec un id vide, l'environnement prend la
    // valeur de la clé id de ses attributs (link_id), sinon le nom de
    // l'auteur : c'est ce que fait Agent::attributUpdated().
    bool put      (const std::string& id, const std::map<std::string, std::string>& attrs,
                   const Options& o = {});
    bool putJson  (const std::string& id, const std::string& attrs_json,
                   const Options& o = {});
    // merge ne remplace que les clés données ; une valeur JSON null retire la
    // clé (RFC 7396). L'entrée est créée si elle n'existe pas.
    bool merge    (const std::string& id, const std::map<std::string, std::string>& attrs,
                   const Options& o = {});
    bool mergeJson(const std::string& id, const std::string& attrs_json,
                   const Options& o = {});
    bool unset    (const std::string& id, const std::vector<std::string>& keys,
                   const Options& o = {});
    // remove efface l'entrée. Avec un id vide : efface les entrées du type
    // donné (défaut "agent") dont ce processus est l'auteur.
    bool remove   (const std::string& id, const Options& o = {});

    // Diffusion sur le canal de l'espace : un texte, ou une valeur JSON.
    bool broadcast    (const std::string& text, const Options& o = {});
    bool broadcastJson(const std::string& content_json, const Options& o = {});

    /** Nom de ce processus pour l'environnement (posé par Agent dans son processus). */
    static void setDefaultAuthor(const std::string& name);
    static std::string defaultAuthor();
    /** Écritures non bloquantes perdues par ce processus (file pleine). */
    static std::uint64_t droppedWrites();
    /** Livre les écritures en attente (300 ms au plus) et ferme ; avant _exit. */
    static void flush();

private:
    bool send(const std::string& op, const std::string& id, const std::string& attrs_json,
              const std::vector<std::string>& keys, const Options& o,
              const std::string& content_json = "");
    std::string request(const std::string& cmd);

    EnvAddress addr_;
};

/**
 * Abonnement aux événements de l'environnement.
 *
 * Événements (JSON) : "created", "updated", "deleted", "expired", chacun
 * avec "epoch", "version", "id", "type", "author", "time_ms", "entry",
 * "changed" (les clés changées), "old" et "new" (leurs valeurs avant et
 * après) ; "broadcast" avec "content". Tous les abonnés voient les
 * événements dans le même ordre : celui du numéro de version global. Un
 * abonné qui a manqué des
 * événements (numéros qui sautent, environnement relancé, NSAP restauré) se
 * rattrape seul : il reçoit les événements manqués, ou un événement "reset"
 * avec toutes les entrées ("entries") à reprendre.
 *
 * Filtre : par type, par id ou préfixe d'id, et par clés ("updated"
 * seulement si une de ces clés a changé ; created, deleted et expired
 * passent toujours). Les diffusions passent, sauf broadcasts = false.
 */
/** Filtre d'un abonnement (EnvSubscription::Filter). Champs vides : tout. */
struct EnvFilter {
    std::string type;
    std::string id;                 // id exact
    std::string id_prefix;
    std::vector<std::string> keys;  // "updated" seulement si une de ces clés a changé
    bool broadcasts = true;         // false : se retirer du canal de diffusion
};

class EnvSubscription {
public:
    using Filter = EnvFilter;

    /** from_version < 0 : à partir de maintenant. */
    explicit EnvSubscription(Filter f = Filter(),
                             EnvAddress addr = EnvAddress::fromEnvironment(),
                             std::int64_t from_version = -1);
    ~EnvSubscription();
    EnvSubscription(const EnvSubscription&) = delete;
    EnvSubscription& operator=(const EnvSubscription&) = delete;

    /**
     * Prochain événement (JSON), "" si aucun avant timeout_ms. Avec
     * timeout_ms <= 0 : sans attendre, mais ce qui est déjà arrivé est lu.
     */
    std::string next(int timeout_ms);

    /**
     * Abandonne les événements en attente et repart de l'état complet : le
     * prochain next() rend un événement "reset" avec toutes les entrées.
     */
    void resync();

    /** Dernier numéro de version vu. */
    std::uint64_t lastVersion() const;
    /** Rattrapages faits (événements manqués). */
    std::uint64_t resyncs() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace platform
} // namespace gagent

#endif /* GAGENT_ENVCLIENT_HPP_ */
