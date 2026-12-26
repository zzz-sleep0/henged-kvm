# SPDX-License-Identifier: GPL-2.0
"""Termux Kbuild helper for using the matching DDK's pregenerated lex/yacc output."""
from pathlib import Path
import shutil
import sys

base = Path(sys.argv[1])
args = sys.argv[2:]
if not args or not args[0].startswith("-o"):
    raise SystemExit(f"unrecognized generator arguments {args}")
out = Path(args[1] if args[0] == "-o" else args[0][2:])
if not out.is_relative_to("scripts") or ".." in out.parts or not out.name.endswith((".lex.c", ".tab.c")):
    raise SystemExit(f"unrecognized generated source {out}")
shutil.copyfile(base / out, out)
if out.name.endswith(".tab.c"):
    shutil.copyfile(base / out.with_suffix(".h"), out.with_suffix(".h"))
