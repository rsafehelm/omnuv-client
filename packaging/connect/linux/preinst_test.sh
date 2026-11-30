#!/bin/sh
# The preinst's three answers, with a stub dpkg-query and a scratch root.
# Run: sh packaging/connect/linux/preinst_test.sh (exit 0 = all pass).
set -u
here=$(cd "$(dirname "$0")" && pwd)
scratch=$(mktemp -d); trap 'rm -rf "$scratch"' EXIT
mkdir -p "$scratch/bin" "$scratch/root/etc/apt/sources.list.d"
ln -s "$(command -v grep)" "$scratch/bin/grep"
printf '#!/bin/sh\n[ "$*" = "-x netbird" ] || exit 2\nexit "${PROC_RC:-1}"\n' > "$scratch/bin/pgrep"
chmod +x "$scratch/bin/pgrep"
stub() { printf '#!/bin/sh\n%s\n' "$1" > "$scratch/bin/dpkg-query"; chmod +x "$scratch/bin/dpkg-query"; }
run() { PATH="$scratch/bin" ONV_ROOT="$scratch/root" /bin/sh "$here/preinst" install 2>"$scratch/err"; }
fail=0
check() { if [ "$1" = "$2" ]; then echo "ok    $3"; else echo "FAIL  $3 (exit $2, wanted $1)"; fail=1; fi; }
said() { if grep -q "$1" "$scratch/err"; then echo "ok    $2"; else echo "FAIL  $2: $(cat "$scratch/err")"; fail=1; fi; }

stub 'exit 1'                                  # netbird not installed at all
run; check 0 $? "no netbird: installs"

stub 'printf "install ok installed"'           # a person's own netbird
run; check 1 $? "their own netbird: refused"
said "without NetBird" "existing installation is left alone"

stub 'printf "hold ok installed"'              # an Omnuv image: held, and ours
touch "$scratch/root/etc/apt/sources.list.d/onv-netbird.list"
run; check 1 $? "an Omnuv machine: refused"
said "a machine you rent from Omnuv" "an Omnuv machine: told Connect is for their own devices"

stub 'printf "deinstall ok config-files"'      # removed, config left: not installed
run; check 0 $? "netbird removed but configured: installs"
printf '#!/bin/sh\n: > "%s/invoked"\n' "$scratch" > "$scratch/bin/netbird"
chmod +x "$scratch/bin/netbird"
run; check 1 $? "manual binary: refuses"
[ ! -e "$scratch/invoked" ] || fail=1
rm "$scratch/bin/netbird"
mkdir -p "$scratch/root/usr/local/bin"
cp "$scratch/bin/dpkg-query" "$scratch/root/usr/local/bin/netbird"
run; check 1 $? "manual binary outside installer PATH: refuses"
rm "$scratch/root/usr/local/bin/netbird"
PROC_RC=0 run; check 1 $? "running outside PATH: refuses"
PROC_RC=2 run; check 1 $? "failed process lookup: refuses"
exit $fail
