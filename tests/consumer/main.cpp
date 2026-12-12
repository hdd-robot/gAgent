/*
 * Programme extérieur : n'utilise que gAgent::gagent. AclMQ.hpp appelle
 * ZeroMQ dans des fonctions inline ; l'édition de liens échoue si la cible
 * exportée ne transmet pas libzmq.
 */
#include <gagent/core/AgentCore.hpp>
#include <gagent/messaging/AclMQ.hpp>
#include <gagent/protocols/Request.hpp>

int main()
{
    gagent::ACLMessage m(gagent::ACLMessage::Performative::INFORM);
    m.setContent("ping");
    gagent::messaging::acl_send("gagent-consumer-nobody", m);
    gagent::messaging::acl_flush();
    return 0;
}
