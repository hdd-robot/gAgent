"""Quitte avec le code 3 au premier message (test de plantage)."""
import os, sys
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "python"))
import gagent_py


class Crash(gagent_py.Agent):
    def on_message(self, msg):
        sys.exit(3)


Crash().run()
