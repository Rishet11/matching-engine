#!/usr/bin/env python3
"""Splice the generated tables (results/tables.md) into README.md between
<!-- BEGIN:name --> ... <!-- END:name --> markers, so README numbers always come from results/."""
import os
import re

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
tables = open(os.path.join(ROOT, "results", "tables.md")).read()
blocks = dict(re.findall(r"<!-- BEGIN:(\S+) -->\n(.*?)\n<!-- END:\1 -->", tables, re.S))
path = os.path.join(ROOT, "README.md")
readme = open(path).read()
missing = []


def sub(m):
    name = m.group(1)
    if name not in blocks:
        missing.append(name)
        return m.group(0)
    return f"<!-- BEGIN:{name} -->\n{blocks[name]}\n<!-- END:{name} -->"


new = re.sub(r"<!-- BEGIN:(\S+) -->\n(?:.*?\n)?<!-- END:\1 -->", sub, readme, flags=re.S)
open(path, "w").write(new)
print("README updated; tables with no data:", missing or "none")
