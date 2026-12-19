/*
 * Query.hpp - Protocole FIPA Query (FIPA SC00027H)
 *
 * Poser une question, plutôt que demander une action :
 *   QUERY_IF   - cette proposition est-elle vraie ?
 *   QUERY_REF  - quelle est la valeur de cette expression ?
 *
 *  class Question : public QueryInitiator {
 *  public:
 *      Question(Agent* ag)
 *          : QueryInitiator(ag, "alice", "bob",
 *                           ACLMessage::Performative::QUERY_IF, "(door-open)") {}
 *      void handleInform(const ACLMessage& m) override { ... }
 *  };
 *
 *  class Reponse : public QueryParticipant {
 *  public:
 *      Reponse(Agent* ag) : QueryParticipant(ag, "bob") {}
 *      ACLMessage handleQuery(const ACLMessage& q) override {
 *          return answer(q, q.getContent() == "(door-open)" ? "true" : "false");
 *      }
 *  };
 *
 * Le déroulement est celui de Request (Request.hpp) : AGREE facultatif, puis
 * INFORM, REFUSE, FAILURE ou NOT_UNDERSTOOD ; annulation, échéances, réponse
 * différée et conversations filles comprises. La forme de la réponse relève de
 * la langue de contenu : ce protocole n'en impose aucune. Pour FIPA-SL, voir
 * gagent/content/SL.hpp (sl::queryRef, sl::readAnswerRef...).
 */

#ifndef GAGENT_PROTOCOLS_QUERY_HPP_
#define GAGENT_PROTOCOLS_QUERY_HPP_

#include <gagent/protocols/Request.hpp>

#include <stdexcept>
#include <string>

namespace gagent {
namespace protocols {

inline const char* const FIPA_QUERY = "fipa-query";

class QueryInitiator : public RequestInitiator {
public:
    /**
     * @param kind  QUERY_IF ou QUERY_REF
     * Autres paramètres : voir RequestInitiator.
     */
    QueryInitiator(Agent* ag,
                   const std::string& my_name,
                   const std::string& target,
                   ACLMessage::Performative kind,
                   const std::string& content,
                   const std::string& ontology  = "",
                   int                timeout_ms = 10000,
                   int                result_timeout_ms = -1)
        : RequestInitiator(ag, my_name, target, content, ontology, timeout_ms,
                           result_timeout_ms, Exchange{checked(kind), FIPA_QUERY, "qry"})
    {}

private:
    static ACLMessage::Performative checked(ACLMessage::Performative kind) {
        if (kind != ACLMessage::Performative::QUERY_IF &&
            kind != ACLMessage::Performative::QUERY_REF)
            throw std::invalid_argument("QueryInitiator : QUERY_IF ou QUERY_REF attendu");
        return kind;
    }
};

class QueryParticipant : public RequestParticipant {
public:
    QueryParticipant(Agent* ag, const std::string& my_name, int tick_ms = 500)
        : RequestParticipant(ag, my_name, tick_ms, FIPA_QUERY,
                             {ACLMessage::Performative::QUERY_IF,
                              ACLMessage::Performative::QUERY_REF})
    {}

    /** Répond à une question ; sa performative dit laquelle des deux. */
    virtual ACLMessage handleQuery(const ACLMessage& query) = 0;

    /** INFORM de contenu <content>. */
    static ACLMessage answer(const ACLMessage& query, const std::string& content) {
        ACLMessage r = query.createReply(ACLMessage::Performative::INFORM);
        r.setContent(content);
        return r;
    }

    ACLMessage handleRequest(const ACLMessage& query) final { return handleQuery(query); }
};

} // namespace protocols
} // namespace gagent

#endif /* GAGENT_PROTOCOLS_QUERY_HPP_ */
