#!/usr/bin/env python3
"""Checks the Switch 2 frontend's translation tables.

src/frontend/switch2/Lang<Language>.inc each hold `{"English", "translation"},`
entries (see Lang.h). LangKorean.inc is the reference: every other table must
have exactly its English keys. For every table this checks:

  - no key missing or extra (against LangKorean.inc), no key twice;
  - the printf conversions (%s, %d, %.0f, %zu, ...) of the translation are
    those of the English text, in the same order; %% is free;
  - the [ ] and { } marks (colored parts, see UiFont::Marks) are those of the
    English text, in the same order;
  - no empty translation;
  - every T("...") / TF("...") literal in the frontend's sources that has a
    word in it is a key.

Warnings (not errors): entries in another order than LangKorean.inc, and
translations identical to the English text that contain a word.

Usage: tools/switch2-lang-check.py [language ...]   (default: every table)
Exit status 1 when there is an error.
"""

import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "src", "frontend", "switch2")
REFERENCE = "Korean"

LITERAL = r'"(?:[^"\\\n]|\\.)*"'
ENTRY = re.compile(r'^\s*\{\s*((?:' + LITERAL + r'\s*)+),\s*((?:' + LITERAL + r'\s*)+)\},\s*$')
CONVERSION = re.compile(r"%(?:%|[-+ #0']*(?:\*|\d+)?(?:\.(?:\*|\d+))?(?:hh|h|ll|l|z|j|t|L)?[diouxXeEfFgGaAcspn])")


def c_string(literals):
    """The text of adjacent C string literals (UTF-8 source)."""
    out = bytearray()
    for lit in re.findall(LITERAL, literals):
        body = lit[1:-1]
        i = 0
        while i < len(body):
            ch = body[i]
            if ch != "\\":
                out += ch.encode("utf-8")
                i += 1
                continue
            nxt = body[i + 1]
            if nxt == "x":
                m = re.match(r"[0-9A-Fa-f]+", body[i + 2:])
                out.append(int(m.group(0), 16) & 0xFF)
                i += 2 + len(m.group(0))
            elif nxt in "uU":
                n = 4 if nxt == "u" else 8
                out += chr(int(body[i + 2:i + 2 + n], 16)).encode("utf-8")
                i += 2 + n
            else:
                out += {"n": b"\n", "t": b"\t", '"': b'"', "\\": b"\\", "'": b"'"}[nxt]
                i += 2
    return out.decode("utf-8")


def read_table(language):
    path = os.path.join(SRC, "Lang%s.inc" % language)
    entries, errors = [], []
    with open(path, encoding="utf-8") as f:
        for number, line in enumerate(f, 1):
            if not line.lstrip().startswith('{"'):
                continue
            m = ENTRY.match(line)
            if not m:
                errors.append("line %d: not one {\"English\", \"translation\"}, entry" % number)
                continue
            try:
                entries.append((number, c_string(m.group(1)), c_string(m.group(2))))
            except (KeyError, ValueError, IndexError, AttributeError, UnicodeDecodeError) as e:
                errors.append("line %d: bad string (%s)" % (number, e))
    return entries, errors


def conversions(text):
    return [c for c in CONVERSION.findall(text) if c != "%%"]


def source_keys():
    """T("...") and TF("...") literals in the frontend's sources."""
    keys = {}
    call = re.compile(r'\bTF?\(\s*((?:' + LITERAL + r'\s*)+)[,)]')
    for name in sorted(os.listdir(SRC)):
        if not name.endswith((".cpp", ".h")):
            continue
        with open(os.path.join(SRC, name), encoding="utf-8") as f:
            text = f.read()
        for m in call.finditer(text):
            keys.setdefault(c_string(m.group(1)), "%s:%d" % (name, text.count("\n", 0, m.start()) + 1))
    return keys


def main():
    languages = sys.argv[1:] or sorted(
        n[4:-4] for n in os.listdir(SRC) if n.startswith("Lang") and n.endswith(".inc"))
    reference, ref_errors = read_table(REFERENCE)
    ref_keys = [k for _, k, _ in reference]
    ref_set = set(ref_keys)
    failed = bool(ref_errors)
    for e in ref_errors:
        print("%s: %s" % (REFERENCE, e))

    for key, where in source_keys().items():
        # Text without a word ("%u KB, %s") reads the same in every
        # language, as in T().
        if key not in ref_set and re.search(r"[a-z]{3}", key):
            print("%s: %s: T/TF text with no entry: %r" % (REFERENCE, where, key))
            failed = True

    for language in languages:
        entries, errors = read_table(language)
        warnings = []
        seen = {}
        for number, key, text in entries:
            if key in seen:
                errors.append("line %d: %r again (first on line %d)" % (number, key, seen[key]))
            seen[key] = number
            if key not in ref_set:
                errors.append("line %d: not a key of Lang%s.inc: %r" % (number, REFERENCE, key))
            if not text.strip():
                errors.append("line %d: empty translation of %r" % (number, key))
            if conversions(key) != conversions(text):
                errors.append("line %d: conversions %s, the English has %s: %r"
                              % (number, conversions(text), conversions(key), key))
            if re.findall(r"[][{}]", key) != re.findall(r"[][{}]", text):
                errors.append("line %d: [ ] and { } are not those of the English: %r" % (number, key))
            if language != REFERENCE and text == key and re.search(r"[a-z]{4}", key):
                warnings.append("line %d: same as the English: %r" % (number, key))
        for key in ref_keys:
            if key not in seen:
                errors.append("missing: %r" % key)
        order = [k for _, k, _ in entries if k in ref_set]
        expected = [k for k in ref_keys if k in seen]
        if order != expected:
            warnings.append("entries are not in the order of Lang%s.inc" % REFERENCE)
        status = "ok" if not errors else "%d error(s)" % len(errors)
        print("%s: %d entries, %s, %d warning(s)" % (language, len(entries), status, len(warnings)))
        for e in errors:
            print("  error: " + e)
        for w in warnings:
            print("  warning: " + w)
        failed = failed or bool(errors)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
