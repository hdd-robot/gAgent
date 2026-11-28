/*
 * ToolRegistry.cpp - voir include/gagent/tools/ToolRegistry.hpp.
 */

#include <gagent/tools/ToolRegistry.hpp>

#include <nlohmann/json.hpp>

#include <cmath>
#include <stdexcept>

namespace gagent {
namespace tools {

using json = nlohmann::json;

namespace {

bool valid_name(const std::string& n)
{
    // Règle commune aux API d'outils des LLM (OpenAI, Anthropic, Ollama).
    if (n.empty() || n.size() > 64) return false;
    for (char c : n) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}

/** Le type JSON simple d'une valeur correspond-il à <type> ? (type inconnu : oui) */
bool has_type(const json& v, const std::string& type)
{
    if (type == "string")  return v.is_string();
    if (type == "number")  return v.is_number();
    if (type == "integer") return v.is_number_integer() || v.is_number_unsigned() ||
                                  (v.is_number_float() && std::isfinite(v.get<double>()) &&
                                   std::trunc(v.get<double>()) == v.get<double>());
    if (type == "boolean") return v.is_boolean();
    if (type == "object")  return v.is_object();
    if (type == "array")   return v.is_array();
    if (type == "null")    return v.is_null();
    return true;
}

} // namespace

void ToolRegistry::add(ToolSpec spec, ToolFn fn)
{
    if (!valid_name(spec.name))
        throw std::invalid_argument("ToolRegistry : nom d'outil invalide : '" + spec.name + "'");
    if (tools_.count(spec.name))
        throw std::invalid_argument("ToolRegistry : outil déjà déclaré : " + spec.name);
    if (!fn)
        throw std::invalid_argument("ToolRegistry : fonction vide pour l'outil " + spec.name);
    const json schema = json::parse(spec.input_schema, nullptr, false);
    if (schema.is_discarded() || !schema.is_object())
        throw std::invalid_argument("ToolRegistry : input_schema de " + spec.name +
                                    " n'est pas un objet JSON");
    std::string name = spec.name;
    tools_.emplace(std::move(name), Entry{std::move(spec), std::move(fn)});
}

const ToolSpec* ToolRegistry::find(const std::string& name) const
{
    auto it = tools_.find(name);
    return it == tools_.end() ? nullptr : &it->second.spec;
}

std::vector<std::string> ToolRegistry::names() const
{
    std::vector<std::string> v;
    for (auto& [n, e] : tools_) v.push_back(n);
    return v;
}

std::string ToolRegistry::describe() const
{
    json arr = json::array();
    for (auto& [n, e] : tools_) {
        json t;
        t["name"]        = n;
        t["description"] = e.spec.description;
        t["inputSchema"] = json::parse(e.spec.input_schema);
        arr.push_back(std::move(t));
    }
    return arr.dump();
}

std::string ToolRegistry::checkArgs(const std::string& name, const std::string& args_json) const
{
    auto it = tools_.find(name);
    if (it == tools_.end()) return "outil inconnu : " + name;

    const json args = json::parse(args_json, nullptr, false);
    if (args.is_discarded()) return "arguments : JSON invalide";
    if (!args.is_object())   return "arguments : un objet JSON est attendu";

    const json schema = json::parse(it->second.spec.input_schema);
    if (auto req = schema.find("required"); req != schema.end() && req->is_array())
        for (const auto& k : *req)
            if (k.is_string() && !args.contains(k.get<std::string>()))
                return "argument manquant : " + k.get<std::string>();

    if (auto props = schema.find("properties"); props != schema.end() && props->is_object())
        for (auto& [k, p] : props->items()) {
            auto v = args.find(k);
            if (v == args.end() || !p.is_object()) continue;
            auto t = p.find("type");
            if (t == p.end() || !t->is_string()) continue;
            if (!has_type(*v, t->get<std::string>()))
                return "argument " + k + " : type " + t->get<std::string>() + " attendu";
        }
    return "";
}

void ToolRegistry::addValidator(std::shared_ptr<IActionValidator> v)
{
    if (!v) throw std::invalid_argument("ToolRegistry : validateur nul");
    validators_.push_back(std::move(v));
}

ToolResult ToolRegistry::validate(const ProposedAction& action) const
{
    for (const auto& v : validators_) {
        Verdict d;
        try {
            d = v->validate(action);
        } catch (const std::exception& e) {
            return ToolResult::rejected(v->name(), std::string("erreur du validateur : ") + e.what());
        } catch (...) {
            return ToolResult::rejected(v->name(), "erreur du validateur");
        }
        if (!d.accepted)
            return ToolResult::rejected(v->name(), d.reason.empty() ? "action refusée" : d.reason);
    }
    return ToolResult::success();
}

ToolRegistry::Prepared ToolRegistry::prepare(const std::string& name, const std::string& args_json,
                                             const std::string& agent) const
{
    Prepared p;
    if (std::string err = checkArgs(name, args_json); !err.empty()) {
        p.refusal = ToolResult::failure(err);
        return p;
    }
    const Entry& e = tools_.at(name);
    if (e.spec.world_effect) {
        ToolResult v = validate(ProposedAction{agent, name, args_json});
        if (!v.ok) { p.refusal = std::move(v); return p; }
        p.validated = true;
    }
    p.run = [fn = e.fn, args_json]() -> ToolResult {
        ToolResult r;
        try {
            r = fn(args_json);
        } catch (const std::exception& ex) {
            return ToolResult::failure(std::string("erreur de l'outil : ") + ex.what());
        } catch (...) {
            return ToolResult::failure("erreur de l'outil");
        }
        if (r.ok && json::parse(r.content, nullptr, false).is_discarded())
            return ToolResult::failure("résultat de l'outil : JSON invalide");
        r.rejected_by.clear();   // seul un validateur refuse
        return r;
    };
    return p;
}

ToolResult ToolRegistry::call(const std::string& name, const std::string& args_json,
                              const std::string& agent) const
{
    Prepared p = prepare(name, args_json, agent);
    return p.ok() ? p.run() : p.refusal;
}

} // namespace tools
} // namespace gagent
