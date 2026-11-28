"""
llm_planner.py - Script de l'agent 'constructeur' (examples/llm_planner.cpp)

Le LLM reçoit la demande et les outils de l'agent C++ (execute_plan,
pddl_plan) ; gagent_py.llm fait la traduction avec le service choisi :

    GAGENT_LLM=demo       (défaut) LLM de démonstration, écrit d'avance, sans clé
    GAGENT_LLM=anthropic  Claude          (pip install anthropic ; ANTHROPIC_API_KEY)
    GAGENT_LLM=openai     OpenAI          (pip install openai ; OPENAI_API_KEY)
    GAGENT_LLM=ollama     LLM local       (pip install openai ; serveur Ollama)
    GAGENT_LLM_MODEL=...    modèle (obligatoire pour openai et ollama)

Le LLM de démonstration se trompe exprès : il propose d'abord un plan faux,
lit le refus du garde-fou, demande un plan à S-Planner, puis l'exécute.
"""

import json
import os
import sys
from types import SimpleNamespace as NS

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "python"))
from gagent_py.llm import Assistant, connect


def log(text):
    sys.stderr.write(f"[llm] {text}\n")
    sys.stderr.flush()


class DemoLLM:
    """Faux client au format OpenAI : un raisonnement écrit d'avance."""

    def __init__(self):
        self.n = 0
        self.chat = NS(completions=NS(create=self.create))

    def _call(self, tool, args):
        self.n += 1
        log(f"appelle {tool} {json.dumps(args, ensure_ascii=False)}")
        return NS(content=None, refusal=None, tool_calls=[
            NS(id=f"demo_{self.n}", function=NS(name=tool, arguments=json.dumps(args)))])

    def _say(self, text):
        log(f"répond : {text}")
        return NS(content=text, tool_calls=None, refusal=None)

    def create(self, **kw):
        msgs = kw["messages"]
        last = msgs[-1]
        if last["role"] == "user":                      # nouvelle demande
            m = self._call("execute_plan", {"plan": ["(stack a b)", "(stack b c)"]})
        else:                                           # résultat d'un outil
            previous = msgs[-2]["tool_calls"][0]["function"]["name"]
            content = last["content"]
            log(f"reçoit le résultat de {previous} : {content}")
            if previous == "execute_plan" and content.startswith("erreur"):
                m = self._call("pddl_plan", {})         # refusé : demander un plan
            elif previous == "pddl_plan":
                self.plan = json.loads(content)["plan"]
                m = self._call("execute_plan", {"plan": self.plan})
            else:
                m = self._say(f"Tour construite en {len(self.plan)} étapes : "
                              + " ".join(self.plan))
        return NS(choices=[NS(message=m)])


choix = os.environ.get("GAGENT_LLM", "demo")
if choix == "demo":
    llm = connect("openai", model="demo", client=DemoLLM())
else:
    llm = connect(choix, model=os.environ.get("GAGENT_LLM_MODEL"))
log(f"fournisseur : {choix}")


class Constructeur(Assistant):
    def on_message(self, msg):
        if msg.performative == "cancel":
            return self.delete()
        return super().on_message(msg)


Constructeur(llm).run()
