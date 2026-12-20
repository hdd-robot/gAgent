"""Répond avec les variables d'environnement demandées, séparées par '|'."""
import os, sys
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "python"))
import gagent_py


class Echo(gagent_py.Agent):
    def on_message(self, msg):
        names = msg.content.split()
        return self.send("probe", "inform", "|".join(os.environ.get(n, "") for n in names))


Echo().run()
