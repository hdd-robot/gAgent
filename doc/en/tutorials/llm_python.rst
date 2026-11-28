16 - Writing a Python agent
===========================

The Python script of your agent inherits from ``gagent_py.Agent``. This
class handles the communication protocol with C++ (reading JSON on
``stdin``, writing JSON on ``stdout``) - you only take care of the
logic.

The gagent_py library
---------------------

``gagent_py`` is included in the gAgent repository, in the ``python/``
directory. Install it with ``pip install ./python``, or add it to the
path:

.. code-block:: python

   import sys, os
   sys.path.insert(0, "/path/to/dist/python")   # or <gAgent repository>/python
   import gagent_py

Structure of a Python agent
---------------------------

.. code-block:: python

   class MyAgent(gagent_py.Agent):

       def on_start(self):
           """Called once at start-up."""
           # self.system_prompt - system prompt configured on the C++ side
           # self.model         - LLM model ("gpt-4o-mini", etc.)
           # self.max_tokens    - maximum reply length
           # self.max_history   - number of turns remembered
           pass

       def on_message(self, msg: gagent_py.ACLMessage):
           """Called for each ACL message received."""
           return self.noop()

       def on_tick(self):
           """Called periodically when no message arrives."""
           return self.noop()

       def on_stop(self):
           """Called before a clean stop."""
           pass

   if __name__ == "__main__":
       MyAgent().run()

Action methods
~~~~~~~~~~~~~~

Each callback returns **an action**, a **list** of actions, or ``None``
(no action):

.. list-table::
   :widths: 40 60
   :header-rows: 1

   * - Method
     - Effect
   * - ``self.noop()``
     - Do nothing
   * - ``self.send(to, performative, content, **kwargs)``
     - Send an ACL message to ``to``
   * - ``self.reply(msg, performative, content, **kwargs)``
     - Reply to ``msg`` (keeps the ``conversation_id``)
   * - ``self.delete()``
     - Delete the agent
   * - ``self.suspend()``
     - Suspend the agent
   * - ``self.wake()``
     - Wake the agent up

The ACLMessage class
~~~~~~~~~~~~~~~~~~~~

.. list-table::
   :widths: 30 70
   :header-rows: 1

   * - Attribute
     - Description
   * - ``msg.performative``
     - ``"request"``, ``"inform"``, ``"cfp"``, ``"cancel"``...
   * - ``msg.sender``
     - Name of the sending agent
   * - ``msg.content``
     - Text content of the message
   * - ``msg.conversation_id``
     - Conversation identifier
   * - ``msg.ontology``
     - Ontology of the message

The simplest way: a ready-made provider
---------------------------------------

``gagent_py.llm`` takes care of calling the LLM, of the history of each
conversation and of the C++ agent's tools:

.. code-block:: python

   from gagent_py.llm import connect, Assistant

   Assistant(connect("ollama", model="llama3.1")).run()   # or "anthropic", "openai", "echo"

The examples below show how to call an LLM by hand, to keep full
control. Providers and options: :doc:`../pages/python_agent`.

Example - agent with OpenAI
---------------------------

.. code-block:: python

   import os, sys
   sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "python"))
   import gagent_py

   try:
       from openai import OpenAI
       client = OpenAI(api_key=os.environ.get("OPENAI_API_KEY", ""))
   except ImportError:
       client = None

   class AdvisorAgent(gagent_py.Agent):

       def on_start(self):
           self._history = []
           mode = f"OpenAI {self.model}" if client else "echo mode"
           sys.stderr.write(f"[agent] started in {mode}\n")

       def on_message(self, msg):
           if msg.performative == "cancel":
               return self.delete()

           if msg.performative != "request":
               return self.noop()

           answer = self._ask(msg.content)
           return self.reply(msg, "inform", answer)

       def on_tick(self):
           return self.noop()

       def _ask(self, question):
           if not client:
               return f"[echo] {question}"

           self._history.append({"role": "user", "content": question})

           # Sliding window: keep the last max_history turns
           if len(self._history) > self.max_history * 2:
               self._history = self._history[-(self.max_history * 2):]

           try:
               rep = client.chat.completions.create(
                   model=self.model,
                   messages=[
                       {"role": "system", "content": self.system_prompt}
                   ] + self._history,
                   max_tokens=self.max_tokens,
               )
               text = rep.choices[0].message.content.strip()
               self._history.append({"role": "assistant", "content": text})
               return text
           except Exception as e:
               self._history.pop()
               return f"[error] {e}"

   if __name__ == "__main__":
       AdvisorAgent().run()

Example - agent with Claude (Anthropic)
---------------------------------------

.. code-block:: python

   import anthropic, gagent_py

   client = anthropic.Anthropic()  # reads ANTHROPIC_API_KEY

   class ClaudeAgent(gagent_py.Agent):

       def on_message(self, msg):
           if msg.performative == "cancel":
               return self.delete()
           if msg.performative != "request":
               return self.noop()

           rep = client.messages.create(
               model="claude-opus-5-5",
               max_tokens=self.max_tokens,
               system=self.system_prompt,
               messages=[{"role": "user", "content": msg.content}],
           )
           return self.reply(msg, "inform", rep.content[0].text)

   if __name__ == "__main__":
       ClaudeAgent().run()

Example - agent with Ollama (local, no API key)
-----------------------------------------------

Ollama runs an LLM locally. No API key, no data sent outside.

.. code-block:: bash

   # Install Ollama, then download a model
   ollama run llama3

.. code-block:: python

   import requests, gagent_py

   def ask_ollama(prompt, model="llama3"):
       r = requests.post(
           "http://localhost:11434/api/generate",
           json={"model": model, "prompt": prompt, "stream": False}
       )
       return r.json()["response"]

   class OllamaAgent(gagent_py.Agent):

       def on_message(self, msg):
           if msg.performative == "cancel":
               return self.delete()
           if msg.performative != "request":
               return self.noop()
           return self.reply(msg, "inform", ask_ollama(msg.content, self.model))

   if __name__ == "__main__":
       OllamaAgent().run()

.. tip::

   Set ``model="llama3"`` on the C++ side in the ``PythonBehaviour`` to
   select the Ollama model to use.

Error handling
--------------

A few good practices:

- Wrap the LLM call in a ``try/except`` so that a network error does not
  kill the script.
- Write debug logs to ``sys.stderr`` (not ``stdout``) - ``stdout`` is
  reserved for the JSON protocol with C++.
- On error, still answer the other party (for example with an error
  message through ``reply()``): otherwise it waits until its own
  timeout.

.. code-block:: python

   def on_message(self, msg):
       try:
           answer = self._call_llm(msg.content)
           return self.reply(msg, "inform", answer)
       except Exception as e:
           sys.stderr.write(f"[error] {e}\n")
           return self.reply(msg, "failure", str(e))
