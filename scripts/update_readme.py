#!/usr/bin/env python3
"""Splice the generated tables (results/tables.md) into README.md and docs/*.md between
<!-- BEGIN:name --> ... <!-- END:name --> markers, so every number in them comes from results/."""
import glob
import os
import re

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
tables = open(os.path.join(ROOT, "results", "tables.md")).read()
blocks = dict(re.findall(r"<!-- BEGIN:(\S+) -->\n(.*?)\n<!-- END:\1 -->", tables, re.S))
paths = [os.path.join(ROOT, "README.md")] + sorted(glob.glob(os.path.join(ROOT, "docs", "*.md")))
missing = []

for path in paths:
    rel = os.path.relpath(path, ROOT)

    def sub(m):
        name = m.group(1)
        if name not in blocks:
            missing.append(f"{rel}:{name}")
            return m.group(0)
        return f"<!-- BEGIN:{name} -->\n{blocks[name]}\n<!-- END:{name} -->"

    text = open(path).read()
    new, n = re.subn(r"<!-- BEGIN:(\S+) -->\n(?:.*?\n)?<!-- END:\1 -->", sub, text, flags=re.S)
    if new != text:
        open(path, "w").write(new)
    print(f"{rel}: {n} marked tables")
print("README and docs updated; tables with no data:", missing or "none")
