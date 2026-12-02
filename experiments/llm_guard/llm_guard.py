"""
llm_guard.py - Script de l'agent 'constructeur' de l'expérience (llm_guard.cpp).

Modèle OpenAI choisi par GAGENT_LLM_MODEL ; clé dans OPENAI_API_KEY.
"""
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "python"))
from gagent_py.llm import Assistant, connect

llm = connect("openai", model=os.environ["GAGENT_LLM_MODEL"])


class Constructeur(Assistant):
    def on_message(self, msg):
        if msg.performative == "cancel":
            return self.delete()
        return super().on_message(msg)


Constructeur(llm).run()
