/*
 * ContentLanguage.hpp - Langues de contenu comprises par un agent
 *
 *   void setup() override {
 *       languages().add("pddl", [](const std::string& text, const std::string&) {
 *           return text.empty() ? "contenu vide" : "";   // vide : valide
 *       });
 *       addBehaviour(new MonServeur(this, "bob"));
 *   }
 *
 * Dès qu'une langue est enregistrée, les participants (Request, Query,
 * Contract Net, Propose, Subscribe) répondent NOT_UNDERSTOOD à une demande
 * dont la langue est inconnue ou le contenu invalide, sans appeler le code de
 * l'application :
 *
 *   (unsupported-language scheme)
 *   (invalid-content contenu vide)
 *
 * Sans langue enregistrée, rien n'est vérifié. Une demande sans :language est
 * toujours transmise. Les noms sont comparés tels quels.
 */

#ifndef GAGENT_MESSAGING_CONTENTLANGUAGE_HPP_
#define GAGENT_MESSAGING_CONTENTLANGUAGE_HPP_

#include <gagent/messaging/ACLMessage.hpp>

#include <exception>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace gagent {
namespace messaging {

class ContentLanguage {
public:
    virtual ~ContentLanguage() = default;

    /** Nom, tel qu'il figure dans :language. */
    virtual std::string name() const = 0;

    /**
     * Autres noms sous lesquels la langue est reconnue dans :language (par
     * exemple "fipa-sl0" pour "fipa-sl"). Ils ne sont pas publiés au DF.
     */
    virtual std::vector<std::string> aliases() const { return {}; }

    /** Vide si <text> est valide, sinon la raison. Une exception vaut refus. */
    virtual std::string validate(const std::string& /*text*/,
                                 const std::string& /*ontology*/) const { return ""; }
};

/** Registre des langues d'un agent (Agent::languages()) ; thread-safe. */
class ContentLanguages {
public:
    using Validator = std::function<std::string(const std::string& text,
                                                const std::string& ontology)>;

    /** Ajoute une langue, ou remplace celle de même nom. */
    void add(std::shared_ptr<const ContentLanguage> language) {
        if (!language) throw std::invalid_argument("ContentLanguages : langue nulle");
        const std::string name = language->name();
        // Le nom est un mot de l'ACL et du protocole du DF.
        if (name.empty() || name.find_first_of(" \t\r\n()\"") != std::string::npos)
            throw std::invalid_argument("ContentLanguages : nom invalide '" + name + "'");
        const std::vector<std::string> others = language->aliases();
        std::lock_guard<std::mutex> lk(m_);
        for (auto it = aliases_.begin(); it != aliases_.end();)
            it = it->second == name ? aliases_.erase(it) : std::next(it);
        for (const auto& a : others) aliases_[a] = name;
        languages_[name] = std::move(language);
    }

    void add(const std::string& name, Validator validate = nullptr) {
        add(std::make_shared<Simple>(name, std::move(validate)));
    }

    bool has(const std::string& name) const {
        std::lock_guard<std::mutex> lk(m_);
        return languages_.count(name) != 0 || aliases_.count(name) != 0;
    }

    std::vector<std::string> names() const {
        std::lock_guard<std::mutex> lk(m_);
        std::vector<std::string> out;
        for (const auto& l : languages_) out.push_back(l.first);
        return out;
    }

    /** Raison de ne pas comprendre <msg>, ou nullopt s'il est compris. */
    std::optional<std::string> problem(const ACLMessage& msg) const {
        const std::string name = msg.getLanguage();
        std::shared_ptr<const ContentLanguage> language;
        {
            std::lock_guard<std::mutex> lk(m_);
            if (languages_.empty() || name.empty()) return std::nullopt;
            auto it = languages_.find(name);
            if (it == languages_.end()) {
                auto alias = aliases_.find(name);
                if (alias != aliases_.end()) it = languages_.find(alias->second);
            }
            if (it == languages_.end()) return "(unsupported-language " + name + ")";
            language = it->second;
        }
        std::string why;   // hors verrou : code de l'application
        try {
            why = language->validate(msg.getContent(), msg.getOntology());
        } catch (const std::exception& e) {
            why = *e.what() ? e.what() : "exception";
        }
        if (why.empty()) return std::nullopt;
        return "(invalid-content " + why + ")";
    }

private:
    struct Simple : ContentLanguage {
        std::string n;
        Validator   v;
        Simple(std::string name, Validator validate) : n(std::move(name)), v(std::move(validate)) {}
        std::string name() const override { return n; }
        std::string validate(const std::string& t, const std::string& o) const override {
            return v ? v(t, o) : "";
        }
    };

    mutable std::mutex m_;
    std::map<std::string, std::shared_ptr<const ContentLanguage>> languages_;
    std::map<std::string, std::string> aliases_;   // autre nom -> nom de la langue
};

} // namespace messaging
} // namespace gagent

#endif /* GAGENT_MESSAGING_CONTENTLANGUAGE_HPP_ */
