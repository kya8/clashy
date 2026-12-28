import pathlib
import re
import subprocess
import sys

root = pathlib.Path(sys.argv[1])
executable = root / "bin/clashy"
libraries = set(pathlib.Path(sys.argv[2]).read_text().splitlines())
# On merged-/usr systems lddtree can return /lib for a file owned under /usr/lib.
libraries.update("/usr" + path for path in list(libraries) if path.startswith("/lib/"))
libraries.update(str(pathlib.Path(path).resolve()) for path in list(libraries))
target = subprocess.check_output(["uname", "-m"], text=True).strip()
glibc = re.compile(r"(?:ld-linux-.*|lib(?:c|m|dl|pthread|resolv|rt))\.so\.\d+$")
version = (0,)
helper = root / "bin/clashy-tun"
for binary in [executable, helper, root / "core/mihomo", *(root / "lib").rglob("*.so*")]:
    info = subprocess.check_output(["readelf", "-hVd", binary], text=True)
    machine = "AArch64" if target == "aarch64" else "X86-64"
    if machine not in info:
        sys.exit(f"Wrong architecture: {binary}")
    for symbol in re.findall(r"\bGLIBC_(\d+(?:\.\d+)+)", info):
        version = max(version, tuple(map(int, symbol.split("."))))
        if version > (2, 35):
            sys.exit(f"{binary} requires GLIBC_{symbol}")
    for soname in re.findall(r"\(NEEDED\).*?\[(.*?)\]", info):
        if binary == helper:
            sys.exit(f"Privileged helper must be standalone, found dependency {soname}")
        if not glibc.fullmatch(soname) and not (root / "lib" / soname).is_file():
            sys.exit(f"{binary} needs {soname}")
print(f"{target} maximum required glibc {'.'.join(map(str,version))}")
for line in subprocess.check_output(["ldd", executable], text=True).splitlines():
    name, arrow, location = line.partition(" => ")
    if not arrow or glibc.fullmatch(name.strip()):
        continue
    library = pathlib.Path(location.rsplit(" (", 1)[0]).resolve()
    if library.parent != (root / "lib").resolve():
        sys.exit(f"Non-bundled dependency: {line}")

packages = {"ca-certificates", "shared-mime-info", "adwaita-icon-theme", "hicolor-icon-theme",
            "gsettings-desktop-schemas", "nlohmann-json3-dev"}
for path in pathlib.Path("/var/lib/dpkg/info").glob("*.list"):
    if set(path.read_text().splitlines()).intersection(libraries):
        packages.add(path.name.split(".list")[0].split(":")[0])
for package in packages:
    notice = pathlib.Path("/usr/share/doc") / package / "copyright"
    if notice.exists():
        (root / "share/licenses" / package).write_bytes(notice.read_bytes())
