"""Collect notices for the packages selected by the Mihomo build."""

import re
import subprocess
import sys
from collections import defaultdict
from pathlib import Path


def go(*args):
    return subprocess.check_output(["go", *args], text=True).splitlines()


def package_dirs():
    go_root, go_version = go("env", "GOROOT", "GOVERSION")
    # Read licenses from the replacement, keeping local build paths private.
    template = (
        "{{.Dir}}\t{{with .Module}}{{.Dir}}\t{{.Path}} {{.Version}}"
        "{{with .Replace}}{{if .Version}} => {{.Path}} {{.Version}}"
        "{{else}} (local patch){{end}}{{end}}{{end}}"
    )
    modules = defaultdict(set)
    flags = sys.argv[1:]
    targets = ["."]
    if "--" in flags:
        split = flags.index("--")
        flags, targets = flags[:split], flags[split + 1:]
        template = '{{if .DepOnly}}' + template + '{{end}}'
    for line in go("list", "-deps", *flags, "-f", template, *targets):
        if not line:
            continue
        package, module = line.split("\t", 1)
        if module:
            root, label = module.split("\t")
        else:
            root, label = go_root, f"Go {go_version.removeprefix('go')}"
        root = Path(root)
        relative = Path(package).relative_to(root)
        # Some packages have their own license below the module root.
        modules[label.strip(), root].update(root / d for d in (relative, *relative.parents))
    return modules


notice = re.compile(
    r"(licen[cs]e|unlicense|copying|copyright|notice|authors|patents)([._-].*)?", re.I
)
for (label, root), dirs in sorted(package_dirs().items()):
    if root == Path.cwd():
        dirs.discard(root)  # Mihomo's own LICENSE is shipped separately.
    files = {
        path.relative_to(root): path
        for directory in dirs
        for path in directory.iterdir()
        if notice.fullmatch(path.name) and path.suffix != ".go" and path.is_file()
    }
    # Homebrew puts Go's license one level above GOROOT (libexec).
    if label.startswith("Go ") and not (root / "LICENSE").is_file():
        if root.name != "libexec":
            sys.exit(f"Missing Go license in {root}")
        files[Path("LICENSE")] = root.parent / "LICENSE"
    if root != Path.cwd() and not any(
        re.match(r"(licen[cs]e|unlicense|copying)", path.name, re.I) for path in files
    ):
        sys.exit(f"Missing license for {label}")
    for name, path in sorted(files.items()):
        print(f"===== {label} / {name} =====\n")
        print(path.read_text(encoding="utf-8").rstrip(), end="\n\n")
