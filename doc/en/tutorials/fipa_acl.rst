4 - FIPA ACL communication
==========================

Before writing a single line of code to make agents communicate, it is
important to understand *how* they talk to each other and *why* this
system was designed this way. This tutorial explains the fundamental
concepts of FIPA ACL communication.

Why a communication language between agents?
--------------------------------------------

When two people talk, they do not just exchange words. They know
instinctively whether the other person is **informing**, **asking**,
**proposing**, **refusing** or **accepting** something. This context -
what is called the **intention** behind the words - matters as much as
the words themselves.

Between software agents, it is the same. If an agent sends the message
``"42"`` to another, it means nothing without context: is it an answer?
A question? An error? An identifier?

**FIPA ACL** (Agent Communication Language) is an international standard
that solves this problem. It defines a structured message format in
which every message carries its intention explicitly. Agents no longer
have to guess - the message clearly says what it is.

.. note::

   FIPA (Foundation for Intelligent Physical Agents) is a
   standardization body that defined, in the 2000s, communication
   protocols for multi-agent systems. These standards are used today in
   many fields: robotics, simulation, distributed systems, artificial
   intelligence.

The notion of performative
--------------------------

The key word of the FIPA ACL language is the **performative**. It is
the label that indicates the intention of the message - what the sender
*does* by sending this message.

The term comes from linguistics: a **performative utterance** is a
sentence that performs an action by the very fact of being said. Saying
"I promise you" *is* a promise. Saying "I inform you" *is* an act of
informing.

In FIPA ACL, each message starts with its performative:

.. code-block:: text

   (inform               <- "I inform you that..."
    :sender   alice
    :receiver bob
    :content  "the temperature is 23°C"
   )

   (request              <- "I ask you to..."
    :sender   alice
    :receiver bob
    :content  "open the window"
   )

The performative is not an arbitrary convention - it commits the
sender. An agent that sends an ``inform`` asserts that the information
is true. An agent that sends a ``request`` really expects an action in
return.

Structure of a message
----------------------

A FIPA ACL message is made of **fields** that precisely describe the
communication:

.. list-table::
   :widths: 25 75
   :header-rows: 1

   * - Field
     - Role
   * - Performative
     - The intention of the message (``inform``, ``request``, etc.)
   * - ``:sender``
     - Who sends the message
   * - ``:receiver``
     - Who the message is for
   * - ``:content``
     - The content of the message (what we want to say)
   * - ``:conversation-id``
     - An identifier linking the messages of the same exchange
   * - ``:reply-with``
     - A reference the receiver must include in its reply
   * - ``:in-reply-to``
     - The reference of the message being answered
   * - ``:language``
     - The language used to express the content
   * - ``:ontology``
     - The shared vocabulary used to interpret the content

The ``:conversation-id``, ``:reply-with`` and ``:in-reply-to`` fields
are particularly important: they **link messages together** and make it
possible to follow a conversation that spans several exchanges.

Available performatives
-----------------------

gAgent implements the most used performatives of the FIPA standard.
Here is each of them, explained with an everyday example.

``INFORM`` - informing
~~~~~~~~~~~~~~~~~~~~~~

**What it means:** "I am announcing something to you. I guarantee that
it is true."

**Analogy:** A weather forecaster announcing "It will be 28°C
tomorrow."

**Use:** Passing on a result, a state update, a notification.

.. code-block:: text

   Alice -> Bob
   (inform
    :content "sensor 3 measures 87% humidity"
   )

``REQUEST`` - asking
~~~~~~~~~~~~~~~~~~~~

**What it means:** "I am asking you to perform an action. I expect you
to do it (or to explain why you cannot)."

**Analogy:** A manager telling an employee "Prepare the report for
tomorrow."

**Use:** Triggering an action in another agent.

.. code-block:: text

   Alice -> Bob
   (request
    :content "compute the route to Paris"
   )

``AGREE`` - agreeing
~~~~~~~~~~~~~~~~~~~~

**What it means:** "I have received your request and I agree to handle
it. The result will come later."

**Analogy:** An employee answering "Got it, I'm on it."

**Use:** Answering a ``request`` when the action takes time. The agent
confirms it has accepted the task before sending back the result.

.. code-block:: text

   Bob -> Alice  (in reply to the request)
   (agree
    :content "computing the route, please wait..."
   )

``REFUSE`` - refusing
~~~~~~~~~~~~~~~~~~~~~

**What it means:** "I have received your request, but I cannot or will
not handle it. Here is why."

**Analogy:** An employee answering "I can't do that, I'm already on
another project."

**Use:** Answering a ``request`` or a ``cfp`` that cannot be honoured.

.. code-block:: text

   Bob -> Alice  (in reply to the request)
   (refuse
    :content "route impossible: unknown destination"
   )

``FAILURE`` - failure
~~~~~~~~~~~~~~~~~~~~~

**What it means:** "I had accepted your request, I tried, but I failed.
Here is what happened."

**Analogy:** A courier calling to say "I tried to deliver the parcel
but the address does not exist."

**Use:** Reporting that an action that had been accepted could not be
completed.

.. code-block:: text

   Bob -> Alice  (after an agree)
   (failure
    :content "mapping service unavailable"
   )

``CFP`` - call for proposals
~~~~~~~~~~~~~~~~~~~~~~~~~~~~

**What it means:** "I have a task to be done. Who can do it, and on what
terms?"

**Analogy:** A buyer issuing a call for tenders: "I am looking for a
contractor to renovate my office."

**Use:** First message of the Contract Net protocol. The initiator
sends a CFP to several agents and waits for their proposals.

.. code-block:: text

   Coordinator -> [Carrier A, Carrier B, Carrier C]
   (cfp
    :content "delivery Paris->Lyon, 500kg, for tomorrow"
   )

``PROPOSE`` - proposing
~~~~~~~~~~~~~~~~~~~~~~~

**What it means:** "In response to your call for tenders, here is what
I propose."

**Analogy:** A contractor answering the call for tenders: "I can do it
for 850 euros, in 3 weeks."

**Use:** Answer to a ``cfp``. Contains the terms of the proposal.

.. code-block:: text

   Carrier A -> Coordinator
   (propose
    :content "I can deliver for 120 euros"
   )

``ACCEPT_PROPOSAL`` - accepting a proposal
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

**What it means:** "Your proposal has been selected. You have the
contract."

**Analogy:** The buyer calling back the chosen contractor: "We are
going with your offer."

**Use:** Sent by the Contract Net initiator to the winner of the call
for tenders.

.. code-block:: text

   Coordinator -> Carrier A
   (accept-proposal
    :content "proposal selected, go ahead with the delivery"
   )

``REJECT_PROPOSAL`` - rejecting a proposal
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

**What it means:** "Your proposal was not selected."

**Analogy:** The buyer emailing the contractors that were not chosen:
"We have chosen another offer."

**Use:** Sent by the Contract Net initiator to the agents whose
proposal was not selected.

.. code-block:: text

   Coordinator -> Carrier B
   (reject-proposal
    :content "a better offer was selected"
   )

``SUBSCRIBE`` - subscribing
~~~~~~~~~~~~~~~~~~~~~~~~~~~

**What it means:** "I want to be told every time a particular event
happens on your side."

**Analogy:** Subscribing to a newsletter: "Email me every time you
publish an article."

**Use:** First message of the Subscribe-Notify protocol. The subscribed
agent will receive automatic ``inform`` messages at each update.

.. code-block:: text

   Monitor -> Sensor
   (subscribe
    :content "notify me at each temperature change"
   )

``CANCEL`` - cancelling
~~~~~~~~~~~~~~~~~~~~~~~

**What it means:** "Cancel the request I made to you earlier."

**Analogy:** Unsubscribing from a newsletter.

**Use:** Ending a Subscribe-Notify subscription, or cancelling a
request in progress.

.. code-block:: text

   Monitor -> Sensor
   (cancel
    :content "end of monitoring"
   )

``NOT_UNDERSTOOD`` - not understood
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

**What it means:** "I have received your message but I did not
understand what you expected from me."

**Analogy:** "Sorry, I didn't quite get your question."

**Use:** Answer to any message whose content or performative cannot be
interpreted.

.. code-block:: text

   Bob -> Alice
   (not-understood
    :content "unknown performative in this context"
   )

How performatives follow one another
------------------------------------

Performatives are not used in isolation - they follow one another
according to **protocols** defined by the FIPA standard. Each protocol
describes the full dialogue between agents: who speaks first, which
answers are possible, how it ends.

**Request protocol** - the simplest:

.. figure:: /figures/seq-request.svg
   :align: center

**Contract Net protocol** - negotiation:

.. figure:: /figures/seq-contract-net.svg
   :align: center

**Subscribe-Notify protocol** - subscription:

.. figure:: /figures/seq-subscribe.svg
   :align: center

Key points
----------

- Every message has a **performative** that clearly says what it is.
- Messages are linked together by a **conversation identifier** - agents
  know which exchange each message belongs to.
- Performatives follow one another according to standard **protocols**
  - the next tutorials show how to use them in practice.
- An agent is never forced to answer with a specific performative - if
  it does not understand, it answers ``NOT_UNDERSTOOD``. If it cannot,
  it answers ``REFUSE``.

In the next tutorials, you will see how to send and receive these
messages in C++ with gAgent, and how to use the ready-made protocols
provided by the framework.
