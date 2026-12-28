"""Stage the Windows Go build without changing the submodule or Go cache."""

import json
import os
import shutil
import subprocess
import sys
from pathlib import Path

here = Path(__file__).resolve().parent
stage = Path(sys.argv[1]).resolve()
module = "github.com/metacubex/sing-tun"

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
if "openSharedTun" not in (tun / "tun_windows.go").read_text(encoding="utf-8"):
    sys.exit("Could not apply the Windows TUN patch")
for name in ("pipe_windows.go", "rings_windows.go", "shared_windows.go"):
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
    sys.exit("Review the Windows TUN capability patch for this core")
replacement = stage / original.name
replacement.write_text(
    server.replace(needle, needle[:-1] + ', "clashy-tun": 2}'), encoding="utf-8"
)
(stage / "overlay.json").write_text(
    json.dumps({"Replace": {str(original): str(replacement)}}), encoding="utf-8"
)
