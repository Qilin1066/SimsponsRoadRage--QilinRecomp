"""Parse POSIX scripts with sh -n and bash -n, and Bash scripts with bash -n.

POSIX scripts run as /bin/sh (dash, or bash in POSIX mode) when started
directly, and as bash when a player types `bash tools/build-roadrage.sh`:
bash reads a quote inside ${...} as opening one even within double quotes,
which once broke build-roadrage.sh under bash only. Skipped (exit 77) where
neither shell runs (a Windows machine without Git's bash).
"""
import pathlib
import shutil
import subprocess
import sys

root = pathlib.Path(__file__).resolve().parents[2]
scripts = sorted(p for p in root.glob("tools/**/*.sh") if p.is_file())
shells = {}
for shell in ("sh", "bash"):
    path = shutil.which(shell)
    # (Windows' System32\bash.exe is WSL's launcher, which fails without WSL.)
    if path and subprocess.run([path, "-c", "true"], capture_output=True, timeout=30).returncode == 0:
        shells[shell] = path
if not shells or not scripts:
    print("no POSIX shell to parse the scripts with: skipped")
    sys.exit(77)
failed = []
checks = 0
for script in scripts:
    with script.open("rb") as source:
        shebang = source.readline().rstrip()
    interpreter = shebang[2:].split() if shebang.startswith(b"#!") else []
    bash_only = bool(interpreter and (interpreter[0].endswith(b"/bash") or b"bash" in interpreter))
    for name, shell in shells.items():
        if bash_only and name == "sh":
            continue
        checks += 1
        result = subprocess.run([shell, "-n", script.as_posix()], capture_output=True, text=True, timeout=30)
        if result.returncode != 0:
            failed.append(f"{script.relative_to(root)} ({pathlib.Path(shell).name}): {result.stderr.strip()}")
if not checks:
    print("no compatible shell to parse the scripts with: skipped")
    sys.exit(77)
for line in failed:
    print(line)
print(f"{checks} shell syntax checks: {'failed' if failed else 'passed'}")
sys.exit(1 if failed else 0)
