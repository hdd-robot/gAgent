"""Tests de gagent-trace sur la trace d'une vraie simulation.

Lancé par CTest (test_trace_tool) :
    python3 tests/python/test_trace_tool.py <trace_scenario> <dossier de travail>

trace_scenario (tests/trace_scenario.cpp, SimExecutor) écrit son journal avec
GAGENT_LOG_DIR ; l'outil est ensuite lancé comme le ferait un utilisateur.
"""
import json, os, shutil, subprocess, sys, unittest

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
TOOL = os.path.join(ROOT, "python", "gagent-trace")
sys.path.insert(0, os.path.join(ROOT, "python"))
from gagent_py import trace

SCENARIO, WORK = sys.argv[1], sys.argv[2]
LOGS = os.path.join(WORK, "logs")


def tool(*args):
    p = subprocess.run([sys.executable, TOOL] + list(args), stdout=subprocess.PIPE,
                       stderr=subprocess.PIPE, universal_newlines=True)
    return p.returncode, p.stdout, p.stderr


def setUpModule():
    shutil.rmtree(WORK, ignore_errors=True)
    os.makedirs(WORK)
    env = dict(os.environ, GAGENT_LOG_DIR=LOGS)
    env.pop("GAGENT_LOG", None)
    subprocess.run([SCENARIO], env=env, check=True, stdout=subprocess.DEVNULL,
                   stderr=subprocess.DEVNULL)


class Simulation(unittest.TestCase):
    """La trace de trace_scenario, telle que la simulation l'a écrite."""

    def lines(self):
        files = [f for f in os.listdir(LOGS) if f.endswith(".jsonl")]
        self.assertEqual(len(files), 1, "un processus : un fichier")
        self.assertTrue(files[0].startswith("trace_scenario-"))
        with open(os.path.join(LOGS, files[0]), encoding="utf-8") as f:
            return [json.loads(l) for l in f]

    def test_trace_format(self):
        lines = self.lines()
        self.assertGreater(len(lines), 10)
        for n, ev in enumerate(lines):
            self.assertEqual(list(ev)[:4], ["schema", "ts", "vt_us", "seq"])
            self.assertEqual((ev["schema"], ev["seq"], ev["run"]), (1, n, "scenario"))
            self.assertNotIn("pid", ev)
        self.assertTrue(all(ev["msg"] for ev in lines if ev["event"] in ("acl_send", "acl_recv")))

    def test_merge(self):
        code, out, _ = tool("merge", LOGS)
        self.assertEqual(code, 0)
        merged = [json.loads(l) for l in out.splitlines()]
        self.assertEqual(merged, self.lines(), "un seul processus : la fusion rend la trace")
        target = os.path.join(WORK, "merged.jsonl")
        self.assertEqual(tool("merge", LOGS, "-o", target)[0], 0)
        with open(target, encoding="utf-8") as f:
            self.assertEqual(f.read(), out)

    def test_conv(self):
        conv = next(ev["conv"] for ev in self.lines()
                    if ev["event"] == "acl_send" and ev["to"] == "bob" and ev["perf"] == "request")
        code, out, _ = tool("conv", conv, LOGS)
        self.assertEqual(code, 0)
        rows = out.splitlines()
        self.assertEqual(len(rows), 4, out)
        self.assertEqual([r.split()[2] for r in rows], ["acl_send", "acl_recv", "acl_send", "acl_recv"])
        self.assertIn("alice -> bob  request", rows[0])
        self.assertIn("bob -> alice  inform", rows[2])
        code, out, _ = tool("conv", conv, LOGS, "--json")
        self.assertEqual([json.loads(l)["conv"] for l in out.splitlines()], [conv] * 4)
        code, out, err = tool("conv", "inconnue", LOGS)
        self.assertEqual((code, out), (1, ""))
        self.assertIn("inconnue", err)
        # Contenu écrit à part : la ligne dit où le trouver.
        code, out, _ = tool("conv", "grosse", LOGS)
        self.assertIn("blobs/", out)
        blob = next(ev["content_blob"] for ev in self.lines() if ev.get("conv") == "grosse")
        with open(os.path.join(LOGS, "blobs", blob)) as f:
            self.assertEqual(f.read(), "g" * 70000)

    def test_check(self):
        code, out, _ = tool("check", LOGS, "--json")
        self.assertEqual(code, 1, "des anomalies : code de sortie 1")
        found = json.loads(out)
        by_conv = lambda key: sorted(ev["conv"] for ev in found[key])
        self.assertEqual(by_conv("unreceived"), ["lente"])
        self.assertEqual(by_conv("unanswered"), ["perdue", "sans-reponse"])
        self.assertEqual(sorted((ev["conv"], ev["reason"]) for ev in found["dropped"]),
                         [("fantome", "no_such_agent"), ("perdue", "sim_loss")])
        self.assertEqual([(ev["subject"], ev["error"]) for ev in found["exceptions"]],
                         [("frank", "panne de frank")])
        self.assertNotIn("agent", found["exceptions"][0],
                         "simulation : pas d'agent de processus ; l'agent concerné est dans subject")
        self.assertEqual(found["signal_withheld"], [])

        code, out, _ = tool("check", LOGS)
        self.assertEqual(code, 1)
        for title in ("jamais reçus : 1", "sans réponse : 2", "(acl_drop) : 2",
                      "Exceptions dans un behaviour : 1", "panne de frank"):
            self.assertIn(title, out)

    def test_check_clean(self):
        # La seule conversation saine : rien à signaler, code 0.
        conv = next(ev["conv"] for ev in self.lines()
                    if ev["event"] == "acl_send" and ev["to"] == "bob" and ev["perf"] == "request")
        clean = os.path.join(WORK, "clean.jsonl")
        with open(clean, "w", encoding="utf-8") as f:
            for ev in self.lines():
                if ev.get("conv") == conv:
                    f.write(json.dumps(ev) + "\n")
        code, out, _ = tool("check", clean)
        self.assertEqual(code, 0, out)
        self.assertIn("Rien à signaler", out)

    def test_seq(self):
        code, out, _ = tool("seq", LOGS)
        self.assertEqual(code, 0)
        rows = out.splitlines()
        for name in ("alice", "bob", "carol", "dave", "ghost", "erin"):
            self.assertIn(name, rows[0])
        self.assertTrue(any("|-- request -->|" in r for r in rows), out)       # reçu
        self.assertTrue(any("|<-- inform ---|" in r for r in rows), out)       # la réponse
        self.assertTrue(any("request -" in r and "-x|" in r for r in rows), out)   # jeté
        self.assertTrue(any("inform -" in r and "-?|" in r for r in rows), out)    # jamais reçu
        self.assertIn("jamais reçu", rows[-1])

        code, out, _ = tool("seq", LOGS, "--format", "mermaid")
        self.assertEqual(code, 0)
        rows = out.splitlines()
        self.assertEqual(rows[0], "sequenceDiagram")
        self.assertIn("    participant p0 as alice", rows)
        self.assertIn("    p0->>p1: request", rows)
        self.assertIn("    p1->>p0: inform", rows)
        self.assertTrue(any("--x" in r and "(jeté)" in r for r in rows))
        self.assertTrue(any("--x" in r and "(jamais reçu)" in r for r in rows))

        code, out, _ = tool("seq", LOGS, "--conv", "perdue", "--format", "mermaid")
        self.assertEqual(out.count("\n"), 4, out)   # titre, deux participants, une flèche

    def test_usage(self):
        self.assertEqual(tool()[0], 2)
        self.assertEqual(tool("check", os.path.join(WORK, "absent"))[0], 2)


class SeveralProcesses(unittest.TestCase):
    """Plusieurs processus : lignes écrites à la main, au format du journal."""

    def write(self, name, events):
        d = os.path.join(WORK, "multi-" + self._testMethodName)   # un dossier par essai
        os.makedirs(d, exist_ok=True)
        with open(os.path.join(d, name), "w", encoding="utf-8") as f:
            for ev in events:
                f.write(json.dumps(ev) + "\n")
        return d

    def test_merge_order(self):
        def ev(ts, seq, agent, pid, event, **more):
            return dict({"schema": 1, "ts": "2026-12-20T10:00:%sZ" % ts, "mono_us": 1, "seq": seq,
                         "agent": agent, "pid": pid, "level": "info", "event": event}, **more)
        # L'horloge de bob retarde : il "reçoit" avant qu'alice n'ait envoyé.
        d = self.write("alice-10.jsonl", [
            ev("00.500", 0, "alice", 10, "agent_start", status="active"),
            ev("01.000", 1, "alice", 10, "acl_send", **{"from": "alice", "to": "bob", "perf": "request",
                                                        "conv": "c1", "msg": "m1"}),
            ev("01.200", 2, "alice", 10, "acl_recv", **{"from": "bob", "to": "alice", "perf": "inform",
                                                        "conv": "c1", "msg": "m2"}),
        ])
        self.write("bob-20.jsonl", [
            ev("00.900", 0, "bob", 20, "acl_recv", **{"from": "alice", "to": "bob", "perf": "request",
                                                      "conv": "c1", "msg": "m1"}),
            ev("00.950", 1, "bob", 20, "acl_send", **{"from": "bob", "to": "alice", "perf": "inform",
                                                      "conv": "c1", "msg": "m2"}),
            ev("03.000", 2, "bob", 20, "signal_withheld", target_pid=99, state="suspended",
               reason="pid-reused"),
        ])
        with open(os.path.join(d, "bob-20.jsonl"), "a") as f:
            f.write("ligne coupée {\n")
        code, out, err = tool("merge", d)
        self.assertEqual(code, 0)
        self.assertIn("1 ligne(s) illisible(s)", err)
        got = [(e["agent"], e["seq"]) for e in map(json.loads, out.splitlines())]
        self.assertEqual(got, [("alice", 0), ("alice", 1), ("bob", 0), ("bob", 1),
                               ("alice", 2), ("bob", 2)],
                         "ordre de chaque processus gardé, envoi avant réception")

        code, out, _ = tool("check", d, "--json")
        found = json.loads(out)
        self.assertEqual(code, 1)
        self.assertEqual([e["reason"] for e in found["signal_withheld"]], ["pid-reused"])
        self.assertEqual(found["unreceived"] + found["unanswered"] + found["dropped"], [])

    def test_silent_participant(self):
        """Une demande n'a de réponse que si elle vient de son destinataire."""
        def send(seq, src, dst, perf, msg):
            return {"schema": 1, "ts": "2026-12-20T10:00:0%d.000Z" % seq, "mono_us": seq, "seq": seq,
                    "agent": "tous", "pid": 1, "level": "info", "event": "acl_send",
                    "from": src, "to": dst, "perf": perf, "conv": "appel", "msg": msg}
        def recv(seq, src, dst, perf, msg):
            return dict(send(seq, src, dst, perf, msg), event="acl_recv")
        d = self.write("tous-1.jsonl", [
            send(0, "alice", "bob", "cfp", "m1"), recv(1, "alice", "bob", "cfp", "m1"),
            send(2, "alice", "carol", "cfp", "m2"), recv(3, "alice", "carol", "cfp", "m2"),
            send(4, "bob", "alice", "refuse", "m3"), recv(5, "bob", "alice", "refuse", "m3"),
        ])
        code, out, _ = tool("check", d, "--json")
        found = json.loads(out)
        self.assertEqual(code, 1)
        self.assertEqual([(e["to"], e["msg"]) for e in found["unanswered"]], [("carol", "m2")],
                         "bob a répondu, carol non : la réponse de bob ne vaut pas pour carol")

    def test_same_millisecond(self):
        """À la même milliseconde, mono_us départage deux processus."""
        def ev(mono, seq, agent, pid):
            return {"schema": 1, "ts": "2026-12-20T10:00:00.000Z", "mono_us": mono, "seq": seq,
                    "agent": agent, "pid": pid, "level": "info", "event": "tick"}
        d = self.write("alice-10.jsonl", [ev(500, 0, "alice", 10), ev(900, 1, "alice", 10)])
        self.write("bob-20.jsonl", [ev(100, 7, "bob", 20), ev(700, 8, "bob", 20), ev(950, 9, "bob", 20)])
        code, out, _ = tool("merge", d)
        self.assertEqual(code, 0)
        got = [(e["agent"], e["mono_us"]) for e in map(json.loads, out.splitlines())]
        self.assertEqual(got, [("bob", 100), ("alice", 500), ("bob", 700), ("alice", 900), ("bob", 950)])

    def test_msg_not_a_text(self):
        """Un champ msg qui n'est pas un texte (autre programme) ne fait rien planter."""
        base = {"schema": 1, "ts": "2026-12-20T10:00:00.000Z", "mono_us": 1, "agent": "x", "pid": 1,
                "level": "info"}
        d = self.write("x-1.jsonl", [
            dict(base, seq=0, event="acl_send", conv="c1", perf="inform", msg={"id": 4},
                 **{"from": "x", "to": "y"}),
            dict(base, seq=1, event="acl_recv", conv="c1", perf="inform", msg=["a"],
                 **{"from": "x", "to": "y"}),
            dict(base, seq=2, event="acl_drop", conv="c1", msg=12, reason="essai"),
            dict(base, seq=3, event="acl_send", conv="c1", perf="inform", msg="m9",
                 **{"from": "x", "to": "y"}),
        ])
        for args in (("merge", d), ("conv", "c1", d), ("check", d), ("seq", d),
                     ("seq", d, "--format", "mermaid")):
            code, out, err = tool(*args)
            self.assertNotIn("Traceback", err, args)
            self.assertIn(code, (0, 1), args)
        code, out, _ = tool("conv", "c1", d, "--json")
        self.assertEqual(len(out.splitlines()), 4, "les quatre lignes de la conversation")

    def test_mermaid_names(self):
        """Un nom d'agent ne peut pas casser le diagramme Mermaid."""
        base = {"schema": 1, "ts": "2026-12-20T10:00:00.000Z", "mono_us": 1, "agent": "x", "pid": 1,
                "level": "info", "event": "acl_send", "perf": "inform"}
        odd = 'a"b: c;d#e\nf'
        d = self.write("x-1.jsonl", [
            dict(base, seq=0, msg="m1", **{"from": odd, "to": "bob@hote-1.local"}),
            dict(base, seq=1, event="acl_recv", msg="m1", **{"from": odd, "to": "bob@hote-1.local"}),
        ])
        code, out, _ = tool("seq", d, "--format", "mermaid")
        self.assertEqual(code, 0)
        rows = out.splitlines()
        self.assertEqual(rows[1], "    participant p0 as a#34;b#58; c#59;d#35;e f")
        self.assertEqual(rows[2], "    participant p1 as bob@hote-1.local")
        self.assertEqual(rows[3], "    p0->>p1: inform")
        self.assertEqual(len(rows), 4, "le nom ne crée aucune ligne de plus")

    def test_library(self):
        streams, bad = trace.load([os.path.join(LOGS)])
        events = trace.merge(streams)
        self.assertEqual(bad, 0)
        self.assertEqual(len(trace.conversation(events, "perdue")), 2)
        self.assertTrue(trace.sequence(events).lstrip().startswith("alice"))


if __name__ == "__main__":
    unittest.main(argv=sys.argv[:1])
