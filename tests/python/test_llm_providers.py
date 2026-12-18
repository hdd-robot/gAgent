"""Tests des fournisseurs LLM de gagent_py (faux clients : ni réseau, ni clé).

Lancé par CTest (test_python_llm) : python3 tests/python/test_llm_providers.py
"""
import json, os, sys, unittest
from types import SimpleNamespace as NS

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "python"))
import gagent_py
from gagent_py.llm import connect, Assistant

TOOLS = [{"name": "add", "description": "Additionne",
          "inputSchema": {"type": "object", "properties": {"a": {"type": "number"},
                                                            "b": {"type": "number"}},
                          "required": ["a", "b"]}}]


def message(content="2+3 ?", conv="conv-1", sender="client"):
    return gagent_py.ACLMessage({"performative": "request", "sender": sender, "content": content,
                                 "conversation_id": conv, "reply_with": "rw-1"})


def agent(tools=TOOLS):
    a = gagent_py.Agent()
    a.tools, a.system_prompt = tools, "Tu es un calculateur."
    return a


def tool_result(call_id, ok=True, content=None, error=""):
    return gagent_py.ToolResult({"call_id": call_id, "tool": "add", "ok": ok,
                                 "content": content, "error": error})


# -- Faux clients -------------------------------------------------------------

class FakeAnthropic:
    """Rejoue des réponses écrites d'avance ; garde les requêtes reçues."""

    def __init__(self, replies):
        self.replies, self.requests = list(replies), []
        self.beta = NS(messages=NS(create=self._create))
        self.messages = NS(create=self._create)

    def _create(self, **kw):
        self.requests.append(json.loads(json.dumps(kw, default=lambda o: o.__dict__)))
        return self.replies.pop(0)


def a_text(text):
    return NS(stop_reason="end_turn", content=[NS(type="text", text=text)])


def a_tools(*calls):
    return NS(stop_reason="tool_use",
              content=[NS(type="text", text="je calcule")] +
                      [NS(type="tool_use", id=i, name=n, input=x) for i, n, x in calls])


class FakeOpenAI:
    def __init__(self, replies):
        self.replies, self.requests = list(replies), []
        self.chat = NS(completions=NS(create=self._create))

    def _create(self, **kw):
        self.requests.append(json.loads(json.dumps(kw)))
        return NS(choices=[NS(message=self.replies.pop(0))])


def o_text(text):
    return NS(content=text, tool_calls=None, refusal=None)


def o_tools(*calls):
    return NS(content=None, refusal=None,
              tool_calls=[NS(id=i, function=NS(name=n, arguments=x)) for i, n, x in calls])


# -- Tests --------------------------------------------------------------------

class Anthropic(unittest.TestCase):
    def test_texte_seul(self):
        fake = FakeAnthropic([a_text("bonjour")])
        acts = connect("anthropic", client=fake).decide(agent([]), message("salut"))
        self.assertEqual(acts, [{"action": "send", "to": "client", "msg": {
            "performative": "inform", "content": "bonjour",
            "conversation_id": "conv-1", "in_reply_to": "rw-1"}}])
        req = fake.requests[0]
        self.assertEqual(req["model"], "claude-opus-5-5")
        self.assertEqual(req["system"], "Tu es un calculateur.")
        self.assertEqual(req["fallbacks"], "default")
        self.assertNotIn("tools", req)

    def test_outil_puis_reponse(self):
        fake = FakeAnthropic([a_tools(("tu1", "add", {"a": 2, "b": 3})), a_text("5")])
        llm, ag = connect("anthropic", client=fake), agent()
        acts = llm.decide(ag, message())
        self.assertEqual(acts, [{"action": "call", "tool": "add", "args": {"a": 2, "b": 3},
                                 "call_id": "c1"}])
        self.assertEqual(fake.requests[0]["tools"][0]["input_schema"]["required"], ["a", "b"])
        acts = llm.on_tool_result(ag, tool_result("c1", content=5))
        self.assertEqual(acts[0]["msg"]["content"], "5")
        last = fake.requests[1]["messages"][-1]
        self.assertEqual(last, {"role": "user", "content": [
            {"type": "tool_result", "tool_use_id": "tu1", "content": "5", "is_error": False}]})

    def test_deux_outils_un_seul_message_de_resultats(self):
        fake = FakeAnthropic([a_tools(("t1", "add", {"a": 1, "b": 1}), ("t2", "add", {"a": 2, "b": 2})),
                              a_text("2 et 4")])
        llm, ag = connect("anthropic", client=fake), agent()
        self.assertEqual([a["call_id"] for a in llm.decide(ag, message())], ["c1", "c2"])
        self.assertEqual(llm.on_tool_result(ag, tool_result("c2", content=4)), [])  # attendre c1
        acts = llm.on_tool_result(ag, tool_result("c1", content=2))
        self.assertEqual(acts[0]["msg"]["content"], "2 et 4")
        results = fake.requests[1]["messages"][-1]["content"]
        self.assertEqual([r["tool_use_id"] for r in results], ["t1", "t2"])   # ordre des appels

    def test_refus_du_garde_fou_rendu_en_erreur(self):
        fake = FakeAnthropic([a_tools(("t1", "add", {"a": 1, "b": 1})), a_text("tant pis")])
        llm, ag = connect("anthropic", client=fake), agent()
        llm.decide(ag, message())
        llm.on_tool_result(ag, tool_result("c1", ok=False, error="refusé par capacite : plein"))
        r = fake.requests[1]["messages"][-1]["content"][0]
        self.assertTrue(r["is_error"])
        self.assertEqual(r["content"], "refusé par capacite : plein")

    def test_refus_du_modele(self):
        fake = FakeAnthropic([NS(stop_reason="refusal", content=[])])
        acts = connect("anthropic", client=fake).decide(agent(), message())
        self.assertEqual(acts[0]["msg"]["performative"], "failure")

    def test_sans_repli(self):
        fake = FakeAnthropic([a_text("ok")])
        connect("anthropic", client=fake, fallbacks=False).decide(agent([]), message())
        self.assertNotIn("fallbacks", fake.requests[0])


class OpenAI(unittest.TestCase):
    def test_outil_puis_reponse(self):
        fake = FakeOpenAI([o_tools(("call_9", "add", '{"a": 2, "b": 3}')), o_text("5")])
        llm, ag = connect("openai", model="gpt-test", client=fake), agent()
        acts = llm.decide(ag, message())
        self.assertEqual(acts[0]["args"], {"a": 2, "b": 3})
        self.assertEqual(fake.requests[0]["tools"][0]["function"]["name"], "add")
        self.assertEqual(fake.requests[0]["messages"][0], {"role": "system",
                                                          "content": "Tu es un calculateur."})
        acts = llm.on_tool_result(ag, tool_result("c1", content=5))
        self.assertEqual(acts[0]["msg"]["content"], "5")
        msgs = fake.requests[1]["messages"]
        self.assertEqual(msgs[-2]["tool_calls"][0]["id"], "call_9")
        self.assertEqual(msgs[-1], {"role": "tool", "tool_call_id": "call_9", "content": "5"})

    def test_arguments_illisibles(self):
        # Arguments qui ne sont pas du JSON : erreur rendue au LLM, sans appeler gAgent.
        fake = FakeOpenAI([o_tools(("x", "add", "{a:")), o_text("désolé")])
        acts = connect("openai", model="m", client=fake).decide(agent(), message())
        self.assertEqual(acts[0]["msg"]["content"], "désolé")
        self.assertEqual(fake.requests[1]["messages"][-1]["content"],
                         "erreur : arguments : JSON invalide")

    def test_ollama_par_defaut(self):
        with self.assertRaises(ValueError):
            connect("ollama")
        fake = FakeOpenAI([o_text("ok")])
        acts = connect("ollama", model="llama3.1", client=fake).decide(agent([]), message())
        self.assertEqual(acts[0]["msg"]["content"], "ok")


class Boucle(unittest.TestCase):
    def test_trop_de_tours(self):
        fake = FakeOpenAI([o_tools((f"t{i}", "add", '{"a":1,"b":1}')) for i in range(3)])
        llm, ag = connect("openai", model="m", client=fake, max_rounds=2), agent()
        llm.decide(ag, message())
        acts = llm.on_tool_result(ag, tool_result("c1", content=2))
        acts = llm.on_tool_result(ag, tool_result("c2", content=2))
        self.assertEqual(acts[0]["msg"]["performative"], "failure")
        self.assertEqual(len(fake.requests), 2)

    def test_message_pendant_un_tour_d_outils(self):
        fake = FakeOpenAI([o_tools(("t1", "add", '{"a":1,"b":1}')), o_text("2"), o_text("suite")])
        llm, ag = connect("openai", model="m", client=fake), agent()
        llm.decide(ag, message("1+1"))
        self.assertEqual(llm.decide(ag, message("et après ?")), [])       # mis en attente
        acts = llm.on_tool_result(ag, tool_result("c1", content=2))
        self.assertEqual([a["msg"]["content"] for a in acts], ["2", "suite"])

    def test_conversations_separees(self):
        fake = FakeOpenAI([o_text("a"), o_text("b")])
        llm, ag = connect("openai", model="m", client=fake), agent([])
        llm.decide(ag, message("x", conv="c-A"))
        llm.decide(ag, message("y", conv="c-B"))
        self.assertEqual([m["content"] for m in fake.requests[1]["messages"] if m["role"] == "user"],
                         ["Message FIPA ACL de client (request) : y"])

    def test_echo_et_assistant(self):
        a = Assistant(connect("echo"))
        a.tools = []
        self.assertEqual(a.on_message(message("salut"))[0]["msg"]["content"],
                         "[echo] Message FIPA ACL de client (request) : salut")

    def test_panne_du_llm(self):
        class Down:
            chat = NS(completions=NS(create=lambda **kw: (_ for _ in ()).throw(OSError("réseau coupé"))))
        acts = connect("openai", model="m", client=Down()).decide(agent([]), message())
        self.assertEqual(acts[0]["msg"]["performative"], "failure")
        self.assertIn("réseau coupé", acts[0]["msg"]["content"])

    def test_forget(self):
        fake = FakeOpenAI([o_text("a"), o_text("b")])
        llm, ag = connect("openai", model="m", client=fake), agent([])
        llm.decide(ag, message("x"))
        llm.forget("conv-1")
        llm.decide(ag, message("y"))
        self.assertEqual(len([m for m in fake.requests[1]["messages"] if m["role"] == "user"]), 1)

    def test_fournisseur_inconnu(self):
        with self.assertRaises(ValueError):
            connect("nope")



class TestComplete(unittest.TestCase):
    """gagent_py.complete : une question, une réponse, sans agent."""

    def test_anthropic(self):
        from gagent_py.complete import complete
        fake = FakeAnthropic([a_text("Trois étapes.")])
        self.assertEqual(complete("anthropic", "Résume.", system="Concis.", max_tokens=50,
                                  client=fake), "Trois étapes.")
        req = fake.requests[0]
        self.assertEqual((req["system"], req["max_tokens"]), ("Concis.", 50))
        self.assertEqual(req["messages"][-1]["content"], "Résume.")
        self.assertNotIn("tools", req)

    def test_openai(self):
        from gagent_py.complete import complete
        fake = FakeOpenAI([o_text("oui")])
        self.assertEqual(complete("openai", "Vrai ?", model="m", client=fake), "oui")

    def test_ligne_de_commande(self):
        import subprocess
        env = dict(os.environ, PYTHONPATH=os.path.join(os.path.dirname(__file__), "..", "..", "python"))
        run = lambda req: json.loads(subprocess.run(
            [sys.executable, "-m", "gagent_py.complete"], input=json.dumps(req), env=env,
            capture_output=True, text=True, check=True).stdout)
        self.assertEqual(run({"provider": "echo", "prompt": "bonjour"}), {"text": "[echo] bonjour"})
        self.assertIn("fournisseur inconnu", run({"provider": "nope", "prompt": "x"})["error"])
        self.assertIn("KeyError", run({"prompt": "x"})["error"])

    def test_ligne_de_commande_utf8(self):
        """Entrée et sortie en UTF-8, quelle que soit la locale."""
        import subprocess
        base = dict(os.environ, PYTHONPATH=os.path.join(os.path.dirname(__file__), "..", "..", "python"))
        text = "é « € » 日本"
        for extra in ({"PYTHONIOENCODING": "ascii"}, {"PYTHONIOENCODING": "latin-1"},
                      {"LC_ALL": "C", "PYTHONUTF8": "0", "PYTHONCOERCECLOCALE": "0"}):
            env = {k: v for k, v in base.items() if k not in ("PYTHONIOENCODING", "PYTHONUTF8")}
            env.update(extra)
            out = subprocess.run(
                [sys.executable, "-m", "gagent_py.complete"],
                input=json.dumps({"provider": "echo", "prompt": text}, ensure_ascii=False).encode("utf-8"),
                env=env, capture_output=True, check=True).stdout
            self.assertEqual(json.loads(out.decode("utf-8")), {"text": "[echo] " + text}, extra)
        # Entrée illisible : une réponse d'erreur, toujours en JSON.
        out = subprocess.run([sys.executable, "-m", "gagent_py.complete"], input=b'{"prompt": "\xff"}',
                             env=base, capture_output=True, check=True).stdout
        self.assertIn("UnicodeDecodeError", json.loads(out.decode("utf-8"))["error"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
