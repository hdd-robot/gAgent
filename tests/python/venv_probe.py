"""Répond avec sys.prefix : montre quel interpréteur exécute le script."""
import os, sys
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "python"))
import gagent_py


class Probe(gagent_py.Agent):
    def on_message(self, msg):
        return self.send("probe", "inform", sys.prefix)


Probe().run()
