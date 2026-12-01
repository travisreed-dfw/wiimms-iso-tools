#!/usr/bin/env python3
"""Fail if a tracked text file isn't valid UTF-8 or starts with a BOM.

Run from anywhere inside the repository. Binary files (containing NUL bytes)
are skipped.
"""
import subprocess
import sys

top = subprocess.run(["git", "rev-parse", "--show-toplevel"],
                     capture_output=True, text=True, check=True).stdout.strip()
files = subprocess.run(["git", "ls-files", "-z"], capture_output=True,
                       check=True, cwd=top).stdout.split(b"\0")
bad = []
for name in filter(None, files):
    path = name.decode()
    with open(f"{top}/{path}", "rb") as f:
        data = f.read()
    if b"\0" in data:
        continue
    if data.startswith(b"\xef\xbb\xbf"):
        bad.append(f"{path}: UTF-8 BOM")
        continue
    try:
        data.decode("utf-8")
    except UnicodeDecodeError as e:
        line = data[:e.start].count(b"\n") + 1
        bad.append(f"{path}:{line}: not UTF-8")

print("\n".join(bad) or "all text files are ASCII or UTF-8 without BOM")
sys.exit(1 if bad else 0)
