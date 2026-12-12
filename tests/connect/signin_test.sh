#!/bin/sh
# `omnuv-connect sign-in` against a stand-in Core on loopback (H20, H23).
#
#   passing   the first poll gets a 503 and the second the token: signed in
#   refused   Core answers 400 with its reason: it ends, in Core's words
set -u
here=$(cd "$(dirname "$0")" && pwd)
script="$here/../../packaging/connect/omnuv-connect"
work=$(mktemp -d)
trap 'kill $(cat "$work/pid" 2>/dev/null) 2>/dev/null; rm -rf "$work"' EXIT
fails=0

# Test the TLS offer independently of the curl backend on this machine.
mkdir "$work/bin"
cat > "$work/bin/curl" <<'SH'
#!/bin/sh
case "$*" in
    '-q --version') echo "curl 8.18 libcurl/8.18 $BACKEND" ;;
    '-q --help all') echo '--curves --sigalgs --tls13-ciphers' ;;
    *) echo "$*" >> "$CALLS"; exit 60 ;;
esac
SH
chmod +x "$work/bin/curl"
for backend in OpenSSL/3.5.5 LibreSSL/3.9.2; do
    rm -f "$work/calls"
    CALLS="$work/calls" HOME="$work" PATH="$work/bin:$PATH" BACKEND="$backend" \
        sh "$script" sign-in https://core.invalid > "$work/out" 2>&1
    if [ "$(wc -l < "$work/calls")" -ne 1 ]; then
        echo "FAIL  verification failure retried"; fails=$((fails+1))
    fi
    if [ "$backend" = OpenSSL/3.5.5 ]; then
        grep -Fq -- '--curves *X25519MLKEM768:MLKEM1024:MLKEM768:*X25519:' "$work/calls" &&
        grep -q -- '--sigalgs mldsa65:' "$work/calls" &&
        grep -q -- '--tls13-ciphers TLS_AES_256_GCM_SHA384:TLS_CHACHA20_POLY1305_SHA256 ' "$work/calls" &&
        ! grep -Eq 'AES_128' "$work/calls" ||
            { echo "FAIL  wrong Core TLS offer"; fails=$((fails+1)); }
    elif grep -q -- '--curves' "$work/calls"; then
        echo "FAIL  unsupported ML-KEM flags"; fails=$((fails+1))
    fi
done

serve() { # mode
    cat > "$work/core.py" <<'PY'
import http.server, json, sys
mode, polls = sys.argv[1], [0]
class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def reply(self, code, body):
        b = json.dumps(body).encode()
        self.send_response(code); self.send_header("content-type", "application/json")
        self.send_header("content-length", str(len(b))); self.end_headers(); self.wfile.write(b)
    def do_POST(self):
        request = json.loads(self.rfile.read(int(self.headers.get("content-length", 0))))
        if self.path == "/v1/auth/device":
            return self.reply(200, {"device_code": "poll-fixture", "user_code": "ABCD-1234",
                                    "verification_uri": "http://127.0.0.1/connect", "interval": 1, "expires_in": 2 if mode == "pending" else 30})
        assert request == {"device_code": "poll-fixture"}
        if mode == "pending": return self.reply(202, {})
        polls[0] += 1
        if mode == "refused":
            return self.reply(400, {"error": "that code has already been used"})
        if polls[0] == 1:
            return self.reply(503, {"error": "unavailable"})
        return self.reply(200, {"token": "omnuv_pat_fixture"})
s = http.server.HTTPServer(("127.0.0.1", 0), H)
print(s.server_address[1], flush=True)
s.serve_forever()
PY
    python3 "$work/core.py" "$1" > "$work/port" & echo $! > "$work/pid"
    for _ in 1 2 3 4 5 6 7 8 9 10; do [ -s "$work/port" ] && break; sleep 0.2; done
}
stop() { kill "$(cat "$work/pid")" 2>/dev/null; rm -f "$work/port"; }

cat > "$work/bin/curl" <<'SH'
#!/bin/sh
case "$*" in *poll-fixture*) touch "$LEAKED" ;; esac
exec "$CURL" "$@"
SH
serve pending
LEAKED="$work/leaked" CURL="$(command -v curl)" HOME="$work/home3" PATH="$work/bin:$PATH" \
    timeout 6 sh "$script" sign-in "http://127.0.0.1:$(cat "$work/port")" > "$work/out" 2>&1; st=$?
if [ $st -eq 1 ] && grep -q expired "$work/out" && [ ! -e "$work/leaked" ]; then
    echo "ok    pending expires and the device code stays off argv"
else echo "FAIL  pending sign-in or device code on argv (exit $st)"; fails=$((fails+1)); fi
stop

serve passing
origin="http://127.0.0.1:$(cat "$work/port")"
slot="$work/home/.config/omnuv/tokens/$(printf '%s' "$origin" | sha256sum | cut -c1-16)"
mkdir -p "${slot%/*}"
echo unrelated > "$work/other"
ln -s "$work/other" "$slot"
HOME="$work/home" timeout 30 sh "$script" sign-in "http://127.0.0.1:$(cat "$work/port")" > "$work/out" 2>&1; st=$?
if [ $st -eq 0 ] && grep -q "still waiting" "$work/out" && grep -q "Signed in" "$work/out"; then echo "ok    a 503 in passing, then signed in"
else echo "FAIL  a 503 in passing ended the sign-in (exit $st): $(tail -2 "$work/out")"; fails=$((fails+1)); fi
if [ -L "$slot" ] || ! grep -qx unrelated "$work/other" || [ "$(stat -c %a "$slot")" != 600 ]; then
    echo "FAIL  sign-in followed a link or left the token readable"; fails=$((fails+1))
fi
stop

serve refused
HOME="$work/home2" timeout 30 sh "$script" sign-in "http://127.0.0.1:$(cat "$work/port")" > "$work/out" 2>&1; st=$?
if [ $st -ne 0 ] && grep -q "already been used" "$work/out"; then echo "ok    a refusal ends it in Core's words"
else echo "FAIL  refusal (exit $st): $(tail -2 "$work/out")"; fails=$((fails+1)); fi
stop

[ $fails -eq 0 ] && echo "all cases hold" || echo "$fails case(s) failed"
exit $fails
