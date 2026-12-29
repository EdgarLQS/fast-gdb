"""Check local Markdown targets and release navigation. No network or writes."""
import argparse
from pathlib import Path
import re
import subprocess
import sys
from urllib.parse import unquote, urlsplit

ROOT = Path(__file__).resolve().parents[2]
RELEASES = "docs/governance/releases/"
HISTORY = ("docs/archive/", "docs/plan/evidence/", "docs/superpowers/")
LINK = re.compile(r'\]\(\s*(?:<([^>]+)>|([^\s)]+))|^\s*\[[^\]]+\]:\s*<?([^\s>]+)')


def contents(text):
    fence = None
    for number, line in enumerate(text.splitlines(), 1):
        marker = re.match(r"^\s*(`{3,}|~{3,})", line)
        if marker:
            token = marker.group(1)
            if not fence:
                fence = token
            elif token.startswith(fence):
                fence = None
        elif not fence:
            yield number, re.sub(r"`[^`]*`", "", line)


def check(root, strict=False):
    raw = subprocess.check_output(
        ["git", "ls-files", "-z", "--cached", "--others", "--exclude-standard"], cwd=root)
    paths = set(raw.decode().strip("\0").split("\0"))
    paths.update(str(parent) for name in list(paths) for parent in Path(name).parents)
    docs = sorted(p for p in paths if p.endswith(".md") and not p.startswith("dist-"))
    errors, warnings = [], []
    index = RELEASES + "README.md"
    required = {index, "docs/README.md", "CHANGELOG.md", "CONTRIBUTING.md",
                "README.md", "README.en.md", "docs/quality/README.md"}
    required.update(RELEASES + name + ".md" for name in
                    ("checklist", "release-guide", "troubleshooting", "version-policy",
                     "release-template", "retrospective-v1.0.1"))
    required.update(p for p in docs if re.fullmatch(RELEASES + r"v\d+\.\d+\.\d+\.md", p))
    linked = set()
    count = 0
    for name in docs:
        src = root / name
        if not src.is_file():
            errors.append(f"missing: {name}")
            continue
        for line, body in contents(src.read_text(encoding="utf-8")):
            for match in LINK.finditer(body):
                url = next(x for x in match.groups() if x)
                parsed = urlsplit(url)
                if parsed.scheme or parsed.netloc or not parsed.path:
                    continue
                count += 1
                path = unquote(parsed.path)
                dst = ((root if path.startswith("/") else src.parent) / path.lstrip("/")).resolve()
                try:
                    target = dst.relative_to(root).as_posix()
                except ValueError:
                    target = None
                if name == index:
                    linked.add(target)
                if target not in paths or not dst.exists():
                    issues = warnings if name.startswith(HISTORY) and not strict else errors
                    issues.append(f"{name}:{line} -> {url}")
    for name in sorted(required):
        if name not in paths:
            errors.append(f"missing: {name}")
        elif name.startswith(RELEASES) and name != index and name not in linked:
            errors.append(f"{index} does not link to {name}")
    print(f"{len(docs)} documents, {count} local links, {len(warnings)} archival warnings")
    for issue in warnings:
        print("archive:", issue)
    return errors


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--strict", action="store_true", help="fail on archival links too")
    issues = check(ROOT, parser.parse_args().strict)
    for issue in issues:
        print(issue, file=sys.stderr)
    sys.exit(bool(issues))
