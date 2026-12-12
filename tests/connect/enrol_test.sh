#!/bin/sh
# `omnuv-connect enrol` against a stand-in Core on loopback (H3): a key is
# spent only after Core has named where it leads and the person said yes.
#
#   joins       usable, --yes: the network is named, then the client runs
#   declined    usable, "n" typed at a terminal: the client never runs
#   foreign     404: refused, the client never runs
#   spent       usable false: refused
#   no answer   503: refused, since could-not-ask is not a yes
#   no tty      usable, no terminal and no --yes: refused
#   not a key   a quote in the key: refused before anything is sent
#
set -u
here=$(cd "$(dirname "$0")" && pwd)
script="$here/../../packaging/connect/omnuv-connect"
work=$(mktemp -d)
trap 'kill $(cat "$work/pid" 2>/dev/null) 2>/dev/null; rm -rf "$work"' EXIT
fails=0
mkdir -p "$work/bin"
printf '#!/bin/sh\necho "$@" >> "%s/netbird.log"\n' "$work" > "$work/bin/netbird"
printf '#!/bin/sh\nexec "$@"\n' > "$work/bin/sudo"
chmod +x "$work/bin/netbird" "$work/bin/sudo"

# The bundled client (the Linux .deb, 24 September 2026): enrolment goes
# through it, the key on its standard input, and nothing else is fetched or run.
cat > "$work/client" <<SH
#!/bin/sh
echo "\$@" > "$work/client.args"
cat > "$work/client.stdin"
exit \${CLIENT_EXIT:-0}
SH
chmod +x "$work/client"
export OMNUV_CONNECT_CLIENT="$work/client"

serve() { # mode
    cat > "$work/core.py" <<'PY'
import http.server, json, sys
mode = sys.argv[1]
class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def reply(self, code, body):
        b = json.dumps(body).encode()
        self.send_response(code); self.send_header("content-type", "application/json")
        self.send_header("content-length", str(len(b))); self.end_headers(); self.wfile.write(b)
    def do_POST(self):
        asked = json.loads(self.rfile.read(int(self.headers.get("content-length", 0))))
        open(sys.argv[2], "a").write(self.path + " " + asked.get("key", "") + "\n")
        if mode == "foreign": return self.reply(404, {"error": "not found"})
        if mode == "down": return self.reply(503, {"error": "unavailable"})
        return self.reply(200, {"device": "laptop", "network": "lab-net", "project": "Render",
                                "organization": "Acme Studio", "usable": mode != "spent",
                                "expires_at": None})
s = http.server.HTTPServer(("127.0.0.1", 0), H)
print(s.server_address[1], flush=True)
s.serve_forever()
PY
    rm -f "$work/asked" "$work/netbird.log" "$work/client.args"
    python3 "$work/core.py" "$1" "$work/asked" > "$work/port" & echo $! > "$work/pid"
    for _ in 1 2 3 4 5 6 7 8 9 10; do [ -s "$work/port" ] && break; sleep 0.2; done
}
stop() { kill "$(cat "$work/pid")" 2>/dev/null; rm -f "$work/port"; }
bin="$work/bin"
host="$PATH"
printf '#!/bin/sh\ntouch "%s/contacted"\nexit 1\n' "$work" > "$bin/curl"
chmod +x "$bin/curl"
for origin in http://127.example.invalid http://127.0.0.999 'http://[::1]@example.invalid' https://user@core.invalid https://core.invalid/path; do
    PATH="$bin:$host" sh "$script" enrol k-1234 --yes --management-url https://nb.example \
        --core-url "$origin" >/dev/null 2>&1
    if [ $? -eq 0 ] || [ -f "$work/contacted" ]; then
        echo "FAIL  contacted an invalid Core"; fails=$((fails+1))
    fi
    rm -f "$work/contacted"
done
rm "$bin/curl"
run() { # key, extra args… ; stdin is /dev/null, so there is no terminal
    key=$1; shift
    PATH="$bin:$host" timeout 120 sh "$script" enrol "$key" --management-url https://nb.example \
        --core-url "http://127.0.0.1:$(cat "$work/port")" "$@" < /dev/null > "$work/out" 2>&1
}
check() { # exit, name, expected exit (0 or 1), packaged client ran (yes/no), text
    st=$1; name=$2; want=$3; ran=$4; text=$5
    got=no; [ -s "$work/client.args" ] && got=yes
    exited=1; [ $st -eq 0 ] && exited=0
    if [ "$exited" = "$want" ] && [ "$got" = "$ran" ] && grep -q "$text" "$work/out"; then echo "ok    $name"
    else echo "FAIL  $name (exit $st, client ran: $got): $(tail -3 "$work/out")"; fails=$((fails+1)); fi
}

serve usable; run k-1234 --yes; check $? "joins, having named the network" 0 yes 'organization "Acme Studio"'
grep -q "^/v1/devices/key-info k-1234$" "$work/asked" || { echo "FAIL  the key was not asked about"; fails=$((fails+1)); }
stop
# **As built, with no address passed.** Every case above passes
# --management-url and --core-url, which is not what a person does. The
# guard that says "no address was built in" was spelled with the placeholder,
# build.sh's `fill` rewrote it with the built address, and every package then
# refused to enrol (found on the Linux rig, 24 September 2026). So the script
# is rendered by build.sh's own `fill`, extracted rather than copied, and
# enrolled with nothing but the key.
serve usable
eval "$(sed -n '/^fill() {/,/^}/p' "$here/../../packaging/connect/build.sh")"
MANAGEMENT_URL=https://nb.example CORE_URL="http://127.0.0.1:$(cat "$work/port")" VERSION=0.0.0-test \
    fill "$script" > "$work/built-omnuv-connect"
PATH="$bin:$PATH" timeout 120 sh "$work/built-omnuv-connect" enrol k-1234 --yes < /dev/null > "$work/out" 2>&1
check $? "as built, with no address passed" 0 yes 'organization "Acme Studio"'
stop

serve usable
if command -v script >/dev/null 2>&1; then
    printf 'n\n' | PATH="$work/bin:$PATH" timeout 30 script -qec "sh '$script' enrol k-1234 --management-url https://nb.example --core-url http://127.0.0.1:$(cat "$work/port")" /dev/null > "$work/out" 2>&1
    check $? "declined at the terminal" 1 no "the key was not used"
else echo "skip  declined at the terminal (no script(1))"; fi
run k-1234; check $? "no terminal and no --yes" 1 no "run again with --yes"
stop

serve foreign; run k-1234 --yes; check $? "a key this Core did not issue" 1 no "did not issue that key"; stop
serve spent;   run k-1234 --yes; check $? "a spent key" 1 no "already been used"; stop
serve down;    run k-1234 --yes; check $? "Core not answering" 1 no "could not ask"; stop

serve usable; run 'k"}x' --yes; check $? "not a key" 1 no "does not look like a key"
[ -s "$work/asked" ] && { echo "FAIL  a malformed key was sent"; fails=$((fails+1)); }
stop

# A standalone copy on a device with its own peer refuses before looking up
# the key or invoking any service command. The sentinel records any invocation.
serve usable
for verb in enrol status leave disconnect; do
    if [ "$verb" = enrol ]; then
        OMNUV_CONNECT_CLIENT="$work/missing" run k-1234 --yes
    else
        PATH="$bin:$host" OMNUV_CONNECT_CLIENT="$work/missing" sh "$script" "$verb" > "$work/out" 2>&1
    fi
    st=$?
    if [ "$st" -eq 0 ] || [ -s "$work/netbird.log" ] || [ -s "$work/asked" ] || ! grep -q 'full Omnuv Connect package' "$work/out"; then
        echo "FAIL  unbundled $verb (exit $st)"
        fails=$((fails+1))
    fi
done
stop

serve usable
rm -f "$work/netbird.log" "$work/client.args" "$work/client.stdin"
OMNUV_CONNECT_CLIENT="$work/client" run k-1234 --yes; st=$?
if [ $st -eq 0 ] && grep -Fqx "enrol --key-stdin --management-url https://nb.example --core-url http://127.0.0.1:$(cat "$work/port")" "$work/client.args" \
    && grep -qx "k-1234" "$work/client.stdin" && ! grep -q k-1234 "$work/client.args" && [ ! -s "$work/netbird.log" ]; then
    echo "ok    the bundled client joins, the key on its stdin, netbird untouched"
else echo "FAIL  the bundled client (exit $st): args=$(cat "$work/client.args" 2>/dev/null) netbird=$(cat "$work/netbird.log" 2>/dev/null) $(tail -2 "$work/out")"; fails=$((fails+1)); fi
CLIENT_EXIT=1 OMNUV_CONNECT_CLIENT="$work/client" run k-1234 --yes; check $? "the bundled client refusing is reported" 1 yes "did not join"
stop

[ $fails -eq 0 ] && echo "all cases hold" || echo "$fails case(s) failed"
exit $fails
