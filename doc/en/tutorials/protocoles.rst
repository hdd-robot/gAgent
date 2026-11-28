6 - Interaction protocols
=========================

You now know how to send and receive individual messages. But in
practice, agents do not send each other isolated messages - they have
**structured conversations** that follow precise rules. This is what is
called a protocol.

What is a protocol?
-------------------

A protocol is a **conversation scenario agreed in advance** between
several agents. It defines:

- **Who speaks first**, and with which performative
- **Which answers are expected** at each step
- **How the conversation ends** (success, refusal, timeout...)

Think of a protocol as an administrative form: everyone knows in which
order to fill in the boxes, what each box means, and when the form is
complete. Without this shared framework, every exchange would have to
be reinvented from scratch.

**Without a protocol** - two agents must invent their own language:

.. code-block:: text

   Alice -> Bob : "compute 6 * 7"
   Bob -> Alice : "42"
   Alice -> Bob : "what is 42?"   <- ambiguity: is it the answer?

**With a protocol** - the course of the exchange is predictable for
everyone:

.. code-block:: text

   Alice -> Bob : REQUEST  "compute 6 * 7"    <- formal request
   Bob -> Alice : INFORM   "42"               <- formal answer
   -> both agents know exactly what each message means

Why do protocols exist?
-----------------------

In a system with many agents that do not necessarily know each other,
protocols guarantee **interoperability**: an agent designed by one team
can talk to an agent designed by another team, as long as they follow
the same protocol.

It is the same logic as a human communication standard: when you see a
doctor, the consultation follows an implicit protocol (symptoms ->
diagnosis -> prescription). Everyone knows what comes next.

Protocols available in gAgent
-----------------------------

gAgent implements standard FIPA protocols. Each one is provided as
ready-made behaviours - you do not have to handle the message exchanges
by hand.

.. list-table::
   :widths: 20 35 45
   :header-rows: 1

   * - Protocol
     - Typical use case
     - Available behaviours
   * - **Request**
     - Ask an agent to perform an action and wait for its answer
     - ``RequestInitiator``, ``RequestParticipant``
   * - **Contract Net**
     - Give a task to the best candidate among several agents
     - ``ContractNetInitiator``, ``ContractNetParticipant``
   * - **Subscribe-Notify**
     - Receive automatic notifications at each state change
     - ``SubscribeInitiator``, ``SubscribeParticipant``

How gAgent simplifies protocols
-------------------------------

Without a framework, implementing a protocol means handling yourself
the sending of each message, the timeouts, the error cases, the
tracking of conversations... It is long and error-prone.

With gAgent, each protocol is wrapped in a behaviour. You only
implement **the business logic** - what is specific to your
application - and the framework handles the rest:

.. figure:: /figures/protocol-layers.svg
   :align: center

The next three tutorials present each protocol in detail.
