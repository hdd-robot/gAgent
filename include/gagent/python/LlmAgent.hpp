/*
 * LlmAgent.hpp - Agent dont les décisions viennent d'un LLM
 *
 * Un LlmAgent est un agent gAgent comme les autres ; il assemble pour
 * l'utilisateur les pièces d'un agent LLM :
 *   - le behaviour qui parle au script (PythonBehaviour) ;
 *   - les outils proposés au LLM (tools::ToolRegistry) ;
 *   - le garde-fou : les validateurs des outils qui agissent sur le monde.
 *
 * Pour créer un agent LLM, on hérite de LlmAgent et on remplit des
 * méthodes ; seule configure() est obligatoire.
 *
 *  class Coordinateur : public python::LlmAgent {
 *  protected:
 *      void configure(python::PythonConfig& cfg) override {
 *          cfg.script        = "coordinateur.py";
 *          cfg.system_prompt = "Tu répartis des tâches entre des exécutants.";
 *      }
 *      void declareTools(tools::ToolRegistry& outils) override {
 *          outils.add(specAssign(), [this](const std::string& args) { return confier(args); });
 *      }
 *      void declareValidators(tools::ToolRegistry& outils) override {
 *          outils.addValidator(std::make_shared<tools::FunctionValidator>("capacite", ...));
 *      }
 *      void setupBehaviours() override {
 *          addBehaviour(new MonProtocole(this));   // le LLM et d'autres behaviours
 *      }
 *  };
 *
 *  Coordinateur c;
 *  c.setAgentName("coordinateur");
 *  c.init();
 *
 * Les messages réclamés par aucun autre behaviour de l'agent (sur la file
 * du nom de l'agent) vont au LLM : un protocole ajouté dans
 * setupBehaviours() garde ses conversations, le LLM reçoit le reste.
 *
 * Pour mélanger librement un LLM et d'autres comportements dans un agent
 * quelconque, PythonBehaviour reste utilisable directement.
 */

#ifndef GAGENT_PYTHON_LLMAGENT_HPP_
#define GAGENT_PYTHON_LLMAGENT_HPP_

#include <gagent/core/Agent.hpp>
#include <gagent/python/PythonBehaviour.hpp>
#include <gagent/tools/ToolRegistry.hpp>

#include <memory>

namespace gagent {
namespace python {

class LlmAgent : public Agent {
public:
    LlmAgent() = default;
    ~LlmAgent() override;

    LlmAgent(const LlmAgent&) = delete;
    LlmAgent& operator=(const LlmAgent&) = delete;

    /** Outils de l'agent (remplis par declareTools / declareValidators). */
    tools::ToolRegistry&       tools()       { return *tools_; }
    const tools::ToolRegistry& tools() const { return *tools_; }

    /** Le behaviour qui parle au LLM (nullptr avant setup()). */
    PythonBehaviour* llm() const { return llm_.get(); }

protected:
    /** Obligatoire : script, interpréteur, prompt, modèle, délais, cassette... */
    virtual void configure(PythonConfig& cfg) = 0;

    /** Outils proposés au LLM (facultatif). */
    virtual void declareTools(tools::ToolRegistry& tools) { (void)tools; }

    /** Garde-fou : validateurs des outils world_effect (facultatif). */
    virtual void declareValidators(tools::ToolRegistry& tools) { (void)tools; }

    /** Autres behaviours de l'agent, ajoutés après celui du LLM (facultatif). */
    virtual void setupBehaviours() {}

private:
    /** Assemble l'agent ; les méthodes ci-dessus remplacent setup(). */
    void setup() final;

    std::shared_ptr<tools::ToolRegistry> tools_ = std::make_shared<tools::ToolRegistry>();
    std::unique_ptr<PythonBehaviour>     llm_;
};

} // namespace python
} // namespace gagent

#endif /* GAGENT_PYTHON_LLMAGENT_HPP_ */
