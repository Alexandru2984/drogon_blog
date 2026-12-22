#!/usr/bin/env python3
"""Fails when a controller route is missing from openapi/blog.openapi.yaml.

Spectral checks that the description is valid; this checks that it is
complete. No dependencies: the paths section has a fixed indentation.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
VERBS = {"Get", "Post", "Put", "Patch", "Delete"}


def shape(path):
    return re.sub(r"\{[^}]*\}", "{}", path)


documented, path = set(), None
for line in (ROOT / "openapi/blog.openapi.yaml").read_text().splitlines():
    if m := re.match(r"  (/\S*):$", line):
        path = shape(m[1])
    elif path and (m := re.match(r"    (get|post|put|patch|delete):$", line)):
        documented.add((m[1], path))

routes = set()
for header in sorted((ROOT / "controllers").glob("*.h")):
    for route, verbs in re.findall(
            r'ADD_METHOD_TO\([^,]+,\s*"([^"]+)",\s*([^)]*)\)', header.read_text()):
        for verb in re.findall(r"\w+", verbs):
            if verb in VERBS:
                routes.add((verb.lower(), shape(route)))

if not routes or not documented:
    sys.exit("found no routes or no documented paths; the patterns need updating")
missing = sorted(routes - documented, key=lambda r: r[1])
for verb, route in missing:
    print(f"not documented: {verb.upper()} {route}")
print(f"{len(routes) - len(missing)} of {len(routes)} controller routes documented")
sys.exit(bool(missing))
