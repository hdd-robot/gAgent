/*
 * LlmAgent.cpp - voir include/gagent/python/LlmAgent.hpp.
 */

#include <gagent/python/LlmAgent.hpp>

#include <stdexcept>

namespace gagent {
namespace python {

LlmAgent::~LlmAgent()
{
    // Le behaviour (et son script) avant les boîtes aux lettres de l'agent.
    llm_.reset();
}

void LlmAgent::setup()
{
    if (llm_) throw std::logic_error("LlmAgent : setup() appelé deux fois");

    PythonConfig cfg;
    configure(cfg);
    declareTools(*tools_);
    declareValidators(*tools_);
    if (cfg.tools && cfg.tools != tools_)
        throw std::logic_error(
            "LlmAgent : déclarer les outils dans declareTools(), pas dans PythonConfig::tools");
    cfg.tools = tools_;

    llm_ = std::make_unique<PythonBehaviour>(this, getAgentId().getAgentName(), std::move(cfg));
    addBehaviour(llm_.get());
    setupBehaviours();
}

} // namespace python
} // namespace gagent
