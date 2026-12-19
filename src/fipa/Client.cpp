#include <gagent/fipa/Client.hpp>

#include <utility>

namespace gagent {
namespace fipa {

namespace {

/** Une demande fipa-request en SL ; `done` reçoit la réponse lue, ou le délai dépassé. */
class Call : public protocols::RequestInitiator {
public:
    Call(Agent* ag, const std::string& me, const std::string& target, const std::string& content,
         int timeout_ms, std::function<void(const Reply&)> done)
        : RequestInitiator(ag, me, target, content, ONTOLOGY, timeout_ms), done_(std::move(done)) {}

    void prepareRequest(ACLMessage& req) override { req.setLanguage(sl::FIPA_SL); }
    void handleInform(const ACLMessage& m) override        { finished(readReply(m)); }
    void handleRefuse(const ACLMessage& m) override        { finished(readReply(m)); }
    void handleFailure(const ACLMessage& m) override       { finished(readReply(m)); }
    void handleNotUnderstood(const ACLMessage& m) override { finished(readReply(m)); }
    void handleTimeout() override {
        Reply r;
        r.error.kind = Error::Kind::Timeout;
        r.error.name = "timeout";
        finished(r);
    }

private:
    void finished(const Reply& r) { if (done_) done_(r); }
    std::function<void(const Reply&)> done_;
};

class Subscription : public protocols::SubscribeInitiator {
public:
    Subscription(Agent* ag, const std::string& me, const std::string& df, const std::string& content,
                 int timeout_ms, FipaDF::Notify changed, FipaDF::Handler refused)
        : SubscribeInitiator(ag, me, df, content, ONTOLOGY, timeout_ms)
        , changed_(std::move(changed)), refused_(std::move(refused)) {}

    void prepareSubscribe(ACLMessage& sub) override { sub.setLanguage(sl::FIPA_SL); }
    void handleNotify(const ACLMessage& m) override {
        // "((= (iota ...) (sequence ...)))" ; la confirmation d'un CANCEL n'a pas cette forme.
        const auto answer = sl::readAnswerRef(m.getContent());
        if (answer && changed_) changed_(readDfResult(answer->value));
    }
    void handleRefuse(const ACLMessage& m) override {
        if (!refused_) return;
        DfResult r;
        r.error = readReply(m).error;
        refused_(r);
    }

private:
    FipaDF::Notify  changed_;
    FipaDF::Handler refused_;
};

} // namespace

// -- FipaDF ----------------------------------------------------------------------------

FipaDF::FipaDF(Agent* agent, std::string my_name, std::string df, int timeout_ms)
    : agent_(agent), me_(std::move(my_name)), df_(std::move(df)), timeout_ms_(timeout_ms) {}

protocols::RequestInitiator* FipaDF::call(const std::string& function, std::vector<sl::Node> arguments,
                                          Handler done)
{
    const std::string content = sl::print(std::vector<sl::Node>{action(df_, function, std::move(arguments))});
    auto* b = new Call(agent_, me_, df_, content, timeout_ms_, [done](const Reply& reply) {
        if (!done) return;
        DfResult r;
        r.error = reply.error;
        if (reply.result) r.agents = readDfResult(*reply.result);
        done(r);
    });
    if (release_) agent_->addBehaviour(std::unique_ptr<Behaviour>(b));
    else          agent_->addBehaviour(b);
    return b;
}

protocols::RequestInitiator* FipaDF::registerAgent(const DfAgentDescription& d, Handler done)
{
    return call("register", {toSl(d)}, std::move(done));
}

protocols::RequestInitiator* FipaDF::modify(const DfAgentDescription& d, Handler done)
{
    return call("modify", {toSl(d)}, std::move(done));
}

protocols::RequestInitiator* FipaDF::deregisterAgent(Handler done, const std::string& agent_name)
{
    return call("deregister", {toSl(DfAgentDescription::of(agent_name.empty() ? me_ : agent_name))},
                std::move(done));
}

protocols::RequestInitiator* FipaDF::search(const DfAgentDescription& model, Handler done,
                                            const SearchConstraints& constraints)
{
    return call("search", {toSl(model), toSl(constraints)}, std::move(done));
}

protocols::SubscribeInitiator* FipaDF::subscribe(const DfAgentDescription& model, Notify changed,
                                                 Handler refused)
{
    const std::string content = subscribeContent(
        action(df_, "search", {toSl(model), toSl(SearchConstraints::all())}));
    auto* b = new Subscription(agent_, me_, df_, content, timeout_ms_, std::move(changed), std::move(refused));
    agent_->addBehaviour(b);
    return b;
}

// -- FipaAMS ---------------------------------------------------------------------------

FipaAMS::FipaAMS(Agent* agent, std::string my_name, std::string ams, int timeout_ms)
    : agent_(agent), me_(std::move(my_name)), ams_(std::move(ams)), timeout_ms_(timeout_ms) {}

protocols::RequestInitiator* FipaAMS::call(const std::string& function, std::vector<sl::Node> arguments,
                                           Handler done)
{
    const std::string content = sl::print(std::vector<sl::Node>{action(ams_, function, std::move(arguments))});
    const bool describe = function == "get-description";
    auto* b = new Call(agent_, me_, ams_, content, timeout_ms_, [done, describe](const Reply& reply) {
        if (!done) return;
        AmsResult r;
        r.error = reply.error;
        if (reply.result && describe) {
            ApDescription ap;
            const sl::Node& v = *reply.result;
            if (read(v, ap) || (!v.children.empty() && read(v.children.front(), ap))) r.platform = ap;
        } else if (reply.result) {
            r.agents = readAmsResult(*reply.result);
        }
        done(r);
    });
    if (release_) agent_->addBehaviour(std::unique_ptr<Behaviour>(b));
    else          agent_->addBehaviour(b);
    return b;
}

protocols::RequestInitiator* FipaAMS::registerAgent(const AmsAgentDescription& d, Handler done)
{
    return call("register", {toSl(d)}, std::move(done));
}

protocols::RequestInitiator* FipaAMS::modify(const AmsAgentDescription& d, Handler done)
{
    return call("modify", {toSl(d)}, std::move(done));
}

protocols::RequestInitiator* FipaAMS::setState(const std::string& agent_name, const std::string& state,
                                               Handler done)
{
    AmsAgentDescription d;
    d.name  = AgentIdentifier(agent_name);
    d.state = state;
    return modify(d, std::move(done));
}

protocols::RequestInitiator* FipaAMS::deregisterAgent(Handler done, const std::string& agent_name)
{
    AmsAgentDescription d;
    d.name = AgentIdentifier(agent_name.empty() ? me_ : agent_name);
    return call("deregister", {toSl(d)}, std::move(done));
}

protocols::RequestInitiator* FipaAMS::search(const AmsAgentDescription& model, Handler done,
                                             const SearchConstraints& constraints)
{
    return call("search", {toSl(model), toSl(constraints)}, std::move(done));
}

protocols::RequestInitiator* FipaAMS::getDescription(Handler done)
{
    return call("get-description", {}, std::move(done));
}

} // namespace fipa
} // namespace gagent
