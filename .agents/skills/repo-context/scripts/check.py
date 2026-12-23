#!/usr/bin/env python3
"""Check context/ for broken links, unlisted documents, and stale file paths.

Usage: python3 check.py [repo-root]. Exits 1 on errors; warnings alone exit 0.
"""

from __future__ import annotations

import os
import re
import sys
from pathlib import Path
from urllib.parse import unquote

FENCE = re.compile(r"^[ \t]*(```|~~~)[\s\S]*?^[ \t]*\1[^\n]*$", re.MULTILINE)
CODE = re.compile(r"`([^`\n]+)`")
LINK = re.compile(r"\]\(<?([^)\s>]+)>?[^)]*\)")
PART = r"[\w.@()\[\]-]+"
REPO_PATH = re.compile(rf"{PART}(?:/{PART})*(?:/|\.[A-Za-z]\w*)", re.ASCII)
NOT_A_FILE = re.compile(r"[a-z][a-z\d+.-]*:|#|/", re.IGNORECASE)


def main(argv: list[str]) -> int:
    root = Path(argv[0] if argv else ".").resolve()
    context = root / "context"
    if not context.is_dir():
        print(f"No context/ folder in {root}", file=sys.stderr)
        return 1

    errors: list[str] = []
    warnings: list[str] = []
    links: dict[Path, list[Path]] = {}

    for file in sorted(context.rglob("*.md")):
        name = file.relative_to(root).as_posix()
        # Fenced blocks hold examples, not real pointers.
        text = FENCE.sub("", file.read_text(encoding="utf-8"))
        targets = links[file] = []

        for code in CODE.findall(text):
            target = re.sub(r":\d+(-\d+)?$", "", code.removeprefix("./"))
            if "/" not in target or not REPO_PATH.fullmatch(target):
                continue
            path = Path(os.path.normpath(root / target))
            if path.exists():
                targets.append(path)
            elif target.startswith("context/"):
                errors.append(f"{name}: missing document {target}")
            else:
                warnings.append(f"{name}: path not found {target}")

        for raw in LINK.findall(CODE.sub("", text)):
            if NOT_A_FILE.match(raw):
                continue
            path = Path(os.path.normpath(file.parent / unquote(raw.split("#")[0])))
            if path.exists():
                targets.append(path)
            else:
                errors.append(f"{name}: broken link {raw}")

    overview, routes = context / "overview.md", context / "routes.md"
    if overview not in links:
        errors.append("context/overview.md is missing")
    if routes not in links and any(file != overview for file in links):
        errors.append("context/routes.md is missing")

    reached: set[Path] = set()
    queue = [overview, routes]
    while queue:
        file = queue.pop()
        if file in links and file not in reached:
            reached.add(file)
            queue.extend(links[file])
    for file in links:
        if file not in reached:
            name = file.relative_to(root).as_posix()
            errors.append(f"{name}: not reachable from context/routes.md or context/overview.md")

    for message in errors:
        print(f"error    {message}")
    for message in warnings:
        print(f"warning  {message}")
    print(f"{len(links)} documents, {len(errors)} errors, {len(warnings)} warnings")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
