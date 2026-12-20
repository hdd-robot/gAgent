"""La liste écrite des événements du journal JSON suit le code.

Lancé par CTest (test_log_events_doc) :
    python3 tests/python/test_log_events_doc.py <racine du dépôt>

Chaque événement émis par le code (LOG_JSON("nom", ...), ses variantes
_WARNING et _ERROR, et logJson("nom", ...)) doit avoir sa section dans
doc/pages/log_events.rst et dans doc/en/pages/log_events.rst, et chacun de
ses champs doit y être nommé (``champ``). Une section qui ne correspond à
aucun événement du code est signalée aussi.
"""
import os, re, sys

ROOT = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), "..", "..")
SOURCES = ("src", "include", "platform", "view")
DOCS = ("doc/pages/log_events.rst", "doc/en/pages/log_events.rst")

CALL = re.compile(r'\b(?:LOG_JSON(?:_WARNING|_ERROR)?|logJson)\s*\(\s*(?:[A-Za-z_:]+\s*,\s*)?"(\w+)"')
FIELD = re.compile(r'(?:\{|LogField::(?:raw|ifSet)\()\s*"([\w-]+)"\s*,')


def statement(text, start):
    """Le texte de l'appel qui commence à `start`, jusqu'à sa parenthèse fermante."""
    depth, i, in_string = 0, text.index("(", start), False
    while i < len(text):
        c = text[i]
        if in_string:
            if c == "\\":
                i += 1
            elif c == '"':
                in_string = False
        elif c == '"':
            in_string = True
        elif c == "(":
            depth += 1
        elif c == ")":
            depth -= 1
            if depth == 0:
                return text[start:i + 1]
        i += 1
    return text[start:]


def emitted():
    """{événement: {champs}} pour tous les appels du code."""
    events = {}
    for top in SOURCES:
        for folder, _, files in os.walk(os.path.join(ROOT, top)):
            for name in files:
                # Logger.hpp ne contient que des exemples, dans ses commentaires.
                if not name.endswith((".cpp", ".hpp", ".h")) or name == "Logger.hpp":
                    continue
                with open(os.path.join(folder, name), encoding="utf-8") as f:
                    text = f.read()
                for m in CALL.finditer(text):
                    call = statement(text, m.start())
                    events.setdefault(m.group(1), set()).update(FIELD.findall(call))
    return events


def documented(path):
    """{événement: texte de sa section} : titres soulignés par des tildes."""
    with open(os.path.join(ROOT, path), encoding="utf-8") as f:
        lines = f.read().split("\n")
    sections, current = {}, None
    for i, line in enumerate(lines):
        nxt = lines[i + 1] if i + 1 < len(lines) else ""
        if line and nxt and set(nxt) <= set("~-=") and len(nxt) >= len(line):
            current = line.strip() if set(nxt) == {"~"} else None
            if current:
                sections[current] = ""
        elif current:
            sections[current] += line + "\n"
    return sections


def main():
    events = emitted()
    errors = []
    if len(events) < 50:
        errors.append("seulement %d événements trouvés dans le code" % len(events))
    for path in DOCS:
        sections = documented(path)
        for name in sorted(events):
            if name not in sections:
                errors.append("%s : pas de section pour l'événement %s" % (path, name))
                continue
            for field in sorted(events[name]):
                if "``%s``" % field not in sections[name]:
                    errors.append("%s : %s, champ %s absent" % (path, name, field))
        for name in sorted(set(sections) - set(events)):
            errors.append("%s : section %s sans événement dans le code" % (path, name))
    for e in errors:
        print("  [FAIL] " + e)
    print("%d événements dans le code, %d écart(s) avec la documentation" % (len(events), len(errors)))
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
