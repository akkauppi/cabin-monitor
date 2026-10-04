#!/bin/sh
# Run in a normal owner terminal if the coding session mounts .git read-only.
# Creates a local commit only. Never adds a remote, pushes, or publishes.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$root"
if ! git rev-parse --show-toplevel >/dev/null 2>&1; then
    git init -b main
fi
if [ "$(git rev-parse --show-toplevel)" != "$root" ]; then
    echo 'Refusing to stage a parent repository. Initialize Git in this project first.' >&2
    exit 1
fi
if git rev-parse --verify HEAD >/dev/null 2>&1; then
    echo 'Repository already has a commit. Review git status and commit subsequent changes explicitly.' >&2
    exit 1
fi
if ! git var GIT_AUTHOR_IDENT >/dev/null 2>&1 || ! git var GIT_COMMITTER_IDENT >/dev/null 2>&1; then
    echo 'Set your Git user.name and user.email in this repository, then rerun. No identity was invented.' >&2
    exit 1
fi
git add --all -- .
python3 - <<'PY'
import subprocess
names = subprocess.check_output(['git', 'diff', '--cached', '--name-only', '-z']).decode().split('\0')
for name in filter(None, names):
    parts = name.split('/')
    base = parts[-1]
    private = any(p in {'.local', '.aws', '.codex', '.agents', 'node_modules', 'build'} for p in parts)
    private |= (base == '.env' or base.startswith('.env.')) and base != '.env.example'
    private |= base.startswith('.dev.vars') and base != '.dev.vars.example'
    private |= base.endswith(('.bin', '.elf', '.map', '.zip', '.pem', '.key'))
    if private:
        raise SystemExit('Refusing initial commit with generated/private paths staged. Review git status and unstage them.')
PY
git diff --cached --stat
git commit -m "Implement Cabin Monitor firmware and private dashboard"
git status --short
