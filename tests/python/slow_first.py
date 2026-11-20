"""Répond à « lent » après 6 s, au reste immédiatement (test de décalage)."""
import os, sys, time
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "python"))
import gagent_py


class SlowFirst(gagent_py.Agent):
    def on_message(self, msg):
        if msg.content == "lent":
            time.sleep(6)
        return self.send("probe", "inform", "réponse à " + msg.content)


SlowFirst().run()
