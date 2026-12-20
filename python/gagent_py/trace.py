"""
gagent_py.trace - Lire les journaux JSON de gAgent (commande gagent-trace)

Les journaux viennent de GAGENT_LOG_DIR (un fichier .jsonl par processus)
ou de GAGENT_LOG (un seul fichier). Chaque commande prend un ou plusieurs
dossiers ou fichiers :

    gagent-trace merge logs/                 # tout, dans l'ordre, sur la sortie
    gagent-trace conv cnp-alice-1 logs/      # une conversation de bout en bout
    gagent-trace check logs/                 # ce qui s'est mal passé
    gagent-trace seq logs/ --conv cnp-alice-1 --format mermaid

    python3 -m gagent_py.trace check logs/   # sans le lanceur

check rend 0 si rien n'est signalé, 1 sinon ; 2 pour une erreur d'usage.

Bibliothèque standard seulement. Les champs lus sont ceux de
doc/pages/log_events.rst : msg, conv, from, to, perf, in_reply_to...
"""

from __future__ import annotations

import argparse
import calendar
import json
import os
import sys
import time
from typing import Any, Dict, Iterable, List, Optional, Tuple

__all__ = ["load", "merge", "check", "sequence", "main"]

Event = Dict[str, Any]

# Actes qui attendent une réponse de leur destinataire.
ASKING = ("request", "request-when", "request-whenever", "query-if", "query-ref",
          "cfp", "propose", "subscribe")


# -- Lecture -------------------------------------------------------------------

def _files(paths: Iterable[str]) -> List[str]:
    out: List[str] = []
    for p in paths:
        if os.path.isdir(p):
            out += sorted(os.path.join(p, f) for f in os.listdir(p) if f.endswith(".jsonl"))
        elif os.path.isfile(p):
            out.append(p)
        else:
            raise FileNotFoundError(p)
    return out


def _micros(ev: Event) -> int:
    """Instant de la ligne en microsecondes : temps virtuel, sinon "ts"."""
    vt = ev.get("vt_us")
    if isinstance(vt, int):
        return vt
    ts = ev.get("ts")
    if isinstance(ts, str) and len(ts) >= 19:
        try:
            whole = calendar.timegm(time.strptime(ts[:19], "%Y-%m-%dT%H:%M:%S"))
            frac = ts[19:].strip("Z.")
            return whole * 1000000 + (int((frac + "000000")[:6]) if frac.isdigit() else 0)
        except ValueError:
            pass
    return 0


def load(paths: Iterable[str]) -> Tuple[List[List[Event]], int]:
    """
    Lit les journaux. Rend les lignes rangées par processus (un fichier peut
    en contenir plusieurs), chacune dans l'ordre où il les a écrites, et le
    nombre de lignes illisibles.
    """
    streams: Dict[Tuple[str, Any], List[Event]] = {}
    bad = 0
    for path in _files(paths):
        with open(path, "r", encoding="utf-8", errors="replace") as f:
            for n, text in enumerate(f, 1):
                text = text.strip()
                if not text:
                    continue
                try:
                    ev = json.loads(text)
                except ValueError:
                    bad += 1
                    continue
                if not isinstance(ev, dict):
                    bad += 1
                    continue
                ev["_file"] = os.path.basename(path)
                ev["_line"] = n
                ev["_t"] = _micros(ev)
                streams.setdefault((path, ev.get("pid")), []).append(ev)
    return list(streams.values()), bad


def _msg(ev: Event) -> Optional[str]:
    """L'identifiant de message de la ligne ; None s'il manque ou n'est pas un texte."""
    msg = ev.get("msg")
    return msg if isinstance(msg, str) and msg else None


def _public(ev: Event) -> Event:
    return {k: v for k, v in ev.items() if not k.startswith("_")}


# -- Fusion --------------------------------------------------------------------

def _before(a: Event, ia: int, b: Event, ib: int) -> bool:
    """
    Vrai si la ligne a (du flux ia) passe avant la ligne b (du flux ib). À
    la même milliseconde, l'horloge monotone départage deux processus d'une
    même machine, puis le numéro de ligne, puis l'ordre des fichiers.
    """
    if a["_t"] != b["_t"]:
        return a["_t"] < b["_t"]
    ma, mb = a.get("mono_us"), b.get("mono_us")
    if _is_int(ma) and _is_int(mb) and ma != mb:
        return ma < mb
    sa, sb = a.get("seq"), b.get("seq")
    if _is_int(sa) and _is_int(sb) and sa != sb:
        return sa < sb
    return ia < ib


def _is_int(v: Any) -> bool:
    return isinstance(v, int) and not isinstance(v, bool)


def merge(streams: List[List[Event]]) -> List[Event]:
    """
    Une seule suite, dans l'ordre du temps. L'ordre de chaque processus est
    gardé, et une réception ne passe jamais avant l'envoi du même message
    (champ msg), même si deux horloges ne sont pas d'accord.
    """
    sent_in_logs = {_msg(ev) for s in streams for ev in s
                    if ev.get("event") == "acl_send" and _msg(ev)}
    heads = [0] * len(streams)
    emitted = set()
    out: List[Event] = []
    total = sum(len(s) for s in streams)
    while len(out) < total:
        best = blocked = None
        for i, s in enumerate(streams):
            if heads[i] >= len(s):
                continue
            ev = s[heads[i]]
            waits = (ev.get("event") == "acl_recv" and _msg(ev) in sent_in_logs
                     and _msg(ev) not in emitted)
            if waits:
                if blocked is None or _before(ev, i, streams[blocked][heads[blocked]], blocked):
                    blocked = i
            elif best is None or _before(ev, i, streams[best][heads[best]], best):
                best = i
        i = best if best is not None else blocked
        ev = streams[i][heads[i]]
        heads[i] += 1
        if ev.get("event") == "acl_send" and _msg(ev):
            emitted.add(_msg(ev))
        out.append(ev)
    return out


# -- Affichage d'une ligne -----------------------------------------------------

def _short(text: Any, width: int = 60) -> str:
    text = str(text).replace("\n", " ")
    return text if len(text) <= width else text[:width - 3] + "..."


def _who(ev: Event) -> str:
    agent = ev.get("agent")
    pid = ev.get("pid")
    if agent and pid is not None:
        return "%s[%s]" % (agent, pid)
    return str(agent or pid or "-")


def describe(ev: Event, full: bool = False) -> str:
    """Une ligne lisible pour un événement."""
    name = ev.get("event", "?")
    head = "%s  %-18s %-16s" % (ev.get("ts", "?"), _who(ev), name)
    if name in ("acl_send", "acl_recv", "acl_drop", "acl_unclaimed", "acl_not_sent"):
        parts = ["%s -> %s" % (ev.get("from", ev.get("agent", "?")), ev.get("to", "?")),
                 str(ev.get("perf", ""))]
        if ev.get("reason"):
            parts.append("(%s)" % ev["reason"])
        if ev.get("msg"):
            parts.append("msg=%s" % ev["msg"])
        if "content" in ev:
            parts.append(str(ev["content"]) if full else _short(ev["content"]))
        elif "content_blob" in ev:
            parts.append("contenu à part : blobs/%s (%s octets)"
                         % (ev["content_blob"], ev.get("content_size", "?")))
        return head + " " + "  ".join(p for p in parts if p)
    skip = ("schema", "ts", "vt_us", "mono_us", "seq", "agent", "pid", "level", "event")
    rest = ["%s=%s" % (k, v if full else _short(v)) for k, v in ev.items()
            if k not in skip and not k.startswith("_")]
    level = ev.get("level")
    mark = "" if level in (None, "info", "debug") else "[%s] " % level
    return head + " " + mark + " ".join(rest)


# -- Conversation --------------------------------------------------------------

def conversation(events: List[Event], conv: str) -> List[Event]:
    """Les lignes d'une conversation, et celles qui parlent de ses messages."""
    ids = {_msg(ev) for ev in events if ev.get("conv") == conv and _msg(ev)}
    return [ev for ev in events
            if ev.get("conv") == conv or (_msg(ev) and _msg(ev) in ids)]


# -- Vérifications -------------------------------------------------------------

def check(events: List[Event]) -> Dict[str, List[Event]]:
    """
    Ce qui s'est mal passé, par rubrique :
      unreceived       envoi (acl_send) dont le message n'a été ni reçu ni jeté
      unanswered       demande, reçue ou non, à laquelle son destinataire n'a pas répondu
      dropped          acl_drop
      exceptions       behaviour_exception
      signal_withheld  signal non envoyé
      errors           autres lignes de niveau error ou critical
    """
    received: Dict[str, int] = {}
    dropped_ids = set()
    for ev in events:
        if _msg(ev):
            if ev.get("event") == "acl_recv":
                received[_msg(ev)] = received.get(_msg(ev), 0) + 1
            elif ev.get("event") == "acl_drop":
                dropped_ids.add(_msg(ev))

    found: Dict[str, List[Event]] = {k: [] for k in (
        "unreceived", "unanswered", "dropped", "exceptions", "signal_withheld", "errors")}

    sends = [(i, ev) for i, ev in enumerate(events) if ev.get("event") == "acl_send"]
    for _, ev in sends:
        msg = _msg(ev)
        if not msg or msg in dropped_ids:
            continue
        if received.get(msg, 0) > 0:
            received[msg] -= 1
        else:
            found["unreceived"].append(ev)

    for i, ev in sends:
        if ev.get("perf") not in ASKING:
            continue
        conv, tag = ev.get("conv"), ev.get("reply_with")
        if not conv and not tag:
            continue          # rien ne relierait une réponse à cette demande
        asker, asked = ev.get("from"), ev.get("to")
        answered = False
        for j, other in sends:
            if j <= i or other.get("from") == asker:
                continue
            # Seule une réponse de celui à qui la demande était adressée
            # compte : un autre participant de la conversation ne répond pas
            # à sa place.
            if asked and other.get("from") != asked:
                continue
            if (conv and other.get("conv") == conv) or (tag and other.get("in_reply_to") == tag):
                answered = True
                break
        if not answered:
            found["unanswered"].append(ev)

    for ev in events:
        name = ev.get("event")
        if name == "acl_drop":
            found["dropped"].append(ev)
        elif name == "behaviour_exception":
            found["exceptions"].append(ev)
        elif name == "signal_withheld":
            found["signal_withheld"].append(ev)
        elif ev.get("level") in ("error", "critical"):
            found["errors"].append(ev)
    return found


_TITLES = (
    ("unreceived", "Messages envoyés, jamais reçus"),
    ("unanswered", "Demandes restées sans réponse"),
    ("dropped", "Messages jetés (acl_drop)"),
    ("exceptions", "Exceptions dans un behaviour"),
    ("signal_withheld", "Signaux non envoyés (signal_withheld)"),
    ("errors", "Autres erreurs"),
)


# -- Diagramme de séquence -----------------------------------------------------

def _arrows(events: List[Event]) -> Tuple[List[str], List[Tuple[str, str, str, str]]]:
    """Les participants, dans l'ordre d'apparition, et les flèches (de, à, texte, sort)."""
    fate: Dict[str, str] = {}
    for ev in events:
        if _msg(ev):
            if ev.get("event") == "acl_recv":
                fate[_msg(ev)] = "ok"
            elif ev.get("event") == "acl_drop":
                fate.setdefault(_msg(ev), "drop")
    names: List[str] = []
    arrows = []
    for ev in events:
        if ev.get("event") != "acl_send":
            continue
        a, b = str(ev.get("from") or "?"), str(ev.get("to") or "?")
        for n in (a, b):
            if n not in names:
                names.append(n)
        # Sans identifiant (ancienne trace), le sort du message est inconnu.
        how = fate.get(_msg(ev), "lost") if _msg(ev) else "ok"
        arrows.append((a, b, str(ev.get("perf", "")), how))
    return names, arrows


def _mermaid(text: str) -> str:
    """
    Un texte pour Mermaid : tout caractère qui pourrait y avoir un sens
    (guillemet, deux-points, point-virgule, dièse, retour à la ligne...) est
    écrit par son code, "#34;" pour un guillemet.
    """
    out = []
    for ch in text:
        if ch.isalnum() or ch in " _.@-/":
            out.append(ch)
        elif ch in "\r\n\t":
            out.append(" ")
        else:
            out.append("#%d;" % ord(ch))
    return "".join(out) or "?"


def sequence(events: List[Event], fmt: str = "text") -> str:
    """Diagramme de séquence des envois : "text" ou "mermaid"."""
    names, arrows = _arrows(events)
    if fmt == "mermaid":
        ident = {n: "p%d" % i for i, n in enumerate(names)}
        lines = ["sequenceDiagram"]
        for n in names:
            lines.append("    participant %s as %s" % (ident[n], _mermaid(n)))
        for a, b, label, how in arrows:
            arrow = "->>" if how == "ok" else "--x"
            note = {"ok": "", "drop": " (jeté)", "lost": " (jamais reçu)"}[how]
            lines.append("    %s%s%s: %s%s" % (ident[a], arrow, ident[b], _mermaid(label), note))
        return "\n".join(lines) + "\n"

    if not names:
        return "(aucun envoi)\n"
    width = max(14, max(len(n) for n in names) + 2,
                max((len(label) for _, _, label, _ in arrows), default=0) + 8)
    col = {n: i * width + width // 2 for i, n in enumerate(names)}
    total = width * len(names)

    def lifelines() -> List[str]:
        row = [" "] * total
        for n in names:
            row[col[n]] = "|"
        return row

    out = ["".join(n.center(width) for n in names).rstrip()]
    for a, b, label, how in arrows:
        row = lifelines()
        if a == b:
            text = "|<-- " + label
            row[col[a]:col[a] + len(text)] = list(text)
        else:
            lo, hi = sorted((col[a], col[b]))
            for x in range(lo + 1, hi):
                row[x] = "-"
            end = {"ok": ">" if col[b] > col[a] else "<", "drop": "x", "lost": "?"}[how]
            row[hi - 1 if col[b] > col[a] else lo + 1] = end
            text = " %s " % label
            start = lo + 1 + max(0, (hi - lo - 1 - len(text)) // 2)
            row[start:start + len(text)] = list(text)
        out.append("".join(row).rstrip())
    out.append("".join(lifelines()).rstrip())
    if any(how != "ok" for _, _, _, how in arrows):
        out.append("")
        out.append("x : message jeté    ? : message jamais reçu")
    return "\n".join(out) + "\n"


# -- Ligne de commande ---------------------------------------------------------

def _read(paths: List[str]) -> List[Event]:
    streams, bad = load(paths)
    if bad:
        sys.stderr.write("gagent-trace : %d ligne(s) illisible(s) ignorée(s)\n" % bad)
    return merge(streams)


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(
        prog="gagent-trace",
        description="Lit les journaux JSON de gAgent (GAGENT_LOG_DIR, GAGENT_LOG).")
    sub = parser.add_subparsers(dest="command")

    p = sub.add_parser("merge", help="toutes les lignes, dans l'ordre du temps")
    p.add_argument("paths", nargs="+", metavar="chemin", help="dossier ou fichier .jsonl")
    p.add_argument("-o", "--output", help="fichier de sortie (sinon la sortie standard)")

    p = sub.add_parser("conv", help="une conversation de bout en bout")
    p.add_argument("id", help="identifiant de conversation (champ conv)")
    p.add_argument("paths", nargs="+", metavar="chemin")
    p.add_argument("--json", action="store_true", help="les lignes JSON telles quelles")
    p.add_argument("--full", action="store_true", help="contenus entiers")

    p = sub.add_parser("check", help="ce qui s'est mal passé")
    p.add_argument("paths", nargs="+", metavar="chemin")
    p.add_argument("--json", action="store_true", help="le résultat en JSON")

    p = sub.add_parser("seq", help="diagramme de séquence des messages")
    p.add_argument("paths", nargs="+", metavar="chemin")
    p.add_argument("--conv", help="seulement cette conversation")
    p.add_argument("--format", choices=("text", "mermaid"), default="text")

    args = parser.parse_args(argv)
    if not args.command:
        parser.print_usage(sys.stderr)
        return 2
    try:
        events = _read(args.paths)
    except (OSError, FileNotFoundError) as e:
        sys.stderr.write("gagent-trace : %s\n" % e)
        return 2

    out = sys.stdout
    if args.command == "merge":
        if args.output:
            out = open(args.output, "w", encoding="utf-8")
        for ev in events:
            out.write(json.dumps(_public(ev), ensure_ascii=False, separators=(",", ":")) + "\n")
        if args.output:
            out.close()
        return 0

    if args.command == "conv":
        found = conversation(events, args.id)
        if not found:
            sys.stderr.write("gagent-trace : aucune ligne pour la conversation %s\n" % args.id)
            return 1
        for ev in found:
            if args.json:
                out.write(json.dumps(_public(ev), ensure_ascii=False, separators=(",", ":")) + "\n")
            else:
                out.write(describe(ev, args.full) + "\n")
        return 0

    if args.command == "check":
        found = check(events)
        count = sum(len(v) for v in found.values())
        if args.json:
            json.dump({k: [_public(e) for e in v] for k, v in found.items()}, out,
                      ensure_ascii=False, indent=1)
            out.write("\n")
        else:
            out.write("%d ligne(s) lue(s)\n" % len(events))
            for key, title in _TITLES:
                if found[key]:
                    out.write("\n%s : %d\n" % (title, len(found[key])))
                    for ev in found[key]:
                        out.write("  " + describe(ev) + "\n")
            out.write("\n" + ("Rien à signaler.\n" if not count
                              else "%d anomalie(s).\n" % count))
        return 1 if count else 0

    if args.command == "seq":
        if args.conv:
            events = conversation(events, args.conv)
        out.write(sequence(events, args.format))
        return 0
    return 2


if __name__ == "__main__":
    sys.exit(main())
