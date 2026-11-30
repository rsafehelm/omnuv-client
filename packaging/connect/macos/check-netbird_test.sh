#!/bin/sh
set -eu
here=$(cd "$(dirname "$0")" && pwd)
scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT
mkdir -p "$scratch/bin" "$scratch/opt/homebrew/bin"
printf '#!/bin/sh\n[ "$*" = "-x netbird" ] || exit 2\nexit "$PROC_RC"\n' > "$scratch/bin/pgrep"
chmod +x "$scratch/bin/pgrep"
check() {
    rc=0
    PATH="$scratch/bin" PROC_RC="$1" ONV_ROOT="$scratch" /bin/sh "$here/check-netbird" || rc=$?
    [ "$rc" = "$2" ] || { echo "expected $2, got $rc" >&2; exit 1; }
}
check 1 0
check 0 1
check 2 1
touch "$scratch/opt/homebrew/bin/netbird"
chmod +x "$scratch/opt/homebrew/bin/netbird"
check 1 1
