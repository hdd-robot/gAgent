/*
 * ToolRegistry.hpp — Outils qu'un agent met à la disposition d'un LLM
 *
 * Un outil est une fonction nommée, décrite pour le LLM : un nom, une
 * description, et le schéma JSON de ses arguments. La description suit le
 * format des outils MCP (Model Context Protocol) : name, description,
 * inputSchema.
 *
 * Le registre est indépendant de la façon d'appeler le LLM : PythonBehaviour
 * l'utilise (action « call », événement « tool_result »), et tout autre
 * client peut faire de même.
 *
 * ── Usage ───────────────────────────────────────────────────────────────────
 *
 *  auto outils = std::make_shared<tools::ToolRegistry>();
 *
 *  tools::ToolSpec s;
 *  s.name         = "add";
 *  s.description  = "Additionne deux nombres";
 *  s.input_schema = R"({"type":"object",
 *                       "properties":{"a":{"type":"number"},"b":{"type":"number"}},
 *                       "required":["a","b"]})";
 *  outils->add(s, [](const std::string& args) {
 *      // args : objet JSON conforme au schéma (texte)
 *      return tools::ToolResult::success(calcul(args));   // résultat : texte JSON
 *  });
 *
 * Les arguments et les résultats circulent sous forme de texte JSON : le
 * registre n'impose aucune bibliothèque JSON au code de l'agent.
 *
 * Vérification des arguments (minimale, sans dépendance) : un objet JSON ;
 * les clés de « required » présentes ; pour chaque clé décrite dans
 * « properties » avec un « type » simple (string, number, integer, boolean,
 * object, array, null), le bon type. Le reste du schéma est transmis au LLM
 * mais n'est pas vérifié.
 *
 * ── Garde-fou : le LLM propose, les validateurs vérifient, l'agent exécute ──
 *
 *  Un outil marqué world_effect (il agit sur le monde : confier une tâche,
 *  déplacer un objet…) n'est exécuté que si TOUS les validateurs du registre
 *  l'acceptent, dans l'ordre où ils ont été ajoutés. Au premier refus, la
 *  fonction n'est pas appelée et l'appel échoue avec la raison :
 *      « refusé par <validateur> : <raison> »   (ToolResult::rejected_by)
 *  Le LLM reçoit cette raison et peut proposer autre chose. Un validateur
 *  qui lève une exception refuse. Un outil sans world_effect n'est pas
 *  soumis aux validateurs ; sans validateur, un outil world_effect
 *  s'exécute.
 *
 *  outils->addValidator(std::make_shared<tools::FunctionValidator>(
 *      "capacite", [&](const tools::ProposedAction& a) {
 *          return plein(a) ? tools::Verdict::reject("l'exécutant est plein")
 *                          : tools::Verdict::accept();
 *      }));
 *
 * Fils d'exécution : remplir le registre avant le démarrage de l'agent ; il
 * n'est ensuite que lu. Les validateurs s'exécutent sur le thread de l'agent
 * qui appelle l'outil (un registre partagé entre agents d'un même processus
 * doit donc avoir des validateurs sûrs entre threads). Un outil
 * « long_running » s'exécute sur un worker (runAsync), après validation :
 * sa fonction doit alors pouvoir tourner hors du thread de l'agent.
 */

#ifndef GAGENT_TOOLS_TOOLREGISTRY_HPP_
#define GAGENT_TOOLS_TOOLREGISTRY_HPP_

#include <gagent/random/Laws.hpp>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace gagent {
namespace tools {

/** Description d'un outil (format des outils MCP). */
struct ToolSpec {
    /**
     * Nom unique : 1 à 64 lettres, chiffres, « _ » ou « - » (règle commune
     * aux API d'outils d'OpenAI, d'Anthropic et d'Ollama).
     */
    std::string name;
    /** Ce que fait l'outil, pour le LLM. */
    std::string description;
    /** Schéma JSON des arguments (texte) ; par défaut, aucun argument. */
    std::string input_schema = R"({"type":"object","properties":{}})";

    /** Agit sur le monde : soumis aux validateurs avant chaque exécution. */
    bool world_effect = false;

    /**
     * Calcul long : exécuté par runAsync, sans bloquer l'agent. En
     * simulation, son résultat est livré après sim_duration (temps virtuel).
     */
    bool long_running = false;
    std::optional<laws::DelayLaw> sim_duration;
};

/** Résultat d'un appel d'outil. */
struct ToolResult {
    bool        ok = true;
    /** Résultat (texte JSON : objet, liste, nombre, chaîne entre guillemets…). */
    std::string content = "null";
    /** Raison de l'échec, si !ok. */
    std::string error;
    /** Si l'échec est un refus : nom du validateur qui a refusé. */
    std::string rejected_by;

    static ToolResult success(std::string json_content = "null") {
        return ToolResult{true, std::move(json_content), "", ""};
    }
    static ToolResult failure(std::string reason) {
        return ToolResult{false, "null", std::move(reason), ""};
    }
    static ToolResult rejected(const std::string& validator, const std::string& reason) {
        return ToolResult{false, "null", "refusé par " + validator + " : " + reason, validator};
    }
};

/** Action proposée (par un LLM), soumise aux validateurs. */
struct ProposedAction {
    /** Agent au nom duquel l'action serait faite (peut être vide). */
    std::string agent;
    /** Nom de l'outil (ou « send » pour un message ACL, voir PythonConfig). */
    std::string tool;
    /** Arguments (texte JSON, déjà conformes au schéma de l'outil). */
    std::string args_json;
};

/** Décision d'un validateur. */
struct Verdict {
    bool        accepted = true;
    std::string reason;

    static Verdict accept() { return Verdict{true, ""}; }
    static Verdict reject(std::string reason) { return Verdict{false, std::move(reason)}; }
};

/**
 * @brief Garde-fou : accepte ou refuse une action proposée, avant son
 * exécution. Interface générique ; l'agent fournit ses propres règles.
 */
class IActionValidator {
public:
    virtual ~IActionValidator() = default;
    /** Nom court, repris dans la raison d'un refus et dans la trace. */
    virtual std::string name() const = 0;
    virtual Verdict validate(const ProposedAction& action) = 0;
};

/** Validateur écrit comme une simple fonction. */
class FunctionValidator : public IActionValidator {
public:
    using Fn = std::function<Verdict(const ProposedAction&)>;
    FunctionValidator(std::string name, Fn fn) : name_(std::move(name)), fn_(std::move(fn)) {}
    std::string name() const override { return name_; }
    Verdict validate(const ProposedAction& a) override { return fn_(a); }
private:
    std::string name_;
    Fn          fn_;
};

/** Fonction d'un outil : arguments (texte JSON) → résultat. */
using ToolFn = std::function<ToolResult(const std::string& args_json)>;

class ToolRegistry {
public:
    /**
     * Ajoute un outil. Lève std::invalid_argument si le nom est vide,
     * invalide ou déjà pris, ou si input_schema n'est pas un objet JSON.
     */
    void add(ToolSpec spec, ToolFn fn);

    bool empty() const { return tools_.empty(); }
    std::size_t size() const { return tools_.size(); }

    /** Description de l'outil, ou nullptr s'il n'existe pas. */
    const ToolSpec* find(const std::string& name) const;

    /** Noms des outils, triés. */
    std::vector<std::string> names() const;

    /**
     * Liste des outils au format MCP (texte JSON) :
     *   [{"name":…,"description":…,"inputSchema":{…}}, …]
     */
    std::string describe() const;

    /**
     * Vérifie les arguments d'un outil (voir l'en-tête). Retourne "" s'ils
     * conviennent, sinon la raison.
     */
    std::string checkArgs(const std::string& name, const std::string& args_json) const;

    /**
     * Appelle un outil, sur le thread courant : outil inconnu, arguments
     * invalides, exception levée ou résultat qui n'est pas du JSON
     * → ToolResult::failure avec la raison. Ne lève jamais.
     */
    ToolResult call(const std::string& name, const std::string& args_json,
                    const std::string& agent = "") const;

    /** Ajoute un validateur (garde-fou des outils world_effect). */
    void addValidator(std::shared_ptr<IActionValidator> v);
    std::size_t validatorCount() const { return validators_.size(); }

    /**
     * Soumet une action à tous les validateurs, dans l'ordre d'ajout.
     * Retourne success() si tous acceptent, sinon rejected() au premier refus
     * (une exception du validateur vaut refus).
     */
    ToolResult validate(const ProposedAction& action) const;

    /**
     * Appel préparé : vérifications faites maintenant (outil, arguments,
     * validateurs si world_effect), exécution plus tard — éventuellement sur
     * un worker. call() = prepare() puis run().
     */
    struct Prepared {
        /** Échec ou refus, si run est vide. */
        ToolResult refusal;
        /** Exécute la fonction de l'outil ; ne lève jamais. */
        std::function<ToolResult()> run;
        /** Vrai si l'outil est world_effect et que les validateurs ont accepté. */
        bool validated = false;
        bool ok() const { return bool(run); }
    };
    Prepared prepare(const std::string& name, const std::string& args_json,
                     const std::string& agent = "") const;

private:
    struct Entry {
        ToolSpec spec;
        ToolFn   fn;
    };
    std::map<std::string, Entry> tools_;
    std::vector<std::shared_ptr<IActionValidator>> validators_;
};

} // namespace tools
} // namespace gagent

#endif /* GAGENT_TOOLS_TOOLREGISTRY_HPP_ */
