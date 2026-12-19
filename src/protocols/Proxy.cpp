#include <gagent/protocols/Proxy.hpp>

#include <utility>

namespace gagent {
namespace protocols {

using Kind = sl::Node::Kind;
using Params = std::vector<std::pair<std::string, sl::Node>>;

namespace {

/** Une chaîne FIPA : sans guillemets quand c'est un mot. */
sl::Node str(const std::string& text)
{
    return sl::isWord(text) ? sl::symbol(text) : sl::string(text);
}

sl::Node agents(const std::vector<AgentIdentifier>& all)
{
    std::vector<sl::Node> out;
    for (const auto& a : all) out.push_back(sl::agent(a));
    return sl::set(std::move(out));
}

/** Texte d'un mot, d'une chaîne, d'un nombre ou d'une date ; faux pour un autre noeud. */
bool text(const sl::Node& n, std::string& out)
{
    switch (n.kind) {
    case Kind::Symbol: case Kind::String: case Kind::Integer: case Kind::Float: case Kind::DateTime:
        out = n.text;
        return true;
    default:
        return false;
    }
}

/** Un agent, ou un ensemble d'agents. */
bool readAgents(const sl::Node& n, std::vector<AgentIdentifier>& out)
{
    if (auto one = sl::asAgent(n)) { out.push_back(std::move(*one)); return true; }
    if (n.kind != Kind::Set && n.kind != Kind::Sequence) return false;
    for (const auto& c : n.children) {
        auto a = sl::asAgent(c);
        if (!a) return false;
        out.push_back(std::move(*a));
    }
    return true;
}

sl::Node variableX() { return sl::variable("x"); }

sl::Node quantified(Which which, sl::Node formula)
{
    switch (which) {
    case Which::Any: return sl::any(variableX(), std::move(formula));
    case Which::The: return sl::iota(variableX(), std::move(formula));
    default:         return sl::all(variableX(), std::move(formula));
    }
}

/** Lit la formule d'une désignation : registered, =, or. */
bool readFormula(const sl::Node& f, const sl::Node& var, Targets& out)
{
    if (f.kind == Kind::Or && f.children.size() == 2)
        return readFormula(f.children[0], var, out) && readFormula(f.children[1], var, out);
    if (f.kind == Kind::Equals && f.children.size() == 2) {
        const sl::Node& other = f.children[0] == var ? f.children[1] : f.children[0];
        if (f.children[0] != var && f.children[1] != var) return false;
        auto a = sl::asAgent(other);
        if (!a || a->name.empty()) return false;
        out.agents.push_back(std::move(*a));
        return true;
    }
    if (f.kind == Kind::Atom && f.text == "registered" && f.children.size() == 1) {
        // (df-agent-description :name ?x ...) : le nom est la variable cherchée.
        sl::Node d = f.children[0];
        if (d.kind != Kind::Function || d.names.size() != d.children.size()) return false;
        for (std::size_t i = 0; i < d.names.size(); ++i) {
            if (d.names[i] != "name" || d.children[i] != var) continue;
            d.names.erase(d.names.begin() + static_cast<std::ptrdiff_t>(i));
            d.children.erase(d.children.begin() + static_cast<std::ptrdiff_t>(i));
            break;
        }
        fipa::DfAgentDescription model;
        if (!fipa::read(d, model)) return false;
        out.models.push_back(std::move(model));
        return true;
    }
    return false;
}

} // namespace

// -- Désigner les agents ---------------------------------------------------------------

sl::Node registeredAgents(const fipa::DfAgentDescription& model, Which which)
{
    sl::Node d = fipa::toSl(model);
    if (!d.param("name")) {
        d.names.insert(d.names.begin(), "name");
        d.children.insert(d.children.begin(), variableX());
    }
    return quantified(which, sl::atom("registered", {std::move(d)}));
}

sl::Node namedAgents(const std::vector<std::string>& names, Which which)
{
    if (names.empty()) throw std::invalid_argument("namedAgents : au moins un agent");
    sl::Node f = sl::equals(variableX(), sl::agent(AgentIdentifier(names.back())));
    for (std::size_t i = names.size() - 1; i-- > 0; )
        f = sl::disjunction(sl::equals(variableX(), sl::agent(AgentIdentifier(names[i]))), std::move(f));
    return quantified(which, std::move(f));
}

std::optional<Targets> readTargets(const sl::Node& e)
{
    if (!e.isIdentifying() || e.children.size() != 2 || e.children[0].kind != Kind::Variable)
        return std::nullopt;
    Targets t;
    t.which = e.kind == Kind::Any ? Which::Any : e.kind == Kind::Iota ? Which::The : Which::All;
    if (!readFormula(e.children[1], e.children[0], t)) return std::nullopt;
    return t;
}

// -- Un message ACL en terme SL ----------------------------------------------------------

sl::Node messageToSl(const ACLMessage& m)
{
    Params p;
    if (!m.getSender().name.empty()) p.emplace_back("sender", sl::agent(m.getSender()));
    if (!m.getReceivers().empty())   p.emplace_back("receiver", agents(m.getReceivers()));
    if (!m.getContent().empty())     p.emplace_back("content", sl::string(m.getContent()));
    auto word = [&p](const char* name, const std::string& value) {
        if (!value.empty()) p.emplace_back(name, str(value));
    };
    word("language", m.getLanguage());
    word("encoding", m.getEncoding());
    word("ontology", m.getOntology());
    word("protocol", m.getProtocol());
    word("conversation-id", m.getConversationId());
    word("reply-with", m.getReplyWith());
    word("in-reply-to", m.getInReplyTo());
    if (!m.getReplyBy().empty()) {
        sl::Node date = sl::string(m.getReplyBy());
        if (ACLMessage::dateTimeFromString(m.getReplyBy())) date.kind = Kind::DateTime;
        p.emplace_back("reply-by", std::move(date));
    }
    if (!m.getReplyTo().empty()) p.emplace_back("reply-to", agents(m.getReplyTo()));
    for (const auto& [name, value] : m.getUserParameters()) p.emplace_back(name, str(value));
    return sl::function(ACLMessage::performativeToString(m.getPerformative()), std::move(p));
}

std::optional<ACLMessage> messageFromSl(const sl::Node& n)
{
    if ((n.kind != Kind::Function && n.kind != Kind::Symbol) || n.names.size() != n.children.size())
        return std::nullopt;
    const auto performative = ACLMessage::stringToPerformative(n.text);
    if (performative == ACLMessage::Performative::UNKNOWN) return std::nullopt;
    ACLMessage m(performative);
    for (std::size_t i = 0; i < n.names.size(); ++i) {
        const std::string& k = n.names[i];
        const sl::Node&    v = n.children[i];
        std::vector<AgentIdentifier> ids;
        std::string value;
        if (k == "sender") {
            auto a = sl::asAgent(v);
            if (!a) return std::nullopt;
            m.setSender(std::move(*a));
        } else if (k == "receiver") {
            if (!readAgents(v, ids)) return std::nullopt;
            for (auto& a : ids) m.addReceiver(std::move(a));
        } else if (k == "reply-to") {
            if (!readAgents(v, ids)) return std::nullopt;
            for (auto& a : ids) m.addReplyTo(std::move(a));
        } else if (k == "content") {
            // Une chaîne, d'ordinaire ; sinon l'expression, en texte.
            m.setContent(text(v, value) ? value : sl::print(v));
        } else if (!text(v, value)) {
            return std::nullopt;
        } else if (k == "language")        m.setLanguage(value);
        else if (k == "encoding")          m.setEncoding(value);
        else if (k == "ontology")          m.setOntology(value);
        else if (k == "protocol")          m.setProtocol(value);
        else if (k == "conversation-id")   m.setConversationId(value);
        else if (k == "reply-with")        m.setReplyWith(value);
        else if (k == "in-reply-to")       m.setInReplyTo(value);
        else if (k == "reply-by")          m.setReplyBy(value);
        else if (ACLMessage::isUserParameterName(k)) m.setUserParameter(k, value);
        else return std::nullopt;
    }
    return m;
}

// -- Contenus ----------------------------------------------------------------------------

std::string proxyContent(const Proxy& proxy, const std::string& proxy_agent)
{
    return sl::print(std::vector<sl::Node>{
        proxy.targets,
        sl::action(sl::agent(AgentIdentifier(proxy_agent)), messageToSl(proxy.act)),
        proxy.condition});
}

std::optional<Proxy> readProxyContent(const std::string& content)
{
    const sl::Parsed parsed = sl::parse(content);
    if (!parsed || parsed.expressions.size() < 2 || parsed.expressions.size() > 3) return std::nullopt;
    const sl::Node& act = parsed.expressions[1];
    if (act.kind != Kind::Action || act.children.size() != 2) return std::nullopt;
    auto message = messageFromSl(act.children[1]);
    if (!message || !readTargets(parsed.expressions[0])) return std::nullopt;
    Proxy p;
    p.targets = parsed.expressions[0];
    p.act     = std::move(*message);
    if (parsed.expressions.size() == 3) {
        if (!parsed.expressions[2].isFormula()) return std::nullopt;
        p.condition = parsed.expressions[2];
    }
    return p;
}

std::string proxyDoneContent(const std::string& proxy_agent, const std::vector<AgentIdentifier>& targets)
{
    return sl::print(std::vector<sl::Node>{sl::done(
        sl::action(sl::agent(AgentIdentifier(proxy_agent)), sl::function("proxy", {agents(targets)})))});
}

std::optional<std::vector<AgentIdentifier>> readProxyDone(const std::string& content)
{
    const auto e = sl::single(content);
    if (!e || e->kind != Kind::Done || e->children.empty()) return std::nullopt;
    const sl::Node& act = e->children[0];
    if (act.kind != Kind::Action || act.children.size() != 2) return std::nullopt;
    const sl::Node& f = act.children[1];
    if (f.kind != Kind::Function || f.text != "proxy" || f.children.size() != 1) return std::nullopt;
    std::vector<AgentIdentifier> out;
    if (f.children[0].kind != Kind::Set || !readAgents(f.children[0], out)) return std::nullopt;
    return out;
}

bool actExpectsReply(ACLMessage::Performative p)
{
    using P = ACLMessage::Performative;
    switch (p) {
    case P::REQUEST: case P::REQUEST_WHEN: case P::REQUEST_WHENEVER:
    case P::QUERY_IF: case P::QUERY_REF: case P::CFP: case P::PROPOSE:
    case P::SUBSCRIBE: case P::PROXY: case P::PROPAGATE:
        return true;
    default:
        return false;
    }
}

} // namespace protocols
} // namespace gagent
