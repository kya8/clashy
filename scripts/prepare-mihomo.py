"""Stage Clashy TUN patches without changing the submodule or Go cache."""

import json
import os
import shutil
import subprocess
import sys
from pathlib import Path

project = Path(__file__).resolve().parents[1]
stage = Path(sys.argv[1]).resolve()
module = "github.com/metacubex/sing-tun"
target = os.environ["GOOS"]
if target == "windows":
    here = project / "windows/tun"
    extra = ("pipe_windows.go", "rings_windows.go", "shared_windows.go")
    marker = "openSharedTun"
    capability = '"clashy-tun": 2'
elif target == "linux":
    here = project / "linux/packaging"
    extra = ()
    marker = "configureInherited"
    capability = '"clashy-tun-gso": true'
else:
    sys.exit(f"No TUN patch for {target}")

source = subprocess.check_output(
    ["go", "list", "-mod=readonly", "-f", "{{.Dir}}", module], text=True
).strip()
tun = stage / "sing-tun"
for path in Path(source).rglob("*"):
    if path.is_file():
        dest = tun / path.relative_to(source)
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(path, dest)
subprocess.run(
    ["git", "apply", "--no-index", "-"],
    cwd=tun,
    check=True,
    input=(here / "sing-tun.patch").read_text(encoding="utf-8").encode("utf-8"),
)
if marker not in (tun / f"tun_{target}.go").read_text(encoding="utf-8"):
    sys.exit(f"Could not apply the {target} TUN patch")
for name in extra:
    shutil.copyfile(here / name, tun / name)
for name in ("go.mod", "go.sum"):
    shutil.copyfile(name, stage / name)
# Go embeds the replacement path in both binaries even with -trimpath.
relative = Path(os.path.relpath(tun)).as_posix()
subprocess.run(
    ["go", "mod", "edit", f"-replace={module}={relative}", str(stage / "go.mod")],
    check=True,
)

# A patched core identifies the packet protocol independently of its release.
original = Path("hub/route/server.go").resolve()
server = original.read_text(encoding="utf-8")
needle = 'render.M{"meta": C.Meta, "version": C.Version}'
if server.count(needle) != 1:
    sys.exit("Review the TUN capability patch for this core")
replacement = stage / original.name
replacement.write_text(
    server.replace(needle, needle[:-1] + ", " + capability + "}"), encoding="utf-8"
)
(stage / "overlay.json").write_text(
    json.dumps({"Replace": {str(original): str(replacement)}}), encoding="utf-8"
)
