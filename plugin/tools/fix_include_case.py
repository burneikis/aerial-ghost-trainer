#!/usr/bin/env python3
"""Copy an include tree and add symlinks so mis-cased #include "..." paths resolve on Linux."""
import os
import re
import shutil
import sys

src, dst = sys.argv[1], sys.argv[2]
shutil.rmtree(dst, ignore_errors=True)
shutil.copytree(src, dst)

inc_re = re.compile(r'#\s*include\s*"([^"]+)"')


def resolve_ci(base, rel):
    """Resolve rel under base case-insensitively; return real path or None."""
    cur = base
    for part in rel.replace("\\", "/").split("/"):
        if part in ("", "."):
            continue
        if part == "..":
            cur = os.path.dirname(cur)
            continue
        if not os.path.isdir(cur):
            return None
        match = next((e for e in os.listdir(cur) if e.lower() == part.lower()), None)
        if match is None:
            return None
        cur = os.path.join(cur, match)
    return cur


added = 0
for _ in range(3):  # repeat in case new links enable more resolutions
    for root, _dirs, files in os.walk(dst):
        for f in files:
            if not f.endswith((".h", ".hpp", ".inl")):
                continue
            text = open(os.path.join(root, f), encoding="utf-8", errors="ignore").read()
            for rel in inc_re.findall(text):
                for base in (root, dst):
                    want = os.path.normpath(os.path.join(base, rel.replace("\\", "/")))
                    if os.path.exists(want):
                        break
                    real = resolve_ci(base, rel)
                    if real and os.path.isfile(real):
                        os.makedirs(os.path.dirname(want), exist_ok=True)
                        if not os.path.lexists(want):
                            os.symlink(os.path.relpath(real, os.path.dirname(want)), want)
                            added += 1
                        break
print(f"case links added: {added}")
