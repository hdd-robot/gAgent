#include <gagent/fipa/AgentManagement.hpp>
#include <gagent/platform/PlatformConfig.hpp>
#include <gagent/time/Clock.hpp>

#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <functional>

namespace gagent {
namespace fipa {

using Kind = sl::Node::Kind;

namespace {

// -- Écriture ------------------------------------------------------------------------

/** Une chaîne FIPA : sans guillemets quand c'est un mot. */
sl::Node str(const std::string& text)
{
    return sl::isWord(text) ? sl::symbol(text) : sl::string(text);
}

sl::Node strings(const std::vector<std::string>& values)
{
    std::vector<sl::Node> out;
    for (const auto& v : values) out.push_back(str(v));
    return sl::set(std::move(out));
}

using Params = std::vector<std::pair<std::string, sl::Node>>;

// -- Lecture -------------------------------------------------------------------------

bool fail(Error* why, Error e)
{
    if (why) *why = std::move(e);
    return false;
}

bool readString(const sl::Node& n, std::string& out)
{
    if (n.kind != Kind::Symbol && n.kind != Kind::String &&
        n.kind != Kind::Integer && n.kind != Kind::Float) return false;
    out = n.text;
    return true;
}

bool readStrings(const sl::Node& n, std::vector<std::string>& out)
{
    if (n.kind != Kind::Set && n.kind != Kind::Sequence) return false;
    out.clear();
    for (const auto& e : n.children) {
        std::string s;
        if (!readString(e, s)) return false;
        if (std::find(out.begin(), out.end(), s) == out.end()) out.push_back(s);
    }
    return true;
}

/**
 * Parcourt les paramètres nommés de l'objet `object` : `field` rend faux pour
 * une valeur mal formée, et met `known` à faux pour un nom inconnu.
 */
bool readObject(const sl::Node& term, const char* object, Error* why,
                const std::function<bool(const std::string&, const sl::Node&, bool&)>& field)
{
    if (term.kind != Kind::Function || term.text != object)
        return fail(why, Error::refuse("unexpected-argument",
                                       {term.kind == Kind::Function ? term.text : sl::print(term)}));
    if (term.names.size() != term.children.size())
        return fail(why, Error::refuse("unrecognised-parameter-value", {object, object}));
    for (std::size_t i = 0; i < term.children.size(); ++i) {
        bool known = true;
        if (!field(term.names[i], term.children[i], known))
            return fail(why, Error::refuse("unrecognised-parameter-value", {object, term.names[i]}));
        if (!known)
            return fail(why, Error::refuse("unexpected-parameter", {object, term.names[i]}));
    }
    return true;
}

bool contained(const std::vector<std::string>& part, const std::vector<std::string>& whole)
{
    for (const auto& p : part)
        if (std::find(whole.begin(), whole.end(), p) == whole.end()) return false;
    return true;
}

void addOnce(std::vector<std::string>& list, const std::string& v)
{
    if (std::find(list.begin(), list.end(), v) == list.end()) list.push_back(v);
}

// -- Dates ---------------------------------------------------------------------------

/** Jours depuis 1970 d'une date civile (Howard Hinnant). */
std::int64_t daysFromCivil(std::int64_t y, unsigned m, unsigned d)
{
    y -= m <= 2;
    const std::int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<std::int64_t>(doe) - 719468;
}

void civilFromDays(std::int64_t z, std::int64_t& y, unsigned& m, unsigned& d)
{
    z += 719468;
    const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    d = doy - (153 * mp + 2) / 5 + 1;
    m = mp < 10 ? mp + 3 : mp - 9;
    y = static_cast<std::int64_t>(yoe) + era * 400 + (m <= 2 ? 1 : 0);
}

std::string dateText(char sign, std::int64_t y, unsigned mo, std::int64_t d,
                     std::int64_t h, std::int64_t mi, std::int64_t s, std::int64_t ms, bool utc)
{
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%04lld%02u%02lldT%02lld%02lld%02lld%03lld",
                  static_cast<long long>(y), mo, static_cast<long long>(d),
                  static_cast<long long>(h), static_cast<long long>(mi),
                  static_cast<long long>(s), static_cast<long long>(ms));
    std::string out;
    if (sign) out += sign;
    out += buf;
    if (utc) out += 'Z';
    return out;
}

} // namespace

// -- Noms -----------------------------------------------------------------------------

std::string platformName()
{
    std::string name = platform::instance_name();
    if (!name.empty()) return name;
    char host[256] = {0};
    if (::gethostname(host, sizeof(host) - 1) == 0 && host[0]) return host;
    return "localhost";
}

std::string globalName(const std::string& name, const std::string& platform)
{
    if (name.empty() || name.find('@') != std::string::npos) return name;
    return name + "@" + platform;
}

std::string localName(const std::string& name)
{
    return name.substr(0, name.find('@'));
}

std::string platformOf(const std::string& name)
{
    const auto at = name.find('@');
    return at == std::string::npos ? "" : name.substr(at + 1);
}

// -- Error ---------------------------------------------------------------------------

sl::Node Error::toSl() const
{
    std::vector<sl::Node> terms;
    for (const auto& a : arguments) terms.push_back(str(a));
    return sl::atom(name.empty() ? "internal-error" : name, std::move(terms));
}

std::string Error::toString() const
{
    if (kind == Kind::Timeout) return "timeout";
    return sl::print(toSl());
}

Error Error::notUnderstood(std::string name, std::string what)
{
    return Error{Kind::NotUnderstood, std::move(name), {std::move(what)}};
}
Error Error::refuse(std::string name, std::vector<std::string> arguments)
{
    return Error{Kind::Refuse, std::move(name), std::move(arguments)};
}
Error Error::failure(std::string name, std::vector<std::string> arguments)
{
    return Error{Kind::Failure, std::move(name), std::move(arguments)};
}

// -- Objets --------------------------------------------------------------------------

std::string propertyText(const sl::Node& value)
{
    if (value.kind == Kind::Symbol || value.kind == Kind::String) return value.text;
    return sl::print(value);
}

std::optional<std::string> ServiceDescription::property(const std::string& n) const
{
    for (const auto& p : properties)
        if (p.name == n) return propertyText(p.value);
    return std::nullopt;
}

ServiceDescription& ServiceDescription::set(const std::string& n, const std::string& value)
{
    for (auto& p : properties)
        if (p.name == n) { p.value = sl::string(value); return *this; }
    properties.push_back(Property{n, sl::string(value)});
    return *this;
}

DfAgentDescription DfAgentDescription::of(const std::string& agent_name)
{
    DfAgentDescription d;
    d.name = AgentIdentifier(agent_name);
    return d;
}

DfAgentDescription& DfAgentDescription::skill(const std::string& skill_name,
                                              const std::map<std::string, std::string>& properties,
                                              const std::string& type)
{
    ServiceDescription s;
    s.name = skill_name;
    s.type = type;
    for (const auto& [k, v] : properties) s.set(k, v);
    services.push_back(std::move(s));
    return *this;
}

DfAgentDescription& DfAgentDescription::service(ServiceDescription s)
{
    services.push_back(std::move(s));
    return *this;
}
DfAgentDescription& DfAgentDescription::language(const std::string& l) { addOnce(languages, l);  return *this; }
DfAgentDescription& DfAgentDescription::ontology(const std::string& o) { addOnce(ontologies, o); return *this; }
DfAgentDescription& DfAgentDescription::protocol(const std::string& p) { addOnce(protocols, p);  return *this; }
DfAgentDescription& DfAgentDescription::lease(std::chrono::milliseconds d)
{
    lease_time = leaseIn(d);
    return *this;
}

const ServiceDescription* DfAgentDescription::find(const std::string& service_name) const
{
    for (const auto& s : services)
        if (s.name == service_name) return &s;
    return nullptr;
}

// -- Écrire --------------------------------------------------------------------------

sl::Node toSl(const Property& p)
{
    return sl::function("property", Params{{"name", str(p.name)}, {"value", p.value}});
}

sl::Node toSl(const ServiceDescription& s)
{
    Params p;
    if (!s.name.empty())       p.emplace_back("name", str(s.name));
    if (!s.type.empty())       p.emplace_back("type", str(s.type));
    if (!s.protocols.empty())  p.emplace_back("protocols", strings(s.protocols));
    if (!s.ontologies.empty()) p.emplace_back("ontologies", strings(s.ontologies));
    if (!s.languages.empty())  p.emplace_back("languages", strings(s.languages));
    if (!s.ownership.empty())  p.emplace_back("ownership", str(s.ownership));
    if (!s.properties.empty()) {
        std::vector<sl::Node> props;
        for (const auto& x : s.properties) props.push_back(toSl(x));
        p.emplace_back("properties", sl::set(std::move(props)));
    }
    return sl::function("service-description", std::move(p));
}

sl::Node toSl(const DfAgentDescription& d)
{
    Params p;
    if (!d.name.name.empty()) p.emplace_back("name", sl::agent(d.name));
    if (!d.services.empty()) {
        std::vector<sl::Node> services;
        for (const auto& s : d.services) services.push_back(toSl(s));
        p.emplace_back("services", sl::set(std::move(services)));
    }
    if (!d.protocols.empty())  p.emplace_back("protocols", strings(d.protocols));
    if (!d.ontologies.empty()) p.emplace_back("ontologies", strings(d.ontologies));
    if (!d.languages.empty())  p.emplace_back("languages", strings(d.languages));
    if (!d.lease_time.empty()) {
        sl::Node date;
        date.kind = Kind::DateTime;
        date.text = d.lease_time;
        p.emplace_back("lease-time", std::move(date));
    }
    if (!d.scope.empty())      p.emplace_back("scope", strings(d.scope));
    return sl::function("df-agent-description", std::move(p));
}

sl::Node toSl(const AmsAgentDescription& d)
{
    Params p;
    if (!d.name.name.empty()) p.emplace_back("name", sl::agent(d.name));
    if (!d.ownership.empty()) p.emplace_back("ownership", str(d.ownership));
    if (!d.state.empty())     p.emplace_back("state", str(d.state));
    return sl::function("ams-agent-description", std::move(p));
}

sl::Node toSl(const SearchConstraints& c)
{
    Params p;
    if (c.max_depth)          p.emplace_back("max-depth", sl::integer(*c.max_depth));
    if (c.max_results)        p.emplace_back("max-results", sl::integer(*c.max_results));
    if (!c.search_id.empty()) p.emplace_back("search-id", str(c.search_id));
    return sl::function("search-constraints", std::move(p));
}

sl::Node toSl(const ApService& s)
{
    std::vector<sl::Node> addresses;
    for (const auto& a : s.addresses) addresses.push_back(str(a));
    return sl::function("ap-service", Params{{"name", str(s.name)}, {"type", str(s.type)},
                                             {"addresses", sl::sequence(std::move(addresses))}});
}

sl::Node toSl(const ApDescription& d)
{
    Params p;
    p.emplace_back("name", str(d.name));
    if (!d.services.empty()) {
        std::vector<sl::Node> services;
        for (const auto& s : d.services) services.push_back(toSl(s));
        p.emplace_back("ap-services", sl::set(std::move(services)));
    }
    return sl::function("ap-description", std::move(p));
}

// -- Lire ----------------------------------------------------------------------------

bool read(const sl::Node& term, Property& out, Error* why)
{
    out = Property();
    bool named = false, valued = false;
    if (!readObject(term, "property", why, [&](const std::string& k, const sl::Node& v, bool& known) {
            if (k == "name")  { named = true; return readString(v, out.name); }
            if (k == "value") { valued = true; out.value = v; return v.isTerm(); }
            known = false;
            return true;
        })) return false;
    if (!named)  return fail(why, Error::refuse("missing-parameter", {"property", "name"}));
    if (!valued) return fail(why, Error::refuse("missing-parameter", {"property", "value"}));
    return true;
}

bool read(const sl::Node& term, ServiceDescription& out, Error* why)
{
    out = ServiceDescription();
    Error inner;
    const bool ok = readObject(term, "service-description", why,
        [&](const std::string& k, const sl::Node& v, bool& known) {
            if (k == "name")       return readString(v, out.name);
            if (k == "type")       return readString(v, out.type);
            if (k == "ownership")  return readString(v, out.ownership);
            if (k == "protocols")  return readStrings(v, out.protocols);
            if (k == "ontologies") return readStrings(v, out.ontologies);
            if (k == "languages")  return readStrings(v, out.languages);
            if (k == "properties") {
                if (v.kind != Kind::Set && v.kind != Kind::Sequence) return false;
                for (const auto& e : v.children) {
                    Property p;
                    if (!read(e, p, &inner)) return false;
                    out.properties.push_back(std::move(p));
                }
                return true;
            }
            known = false;
            return true;
        });
    if (!ok && inner) fail(why, inner);   // l'erreur la plus précise
    return ok;
}

bool read(const sl::Node& term, DfAgentDescription& out, Error* why)
{
    out = DfAgentDescription();
    Error inner;
    const bool ok = readObject(term, "df-agent-description", why,
        [&](const std::string& k, const sl::Node& v, bool& known) {
            if (k == "name") {
                auto aid = sl::asAgent(v);
                if (!aid || aid->name.empty()) return false;
                out.name = *aid;
                return true;
            }
            if (k == "services") {
                if (v.kind != Kind::Set && v.kind != Kind::Sequence) return false;
                for (const auto& e : v.children) {
                    ServiceDescription s;
                    if (!read(e, s, &inner)) return false;
                    out.services.push_back(std::move(s));
                }
                return true;
            }
            if (k == "protocols")  return readStrings(v, out.protocols);
            if (k == "ontologies") return readStrings(v, out.ontologies);
            if (k == "languages")  return readStrings(v, out.languages);
            if (k == "scope")      return readStrings(v, out.scope);
            if (k == "lease-time") {
                if (v.kind != Kind::DateTime || !leaseDeadlineMs(v.text)) return false;
                out.lease_time = v.text;
                return true;
            }
            known = false;
            return true;
        });
    if (!ok && inner) fail(why, inner);
    return ok;
}

bool read(const sl::Node& term, AmsAgentDescription& out, Error* why)
{
    out = AmsAgentDescription();
    return readObject(term, "ams-agent-description", why,
        [&](const std::string& k, const sl::Node& v, bool& known) {
            if (k == "name") {
                auto aid = sl::asAgent(v);
                if (!aid || aid->name.empty()) return false;
                out.name = *aid;
                return true;
            }
            if (k == "ownership") return readString(v, out.ownership);
            if (k == "state") {
                static const char* const states[] = {"initiated", "active", "suspended", "waiting", "transit"};
                if (!readString(v, out.state)) return false;
                return std::find(std::begin(states), std::end(states), out.state) != std::end(states);
            }
            known = false;
            return true;
        });
}

bool read(const sl::Node& term, SearchConstraints& out, Error* why)
{
    out = SearchConstraints();
    return readObject(term, "search-constraints", why,
        [&](const std::string& k, const sl::Node& v, bool& known) {
            if (k == "max-depth")   { out.max_depth = sl::asInteger(v);   return out.max_depth.has_value(); }
            if (k == "max-results") { out.max_results = sl::asInteger(v); return out.max_results.has_value(); }
            if (k == "search-id")   return readString(v, out.search_id);
            known = false;
            return true;
        });
}

bool read(const sl::Node& term, ApDescription& out, Error* why)
{
    out = ApDescription();
    return readObject(term, "ap-description", why,
        [&](const std::string& k, const sl::Node& v, bool& known) {
            if (k == "name") return readString(v, out.name);
            if (k == "ap-services") {
                if (v.kind != Kind::Set && v.kind != Kind::Sequence) return false;
                for (const auto& e : v.children) {
                    ApService s;
                    const bool ok = readObject(e, "ap-service", nullptr,
                        [&](const std::string& f, const sl::Node& x, bool& fk) {
                            if (f == "name") return readString(x, s.name);
                            if (f == "type") return readString(x, s.type);
                            if (f == "addresses") return readStrings(x, s.addresses);
                            fk = false;
                            return true;
                        });
                    if (!ok) return false;
                    out.services.push_back(std::move(s));
                }
                return true;
            }
            known = false;
            return true;
        });
}

// -- Comparer ------------------------------------------------------------------------

bool matches(const ServiceDescription& model, const ServiceDescription& s)
{
    if (!model.name.empty() && model.name != s.name) return false;
    if (!model.type.empty() && model.type != s.type) return false;
    if (!model.ownership.empty() && model.ownership != s.ownership) return false;
    if (!contained(model.protocols, s.protocols) || !contained(model.ontologies, s.ontologies) ||
        !contained(model.languages, s.languages)) return false;
    for (const auto& p : model.properties) {
        const auto v = s.property(p.name);
        if (!v || *v != propertyText(p.value)) return false;
    }
    return true;
}

bool matches(const DfAgentDescription& model, const DfAgentDescription& d)
{
    if (!model.name.name.empty() && model.name.name != d.name.name) return false;
    if (!contained(model.protocols, d.protocols) || !contained(model.ontologies, d.ontologies) ||
        !contained(model.languages, d.languages)) return false;
    for (const auto& ms : model.services) {
        bool found = false;
        for (const auto& s : d.services)
            if (matches(ms, s)) { found = true; break; }
        if (!found) return false;
    }
    return true;
}

bool matches(const AmsAgentDescription& model, const AmsAgentDescription& d)
{
    if (!model.name.name.empty() && model.name.name != d.name.name) return false;
    if (!model.ownership.empty() && model.ownership != d.ownership) return false;
    return model.state.empty() || model.state == d.state;
}

// -- Dates ---------------------------------------------------------------------------

std::string leaseIn(std::chrono::milliseconds d)
{
    std::int64_t ms = std::max<std::int64_t>(0, d.count());
    const std::int64_t days = ms / 86400000; ms %= 86400000;
    const std::int64_t h = ms / 3600000;     ms %= 3600000;
    const std::int64_t mi = ms / 60000;      ms %= 60000;
    // Les jours tiennent sur deux chiffres : au-delà, mois de 30 jours et années de 365.
    const std::int64_t y = days / 365, rest = days % 365;
    return dateText('+', y, static_cast<unsigned>(rest / 30), rest % 30, h, mi, ms / 1000, ms % 1000, false);
}

std::string leaseAt(std::int64_t unix_ms)
{
    std::int64_t days = unix_ms / 86400000, ms = unix_ms % 86400000;
    if (ms < 0) { ms += 86400000; --days; }
    std::int64_t y; unsigned mo, d;
    civilFromDays(days, y, mo, d);
    const std::int64_t h = ms / 3600000;  ms %= 3600000;
    const std::int64_t mi = ms / 60000;   ms %= 60000;
    return dateText(0, y, mo, d, h, mi, ms / 1000, ms % 1000, true);
}

std::int64_t wallNowMs()
{
    auto& clock = time::currentClock();
    if (clock.isVirtual()) return time::toMicros(clock.now()) / 1000;
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

std::optional<std::int64_t> leaseDeadlineMs(const std::string& text)
{
    std::size_t i = 0;
    char sign = 0;
    if (!text.empty() && (text[0] == '+' || text[0] == '-')) sign = text[i++];
    // AAAAMMJJ T HHMMSSmmm, puis une lettre de fuseau facultative
    if (text.size() < i + 18 || text[i + 8] != 'T') return std::nullopt;
    auto num = [&](std::size_t at, std::size_t n, std::int64_t& out) {
        out = 0;
        for (std::size_t k = 0; k < n; ++k) {
            const char c = text[i + at + k];
            if (c < '0' || c > '9') return false;
            out = out * 10 + (c - '0');
        }
        return true;
    };
    std::int64_t y, mo, d, h, mi, s, ms;
    if (!num(0, 4, y) || !num(4, 2, mo) || !num(6, 2, d) || !num(9, 2, h) || !num(11, 2, mi) ||
        !num(13, 2, s) || !num(15, 3, ms)) return std::nullopt;
    if (text.size() > i + 19 || (text.size() == i + 19 && !std::isalpha(static_cast<unsigned char>(text[i + 18]))))
        return std::nullopt;
    const std::int64_t in_day = ((h * 60 + mi) * 60 + s) * 1000 + ms;
    if (sign) {
        const std::int64_t delta = (y * 365 + mo * 30 + d) * 86400000 + in_day;
        return wallNowMs() + (sign == '-' ? -delta : delta);
    }
    if (mo < 1 || mo > 12 || d < 1 || d > 31) return std::nullopt;
    return daysFromCivil(y, static_cast<unsigned>(mo), static_cast<unsigned>(d)) * 86400000 + in_day;
}

// -- Demandes et réponses --------------------------------------------------------------

sl::Node action(const std::string& actor, const std::string& function, std::vector<sl::Node> arguments)
{
    return sl::action(sl::agent(AgentIdentifier(actor)), sl::function(function, std::move(arguments)));
}

std::optional<Request> readRequest(const std::string& content, Error* why)
{
    auto e = sl::single(content);
    if (!e || e->kind != Kind::Action || e->children.size() != 2 ||
        (e->children[1].kind != Kind::Function && e->children[1].kind != Kind::Symbol)) {
        fail(why, Error::notUnderstood("unrecognised-value", "content"));
        return std::nullopt;
    }
    Request r;
    r.function  = e->children[1].text;
    r.arguments = e->children[1].children;
    r.action    = std::move(*e);
    return r;
}

std::string agreeContent(const sl::Node& a)
{
    return sl::print(std::vector<sl::Node>{a, sl::truth(true)});
}
std::string doneContent(const sl::Node& a)
{
    return sl::print(std::vector<sl::Node>{sl::done(a)});
}
std::string resultContent(const sl::Node& a, const sl::Node& value)
{
    return sl::print(std::vector<sl::Node>{sl::result(a, value)});
}
std::string errorContent(const sl::Node* subject, const Error& error)
{
    std::vector<sl::Node> content;
    if (subject) content.push_back(*subject);
    content.push_back(error.toSl());
    return sl::print(content);
}

Reply readReply(const ACLMessage& msg)
{
    Reply out;
    const auto p = msg.getPerformative();
    const sl::Parsed parsed = sl::parse(msg.getContent());
    if (p == ACLMessage::Performative::INFORM) {
        if (parsed && parsed.expressions.size() == 1) {
            const sl::Node& e = parsed.expressions[0];
            if (e.kind == Kind::Done) return out;
            if (e.kind == Kind::Result && e.children.size() == 2) {
                out.result = e.children[1];
                return out;
            }
        }
        out.error = Error::notUnderstood("unrecognised-value", "content");
        return out;
    }
    out.error.kind = p == ACLMessage::Performative::REFUSE  ? Error::Kind::Refuse
                   : p == ACLMessage::Performative::FAILURE ? Error::Kind::Failure
                   : Error::Kind::NotUnderstood;
    // La raison est la dernière expression : "((action ...) (raison ...))".
    if (parsed && !parsed.expressions.empty() && parsed.expressions.back().kind == Kind::Atom) {
        const sl::Node& reason = parsed.expressions.back();
        out.error.name = reason.text;
        for (const auto& t : reason.children) out.error.arguments.push_back(propertyText(t));
    } else {
        out.error.name = "internal-error";
        out.error.arguments = {msg.getContent()};
    }
    return out;
}

std::vector<DfAgentDescription> readDfResult(const sl::Node& value)
{
    std::vector<DfAgentDescription> out;
    for (const auto& e : value.children) {
        DfAgentDescription d;
        if (read(e, d)) out.push_back(std::move(d));
    }
    return out;
}

std::vector<AmsAgentDescription> readAmsResult(const sl::Node& value)
{
    std::vector<AmsAgentDescription> out;
    for (const auto& e : value.children) {
        AmsAgentDescription d;
        if (read(e, d)) out.push_back(std::move(d));
    }
    return out;
}

std::string subscribeContent(const sl::Node& search_action)
{
    return sl::print(std::vector<sl::Node>{
        sl::iota(sl::variable("x"), sl::result(search_action, sl::variable("x")))});
}

} // namespace fipa
} // namespace gagent
