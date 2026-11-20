"""Renvoie le contenu reçu tel quel, plus un contenu objet imbriqué."""
import os, sys
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "python"))
import gagent_py


class Echo(gagent_py.Agent):
    def on_message(self, msg):
        nested = {"plan": {"étapes": ["a", 'b "c"', "d\\e"], "coût": 3}}
        return [self.send("probe", "inform", msg.content),
                {"action": "send", "to": "probe",
                 "msg": {"performative": "inform", "content": nested}}]


Echo().run()
