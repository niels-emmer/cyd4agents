#!/usr/bin/env python3
"""Minimal docs integrity check: local Markdown links and heading anchors, plus the decision index.

No third-party packages. It resolves relative links against the file they appear in, computes
GitHub-style heading slugs, and fails on a missing file, a missing anchor, or a decision file that
is not listed in docs/DECISIONS.md.
"""
from __future__ import annotations

import os
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

SKIP_DIRS = {".git", "node_modules", "build", "managed_components", "__pycache__"}
LINK_RE = re.compile(r"\]\(([^)]+)\)")
FENCE_RE = re.compile(r"```.*?```", re.DOTALL)
HEADING_RE = re.compile(r"^(#{1,6})\s+(.*?)\s*#*\s*$", re.MULTILINE)
INLINE_CODE_RE = re.compile(r"`([^`]*)`")


def slugify(text: str) -> str:
    text = INLINE_CODE_RE.sub(r"\1", text).strip().lower()
    # Keep letters/digits/spaces/hyphens/underscores; drop the rest (GitHub slugger behaviour).
    text = "".join(c for c in text if c.isalnum() or c in " -_")
    text = text.replace(" ", "-")
    return text


def anchors_for(path: Path) -> set[str]:
    try:
        text = path.read_text(encoding="utf-8")
    except OSError:
        return set()
    text = FENCE_RE.sub("", text)
    seen: dict[str, int] = {}
    anchors: set[str] = set()
    for _, heading in HEADING_RE.findall(text):
        base = slugify(heading)
        if base in seen:
            seen[base] += 1
            anchors.add(f"{base}-{seen[base]}")
        else:
            seen[base] = 0
            anchors.add(base)
    return anchors


def markdown_files() -> list[Path]:
    files: list[Path] = []
    for dirpath, dirnames, filenames in os.walk(ROOT):
        dirnames[:] = [d for d in dirnames if d not in SKIP_DIRS]
        for name in filenames:
            if name.endswith(".md"):
                files.append(Path(dirpath) / name)
    return sorted(files)


def main() -> int:
    errors: list[str] = []
    files = markdown_files()
    anchor_cache: dict[Path, set[str]] = {}

    for path in files:
        text = path.read_text(encoding="utf-8")
        text = FENCE_RE.sub("", text)
        for raw in LINK_RE.findall(text):
            target = raw.strip().split()[0] if raw.strip() else ""
            if not target:
                continue
            if target.startswith(("http://", "https://", "mailto:", "tel:", "://")):
                continue
            if "<" in target or ">" in target:
                continue  # placeholder such as (http://<ip>/health)
            if target.startswith("#"):
                link_path, anchor = path, target[1:]
            else:
                if "#" in target:
                    link_path_part, anchor = target.split("#", 1)
                else:
                    link_path_part, anchor = target, ""
                resolved = (path.parent / link_path_part).resolve()
                link_path = resolved
                if not resolved.exists():
                    errors.append(f"{path.relative_to(ROOT)}: missing link target {link_path_part}")
                    continue
                if resolved.is_dir():
                    continue
            if anchor and link_path.suffix == ".md" and link_path.exists():
                anchors = anchor_cache.setdefault(link_path, anchors_for(link_path))
                if anchor not in anchors:
                    errors.append(
                        f"{path.relative_to(ROOT)}: missing anchor #{anchor} in "
                        f"{link_path.relative_to(ROOT)}"
                    )

    # Every decision file must be listed in the decision index.
    decisions_dir = ROOT / "docs" / "decisions"
    index = ROOT / "docs" / "DECISIONS.md"
    if decisions_dir.is_dir() and index.exists():
        index_text = index.read_text(encoding="utf-8")
        for decision in sorted(decisions_dir.glob("D*.md")):
            if decision.name not in index_text:
                errors.append(f"docs/DECISIONS.md: decision not indexed: {decision.name}")

    if errors:
        for error in errors:
            print(f"DOCS: {error}", file=sys.stderr)
        print(f"DOCS CHECK FAILED ({len(errors)} problems)", file=sys.stderr)
        return 1
    print(f"docs check: clean ({len(files)} markdown files)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
