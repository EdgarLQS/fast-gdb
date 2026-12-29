"""Read-only checks for the fast-gdb release version across active entry points."""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[2]


def check(root):
    version = (root / "VERSION").read_text(encoding="utf-8").strip()
    if not re.fullmatch(r"(?:0|[1-9]\d*)(?:\.(?:0|[1-9]\d*)){2}", version):
        return ["VERSION must contain X.Y.Z"]
    v = re.escape(version)
    tag = "v" + version
    notes = f"docs/governance/releases/{tag}.md"
    errors = []

    def require(path, pattern):
        file = root / path
        if not file.is_file():
            errors.append(f"{path}: missing")
        elif not re.search(pattern, file.read_text(encoding="utf-8"), re.MULTILINE):
            errors.append(f"{path}: expected {tag} in {pattern}")

    require("CMakeLists.txt", rf"^project\(fast_gdb VERSION {v} LANGUAGES CXX\)")
    workflow = ".github/workflows/release.yml"
    for key, value in (("RELEASE_VERSION", version), ("RELEASE_TAG", tag)):
        require(workflow, rf"^[ ]*{key}:[ ]*{re.escape(value)}[ ]*$")
    require(workflow, rf"^ +name: publish-v{v} *$")
    require(workflow, rf"^ +--notes-file {re.escape(notes)}(?:\s|$)")
    require("CHANGELOG.md", rf"^## \[{v}\] - \d{{4}}-\d{{2}}-\d{{2}}$")
    require(notes, rf"^# fast-gdb v{v}(?:\s|$)")
    require("docs/governance/releases/README.md", rf"\[v{v}\]\(v{v}\.md\)")
    for file in ("README.md", "README.en.md", "CHANGELOG.md"):
        require(file, rf"\({re.escape(notes)}\)")
    consumers = ["tests/package_consumer/CMakeLists.txt", notes,
                 "docs/tutorial/03_构建与安装.md"]
    consumers.extend(f"examples/{example}/CMakeLists.txt" for example in
                     ("adaptive_reader", "reader_lab", "unified_reader"))
    for file in consumers:
        require(file, rf"^find_package\(fast_gdb {v} CONFIG REQUIRED\)")
    for file in ("README.md", "README.en.md"):
        require(file, rf"\(https://github.com/EdgarLQS/fast-gdb/releases/tag/v{v}\)")
    return errors


if __name__ == "__main__":
    try:
        issues = check(ROOT)
    except OSError as exc:
        sys.exit(str(exc))
    for issue in issues:
        print(issue, file=sys.stderr)
    if not issues:
        print("Release version checks passed")
    sys.exit(bool(issues))
