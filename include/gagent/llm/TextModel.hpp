/*
 * TextModel.hpp - Un texte au LLM, un texte en retour, et la cassette
 *
 * Sans agent ni script autour : utile quand un seul agent parle au LLM et
 * n'a besoin que de « voici le contexte, voici la question ».
 *
 *   llm::PythonModelConfig cfg;
 *   cfg.provider = "anthropic";                 // anthropic, openai, ollama, echo
 *   auto live = std::make_shared<llm::PythonModel>(cfg);
 *
 *   // Première fois : appel réel, réponse enregistrée sous son étiquette.
 *   // Ensuite : même réponse, relue sans réseau ni coût.
 *   llm::Cassette model("passerelle.cassette", llm::Cassette::Mode::Auto, live);
 *
 *   llm::TextRequest q;
 *   q.label  = "plan-1";
 *   q.system = "Tu es concis.";
 *   q.prompt = "Résume ce plan : ...";
 *   std::string reponse = model.complete(q);
 *
 * complete() attend la réponse : dans un behaviour, l'appeler par runAsync().
 * En simulation, une cassette en Replay rend la réponse sans thread ni
 * réseau : la trace reste reproductible.
 *
 * Toutes les classes sont thread-safe.
 */

#ifndef GAGENT_LLM_TEXTMODEL_HPP_
#define GAGENT_LLM_TEXTMODEL_HPP_

#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>

namespace gagent {
namespace llm {

/** Une question. */
struct TextRequest {
    /** Étiquette de l'appel : sa clé dans une cassette. */
    std::string label;
    std::string system;     // prompt système (facultatif)
    std::string prompt;
    std::string model;      // vide : celui du modèle
    int         max_tokens = 0;   // 0 : celui du fournisseur

    bool operator==(const TextRequest& o) const {
        return label == o.label && system == o.system && prompt == o.prompt &&
               model == o.model && max_tokens == o.max_tokens;
    }
};

/** Le LLM n'a pas répondu : panne, refus, délai, question absente au rejeu. */
class LlmError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class TextModel {
public:
    virtual ~TextModel() = default;
    /** Réponse du LLM ; lève LlmError s'il n'y en a pas. */
    virtual std::string complete(const TextRequest& request) = 0;
};

// -- Fournisseurs de gagent_py ---------------------------------------------------

struct PythonModelConfig {
    /** anthropic, openai, ollama ou echo (sans LLM, pour essayer). */
    std::string provider;
    /** Modèle par défaut (TextRequest::model l'emporte). */
    std::string model;
    /**
     * Interpréteur : chemin (venv, conda), ou nom cherché dans le PATH donné
     * au fils (celui du processus, ou celui de <env> s'il en fixe un).
     */
    std::string python = "python3";
    /**
     * Dossier qui contient gagent_py (par exemple <dist>/python), ajouté au
     * PYTHONPATH ; vide : gagent_py doit déjà être importable.
     */
    std::string module_dir;
    /**
     * Variables ajoutées à l'environnement (clé d'API...). La valeur de
     * celles dont le nom contient KEY, TOKEN, SECRET ou PASSWORD (majuscules
     * ou minuscules) est déclarée à Logger::hideSecret() à la construction
     * du PythonModel : elle n'apparaît dans aucun journal.
     */
    std::map<std::string, std::string> env;
    /** Au-delà, envoi de la question compris, l'appel est abandonné (LlmError). */
    int timeout_ms = 120000;
};

/**
 * Chaque appel lance « python -m gagent_py.complete », qui interroge le
 * fournisseur et rend la réponse. Le SDK du fournisseur doit être installé
 * pour cet interpréteur.
 *
 * La question et la réponse sont de l'UTF-8 ; une question qui n'en est pas
 * est refusée (LlmError), jamais modifiée.
 */
class PythonModel : public TextModel {
public:
    explicit PythonModel(PythonModelConfig config);
    std::string complete(const TextRequest& request) override;
private:
    PythonModelConfig cfg_;
};

// -- Cassette ----------------------------------------------------------------------

/**
 * Enregistre les réponses par étiquette, et les rejoue à l'identique.
 * Fichier : une ligne JSON par échange (la question entière et la réponse).
 * Une étiquette appelée plusieurs fois rend ses réponses dans l'ordre.
 *
 * Au rejeu, une question différente de celle enregistrée sous la même
 * étiquette est refusée (LlmError) : la réponse ne lui correspondrait plus.
 * Ce refus ne consomme rien : la réponse reste pour la question d'origine.
 *
 * Un texte qui n'est pas de l'UTF-8 valide n'est pas enregistré (LlmError).
 */
class Cassette : public TextModel {
public:
    enum class Mode {
        Record,   ///< tout appel va au LLM ; la cassette est réécrite
        Replay,   ///< rien ne va au LLM ; réponse absente : LlmError
        Auto,     ///< rejoue ce qui est enregistré, enregistre le reste
    };

    /**
     * @param live  le vrai LLM ; inutile en Replay
     * Lève LlmError si le fichier ne peut être lu (Replay ; Auto s'il existe)
     * ou écrit (Record, Auto). En Auto, un fichier absent est créé, vide :
     * le défaut d'écriture se voit ici, avant tout appel au LLM.
     */
    Cassette(std::string path, Mode mode, std::shared_ptr<TextModel> live = nullptr);

    /** Lève std::invalid_argument sans étiquette. */
    std::string complete(const TextRequest& request) override;

    /** Réponses enregistrées pas encore rejouées pour <label>. */
    std::size_t remaining(const std::string& label) const;

private:
    struct Entry {
        TextRequest request;
        std::string text;
    };
    void append(const Entry& e);

    std::string path_;
    Mode        mode_;
    std::shared_ptr<TextModel> live_;
    mutable std::mutex m_;
    std::map<std::string, std::deque<Entry>> tape_;
};

} // namespace llm
} // namespace gagent

#endif /* GAGENT_LLM_TEXTMODEL_HPP_ */
