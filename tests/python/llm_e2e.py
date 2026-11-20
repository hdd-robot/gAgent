"""Script de bout en bout : gagent_py.llm avec un faux client OpenAI (sans réseau).

Le faux LLM demande l'outil « assign » pour la tâche reçue, puis répond
« résultat : <résultat de l'outil> ». S'il ne voit pas l'outil, il le dit.
"""
import os, sys
from types import SimpleNamespace as NS
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "python"))
from gagent_py.llm import connect, Assistant


class FakeClient:
    def __init__(self):
        self.n = 0
        self.chat = NS(completions=NS(create=self.create))

    def create(self, **kw):
        last = kw["messages"][-1]
        if last["role"] == "tool":
            msg = NS(content="résultat : " + last["content"], tool_calls=None, refusal=None)
        elif "assign" not in [t["function"]["name"] for t in kw.get("tools", [])]:
            msg = NS(content="pas d'outil assign", tool_calls=None, refusal=None)
        else:
            self.n += 1
            task = last["content"].rsplit(": ", 1)[-1]
            msg = NS(content=None, refusal=None, tool_calls=[
                NS(id=f"call_{self.n}", function=NS(name="assign", arguments='{"task": "%s"}' % task))])
        return NS(choices=[NS(message=msg)])


Assistant(connect("openai", model="faux", client=FakeClient())).run()
