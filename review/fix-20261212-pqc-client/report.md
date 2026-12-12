# Omnuv desktop, Connect and terminal · 12 December 2026

## Summary

The desktop and CLI can offer standalone ML-KEM and ML-DSA to Core now. They do not do so at 9574a899. **This product cannot run entirely on pure PQC today.** A verified Core certificate chain, the TLS terminator and the protocols outside Core all matter. There are 17 findings and 9 exceptions. None of the recommendations enables a hybrid.

Atlas ran the four local check sections before edits. All 35 steps passed after restoring the absent submodule files. The Linux client built with Qt 6.11.2. The additional session and credential suites passed 141 and 12 cases, respectively.

## Findings

Locations in this audit refer to 9574a899. Severity describes the pre-fix state.

| ID | Severity | What | Location | Why and suggested repair |
|---|---|---|---|---|
| R1 | low | The budget accepts only a numeric time in the audit name | app/omnuv/test/checks.sh:260 | The required report fails its own gate. Admit this exact report path and retain the other limits. |
| R2 | high | Qt sends hybrid and classical shares to Core | app/omnuv/omnuvsession.cpp:559, enrolcli.cpp:323, probe.cpp:113 | A pure server cannot select a group. Configure all three requests on capable OpenSSL backends with pure groups first, ML-DSA-65 first, 256-bit AEAD and transitional classical choices. Keep verification. |
| R3 | high | The CLI installs ring and ignores installation failure | terminal/Cargo.toml:38, terminal/src/main.rs:436 | No standalone ML-KEM or ML-DSA, AES-128 allowed. Use the locked rustls AWS-LC provider with explicit group, signature and 256-bit suite lists. Fail on installation errors. |
| R4 | high | Unix Connect inherits curl's TLS defaults | packaging/connect/omnuv-connect:266,381,412 | Setup keys and login take the hybrid path even with capable libssl. Configure the supported curl backend explicitly for Core as in R2. Never retry a failed verification. |
| R5 | high | The wrapper's approved Core is lost and the HTTP guard matches names | packaging/connect/omnuv-connect:259,332,377, omnuv-connect.ps1:133,139,258, app/omnuv/enrolcli.cpp:313,326 | A setup key can reach a different saved Core, a redirect or a remote HTTP host. Require an HTTPS origin or literal loopback, pass the checked origin and refuse redirects. |
| R6 | high | A CLI override reuses the saved token anywhere | terminal/src/main.rs:136,142,184,342,525,559 | A different deployment or plain HTTP can receive credentials. Validate login and saved origins, require a match, and disable redirects including for device-code POSTs. |
| R7 | medium | Device polls can wait forever or expose the device code | terminal/src/main.rs:334,360, packaging/connect/omnuv-connect:392,406,413,418, app/omnuv/omnuvsession.cpp:657 | Repeated 202s escape expiry and curl exposes the poll body in argv. Bound polling and requests by lifetime, use stdin and avoid logging an unparsed response. |
| R8 | medium | Token writes can follow links or preserve an insecure mode | terminal/src/main.rs:116,154, packaging/connect/omnuv-connect:434 | Relative config roots can also redirect writes into the current directory. Use absolute roots and private, same-directory replacement on Unix. |
| R9 | high | GameStream logs complete query strings | app/backend/nvhttp.cpp:528,536,566, app/main.cpp:133,145 | The final log filter strips only rikey and its id, after debugger output. The PIN transcript includes the client secret. Omit queries at source and from diagnostic errors. |
| R10 | high | The pairing digest is read as a C string and the challenge length check omits 16 bytes | app/backend/nvpairingmanager.cpp:232,282,293,298 | A zero byte shortens the AES key, short replies cause an overread and SHA-1 padding is uninitialized. Preserve binary data, check whole blocks and zero the padding. |
| R11 | high | Unchecked random, cipher and signature operations | app/backend/nvpairingmanager.cpp:51,65,92,142,161,170,187, app/backend/identitymanager.cpp:73,145,173, app/streaming/session.cpp:703 | Failure can use unwritten data or invalid keys. Stop before use, check parse and EVP results and report pairing failures from the worker. |
| R12 | high | Automatic PIN delivery can proceed without the expected IP and can follow redirects | app/omnuv/pairing.cpp:131,227, app/omnuv/omnuvsession.cpp:1622 | An overlay address alone does not identify this instance. Require Core's address and a matching answer before sending Basic auth. Refuse redirects. Manual PIN remains available. |
| R13 | medium | Copied SSH commands bypass the per-instance alias and target checks | app/omnuv/MachineCard.qml:541,551, OmnuvView.qml:447, omnuvsession.cpp:1062, terminal/src/main.rs:471 | A reused name can inherit another key. Render only validated commands with the whole ID, reject ambiguous host matches and malformed CLI fields. |
| R14 | low | The CLI slices timestamps at fixed byte offsets | terminal/src/main.rs:494,510 | A short or non-ASCII reply can panic. Check boundaries and preserve unrecognized values. |
| R15 | medium | An old health reply can overwrite a new deployment's reading | app/omnuv/probe.cpp:76,117 | Resetting the reading does not retire pending callbacks. Accept only the latest check for the current deployment. |
| R16 | medium | Upstream dependency archives are extracted without a content pin | setup-deps.py:38,45, setup-deps.ps1:21,27 | A release asset can change under the same tag. Verify independently authenticated hashes of all four v15 assets before extraction. No trusted digests in this tree. |
| R17 | high | A saved GameStream pin is consulted only on TLS errors | app/backend/nvhttp.cpp:435,503,517 | A trust-store-valid different leaf raises no such error. Check the actual leaf before encrypted requests, prevent redirects and handle pooled connections. |

## PQC inventory

Each row identifies a use or one shared implementation and its callers. E numbers refer to the exceptions below. “Keep” denotes a symmetric, digest, randomness or custody operation, with no public-key migration of its own. No active client-to-Core path was already pure end to end.

| Source at audit | Algorithm or operation | Protects | Status |
|---|---|---|---|
| app/app.pro:1,123,209,217, app/main.cpp:549,648 | Qt Network, linked OpenSSL or platform TLS, temporary Apple keychain | TLS runtime selection and identity handling | R2, E1–E2 |
| app/omnuv/omnuvsession.cpp:557,594,649,762,814,897,996,1595,1657,1742, estate.cpp:22 | QNetworkAccessManager, verified HTTPS, manual redirects | Core API, passwords, codes, bearer, revocation, project data, stream login and public certs | Classical or hybrid, R2, E1 |
| app/omnuv/enrolcli.cpp:318,323 | Qt HTTPS POST, key on stdin at 149 | Key lookup before enrolment | R2, R5, E1 |
| app/omnuv/probe.cpp:113 | Qt HTTPS GET | Health, no bearer | R2, R15 |
| app/omnuv/credentials.cpp:28,78,91,125,179,197 | SHA-256 of test scope and 16 hex of origin, QSaveFile owner permissions or WinCred | Token indexing and OS custody, legacy slot migration | Keep, filename prefix is not a token hash |
| app/omnuv/enrollmentjournal.h:23,102 | SHA-256 of public scope, QUuid v4 | Recovery slot and device ID | Keep |
| app/omnuv/omnuvsession.cpp:1550,2146 | QUuid v4 | Claim and idempotency IDs | Keep |
| app/omnuv/omnuvsession.cpp:1656,1678,1690 | X.509 PEM registration and host leaf adoption by ID | Certificate-first GameStream pairing | E6 |
| app/omnuv/pairing.cpp:93,121,143,224,275,378 | Self-signed HTTPS exception, HTTP Basic, PIN | Sunshine web setup on overlay | R12, E6 |
| app/omnuv/paircli.cpp:156, app/backend/computermanager.cpp:1030 | Qt system RNG, four decimal digits | Manual or delivered GameStream PIN | E6 |
| app/backend/identitymanager.cpp:35,38,73,77,103,145,189,201 | RSA-2048, self-signed SHA-256, PEM in QSettings, RAND_bytes 64-bit ID | GameStream client identity and mutual TLS | R11, E6 |
| app/backend/nvpairingmanager.cpp:51,218,225,229,232 | RAND_bytes 16-byte salt, SHA-256 or pre-7 SHA-1 of salted PIN, first 16 bytes | Pairing key | R10–R11, E6 |
| app/backend/nvpairingmanager.cpp:65,92,235,267,282,289,299 | AES-128-ECB, 16-byte challenge and secret, initial HTTP | PIN proof | R9–R11, E6 |
| app/backend/nvpairingmanager.cpp:119,170,187,323,345,360 | X.509 signature extraction, EVP SHA-256 verification and RSA signing, final HTTPS | Mutual challenge and host pin | R9–R11, E6 |
| app/backend/nvcomputer.cpp:40, nvhttp.cpp:138,227,435,497,503 | Saved cert, client key, HTTP discovery and HTTPS launch, QUuid, rikey and IV ID | GameStream control and session key delivery | R9, R17, E6 |
| app/streaming/session.cpp:687,703,707, streamutils.cpp:212 | AES capability policy, RAND_bytes 128-bit key and 32-bit IV prefix | Negotiated stream encryption | R11, E7 |
| moonlight-common-c/moonlight-common-c.pro:37, src/Limelight.h:101, src/PlatformCrypto.c:185,213,415,443 in pin 62e06638 | OpenSSL AES-128-GCM/CBC, alternate PSA code | Shared stream cryptography | E7 |
| Same pin, src/InputStream.c:164,186 | AES-GCM or legacy padded CBC | Input packets | E7 |
| Same pin, src/AudioStream.c:192 | AES-CBC | Audio when enabled | E7 |
| Same pin, src/VideoStream.c:213 | AES-GCM | Encrypted video | E7 |
| Same pin, src/ControlStream.c:585,647 | AES-GCM with sequence IV | Control packets | E7 |
| Same pin, src/RtspConnection.c:137,214 | AES-GCM | Encrypted RTSP | E7 |
| Same pin, src/SimpleStun.c:86, PlatformCrypto.c:537,550 | PSA or OpenSSL random transaction ID | STUN correlation | Keep, pin owns unchecked RAND_bytes |
| Same pin, enet/host.c:79,167,215, src/RtpAudioQueue.c:436, RtpVideoQueue.c:286 | Seeded PRNG, rand | ENet IDs and debug loss simulation | Non-cryptographic |
| app/backend/autoupdatechecker.cpp:47, app/settings/compatfetcher.cpp:40, mappingfetcher.cpp:36 | Platform HTTPS with redirect policy | Upstream update, compatibility and controller data | E8 |
| app/omnuv/OmnuvView.qml:429, linkcli.cpp:157, omnuvsession.cpp:613, terminal/src/main.rs:353,483 | Browser HTTPS or private HTTP for old web recipes | Approval, console and app links | E1, E3 |
| app/omnuv/omnuvsession.cpp:1053,1116,1126,1148, deeplink.cpp:111, MachineCard.qml:541, OmnuvView.qml:447 | Platform ssh, host key alias or bare hostname | Opened or copied shell commands | R13, E5 |
| packaging/connect/omnuv-connect:178,180, omnuv-connect.ps1:81, terminal/src/main.rs:471 | External OpenSSH, HostKeyAlias | Link handler and printed command | R13, E5 |
| packaging/connect/omnuv-connect:266,381,412 | curl HTTPS, JSON setup key and device code | Unix enrol, sign-in and poll | R4–R5, R7, E1–E2 |
| packaging/connect/omnuv-connect:364,435 | SHA-256 origin prefix and file permissions | Shared token slot | R8 |
| packaging/connect/omnuv-connect.ps1:139,240,244,258, nsis/omnuv-connect.nsi:205 | Invoke-WebRequest HTTPS, temporary setup key, SecureString prompt and stdin | Windows key confirmation | R5, E2 |
| terminal/Cargo.toml:37, terminal/Cargo.lock:656,692,715,750,777, terminal/src/main.rs:436 | reqwest 0.13.5 rustls-no-provider, rustls 0.23.45 ring 0.17.14 std tls12, platform verifier 0.7.0, webpki 0.103.15 | Shared CLI trust, TLS 1.2/1.3, system randomness, HKDF/HMAC, AEAD | Classical R3, E1 |
| terminal/src/main.rs:184,342,363,525,559 | Verified HTTPS by default, ECDHE, RSA/ECDSA/Ed25519, AES-GCM 128/256 or ChaCha20-Poly1305 | Login, GET, launch and deletion | R3, R6–R7 |
| terminal/src/main.rs:136,150,154,449 | Bearer JSON in OS config, owner mode or profile ACL | Session retention and local logout | R6, R8 |
| tunnel/membership.go:105,157,168,170,232 | SHA-256 and 24 bytes crypto/rand | Membership fingerprint, revision and nonce | Keep |
| tunnel/deployments.go:42, portmap.go:73,162 | SHA-256 of origin truncated for directory, full identity digest | Deployment separation and router consent | Keep |
| tunnel/machine.go:298,307,366,464 | SHA-256 of setup key and private identity | Spent-key replay and machine binding | Keep |
| tunnel/tunnel.go:252,267,280, machine.go:314,322, go.mod:10,82 | NetBird 0.84.0, WireGuard Noise IKpsk2 X25519, ChaCha20-Poly1305, BLAKE2s, HMAC KDF | Device and machine data tunnel | E4 |
| tunnel/go.mod:10,119, tunnel.go:280 | NetBird profile WireGuard and Ed25519 keys, NaCl box X25519/XSalsa20-Poly1305, random nonce | Peer identity, management and signalling | E4 |
| tunnel/go.mod:3,10,84,85, tunnel.go:280 | Go TLS, gRPC, relay QUIC/WSS, SHA-256 relay HMAC, linked Pion DTLS | Overlay coordination and relay | E4 |
| tunnel/go.mod:16,39,44,49,143 | Indirect Rosenpass, CIRCL replacement, Noise and JWT support | Optional dependency facilities, no local Rosenpass enablement or token signing | E4 |
| tunnel/e2e/machine/machine_e2e_test.go.in:111,170,194,240 | Local signal and management, one-use setup key, WireGuard public derivation | Test-only overlay | E4 |
| tunnel/tunnel, tunnel/tunnel.exe (binary metadata), tunnel/build.sh:79 | go1.26.8, NetBird 0.84.0 and wireguard-go 0de46b309cdb | Tracked cross-builds versus freshly built dist daemons | E4, inspected metadata only |
| tunnel/go.sum:1, terminal/Cargo.lock:9, terminal/build.sh:39, tunnel/build.sh:27 | Go h1 SHA-256, Cargo registry checksums and container inputs | Dependency integrity | Keep digests, E8 for distribution |
| tunnel/source-digest.sh:36, build.sh:59, machine/install-machine.ps1:77,92 | SHA-256 | Source and daemon provenance, installed copy | Keep |
| packaging/connect/linux/stage-client.sh:39, packaging/connect/build.sh:104,162,429 | SHA-256 | Staged binaries, tunnel and release record | Keep |
| app/omnuv/test/checks.sh:1087, tunnel/e2e/portmap/router/Dockerfile:9 | SHA-256 | Shipped fonts and test image | Keep |
| scripts/fetch-wintun:27,39,57 | HTTPS and pinned SHA-256 of archive and DLL | Wintun | Keep digest, E8 |
| scripts/fetch-vcredist:45,65, scripts/update-msvcredist.ps1:19, wix/OmnuvSetup/Bundle.wxs:4,8 | HTTPS and SHA-512 | VC runtime pins | Keep digest, E8 |
| setup-deps.py:26,38, setup-deps.ps1:17,21 | GitHub HTTPS, tag v15 | Platform library archives | R16, E8 |
| .gitmodules:3,6,9, .github/workflows/build-win-mac.yml:23,55, packaging/connect/build.sh:380, app/omnuv/test/checks.sh:97 | HTTPS Git downloads, gitlinks, optional upstream workflow | Submodules, SDK, package tools and budget base | E8 |
| scripts/build-arch.bat:107,300, generate-bundle.bat:35, wix/Omnuv/Omnuv.wixproj:49, wix/OmnuvSetup/OmnuvSetup.wixproj:44,47 | Optional Authenticode, SHA-256 file and timestamp digests, SHA-1 certificate selector | Windows executables, MSI and bundle | E9 |
| scripts/generate-dmg.sh:82, packaging/connect/macos/package-pkg.sh:60, packaging/connect/build.sh:10,333, nsis/omnuv-connect.nsi:11 | Optional Apple codesign or ad hoc signing, unsigned test packages | macOS and Windows distribution | E9 |

## Exceptions

| ID | Boundary and local evidence | What would remove it and any hybrid option |
|---|---|---|
| E1 | Public Core trust. The three front ends use normal system trust. No private ML-DSA trust bootstrap or public ML-DSA chain ships here. No production issuer, Cloudflare route or current WebPKI issuance was queried. A pure group alone cannot authenticate a classical chain. | Core's public terminator must serve pure ML-KEM and a trusted ML-DSA chain, or the operator must provision an authenticated private trust path. Hybrid KEX exists on OpenSSL and AWS-LC, leaves certificate signatures unresolved and is excluded. |
| E2 | Native TLS backends and older libssl. Qt 6.11.2 qsslconfiguration.h:112–124 exposes elliptic curves and backend options. The tested SSL_CONF interface is OpenSSL-specific. Windows PowerShell delegates key-info to Invoke-WebRequest. No group selector in that call. No Windows or macOS TLS runtime was inspected. | Ship a verified capable backend or route these calls through one and test native trust. System hybrids may exist, unverified on those rigs. Retain certificate checks on systems without controls. |
| E3 | The browser handles console and device approval. There is no authenticator, WebAuthn signing, browser TLS implementation or browser group setting in this client. Legacy web recipes can have only HTTP on the private network. | Browser, origin, recipe certificates and authenticators would need pure support together. Browser-managed hybrid KEX, where available, does not change authenticator signatures. |
| E4 | NetBird embed.go:69–96,224, profilemanager/config.go:479,496, shared/management/client/grpc.go:160,603, encryption/encryption.go:23,47 and wireguard-go device/noise-protocol.go:50 bind the wire protocol to classical keys. Go 1.26.8 crypto/tls/common.go:153–155 and defaults.go:23–32 have hybrid ML-KEM groups, no standalone group. The module cache confirms the embed API has no general TLS group control. | Replace or upgrade the peer protocol, management, signal and relay together. Rosenpass is off. go-rosenpass 0.5.42 protocol.go:9 combines McEliece and Kyber512 and still feeds WireGuard. Neither that nor Go's existing hybrid defaults is pure. No substitution proposed. |
| E5 | OpenSSH 10.2p1 on Atlas lists only classical host/user signatures and no standalone ML-KEM in its KEX query. The client starts or prints ssh, never loads buyer private keys. | Both SSH implementations and credentials must support pure KEX and signatures. The existing mlkem768x25519-sha256 option is hybrid. No client option enables it. |
| E6 | GameStream/Sunshine expects the RSA identity, self-signed leaf and legacy PIN proof above. The fork's web API notes cite Sunshine v2026.906.222525. Qt loads the private key explicitly as RSA. Only public certs cross Core. | Change host admission, client identity, proof and certificate distribution together. A hybrid in the TLS envelope would leave RSA and the PIN protocol. No host capability was assumed. |
| E7 | The pinned stream ABI has a 16-byte key. Audio, input, video, RTSP and control use specific modes and encryption is negotiated. | A versioned host and common-c protocol with 256-bit AEAD and compatible key delivery is needed. A KEM hybrid would not widen AES keys. |
| E8 | Moonlight sites, GitHub, toolchain and package distributors own their HTTPS endpoints and release credentials. No provisioned pure trust relationship here. Code and pins identify the dependencies, not current live negotiations. | Publishers and package clients must support pure transport and signed metadata. A third party could offer hybrid TLS independently. Retain hash pins either way. |
| E9 | Closed-test packages are explicitly unsigned or ad hoc. Optional signing goes through OS tools and an external timestamp authority. The signing certificate algorithm is unknown. A thumbprint is not that algorithm. | OS loading policy, trusted issuer and timestamper must all support PQ signatures. No hybrid signature path was found in the build. Do not invent a signing identity. |

## Needs another repository

- **omnuv** owns Core, public TLS termination, trust provisioning and the off-by-default strict setting. Prefer ML-KEM-1024 then 768, ML-DSA-65 then other supported ML-DSA signatures and AES-256-GCM or ChaCha20-Poly1305. The server chooses from the offer. An old peer must still negotiate without a second, less-verified connection.
- Enforce refusal at the actual terminator through the ledger after measuring compatibility. A setting behind an unchanged reverse proxy cannot dictate its TLS negotiation. No new client-to-agent field or local alternate switch is required here.
- Core and provider images must agree with new host and overlay implementations before retiring the legacy paths. The protocol repository is outside buyer HTTPS. This client has no Proxmox API, passkey implementation, WireGuard server configuration or ACME issuer of its own.

## By area

- Correctness includes binary lengths, origin binding, device-code expiry, stale health replies and safe timestamp display.
- Security includes the TLS offers, certificate pins, key custody, failure handling and SSH identity.
- Performance includes avoiding unbounded polling. The OpenSSL proof sent both pure shares in one ClientHello. An old peer may request a classical share with HelloRetryRequest.
- Maintainability favors per-Core request configuration. Upstream code is needed only for GameStream defects where it owns request dispatch, randomness, key generation and pairing. Preserve the submodule pins.

## Overall verdict

**request-changes** on 9574a899.

## Confidence

High for the reproduced offers and local tests. I compared the 230-path fork diff against 14c26d8c, searched the 501 tracked paths and pinned sources for crypto and network entry points, and read the CLI, auth, enrol, session, credential, pairing, tunnel identity, IPC, package and build paths relevant above. I inspected the Go dependencies and Rust registry sources at the selected versions. I did not review every renderer, codec, translation, third-party function, binary instruction or installer action. Library inclusion does not prove a feature is in use.

Windows and macOS alone can prove the shipped TLS backend and trust chain, credential ACLs, native service and package installation, real browser/SSH launch, Apple signing and Windows executable signing. Actual Sunshine pairing, hardware streaming and overlay interoperability require arranged peers. No rig or external site took part.

## Baseline verification

Atlas, UTC, run fix-20261212-pqc-client. The first run failed before any comparison because Orca created empty gitlink directories. Local object archives restored the three exact pins and nested enet and nanors without any remote fetch. The unmodified gate then passed. A command adapter replaced the upstream refresh with the existing ref, the PowerShell build with its cached image and Docker runs with host networking, no pulls and offline Go. Cargo was offline. The Qt recipe was the inner Linux session-test build pointed at this worktree with eight build jobs and disposable disk paths. The complete timed output stays in the run cache. The shared model_time.py reads Claude records only, so the Codex model/command split is unavailable.

```sh
cd /home/rmartins/orca/workspaces/omnuv-client/fix-20261212-pqc-client
export D="$HOME/.cache/codex-build/fix-20261212-pqc-client"
export TMPDIR="$D" GIT_ALLOW_PROTOCOL=file CARGO_NET_OFFLINE=true CARGO_TARGET_DIR="$D/target"
app/omnuv/test/checks.sh
"$D/run" baseline app/omnuv/test/checks.sh
"$D/run" qt-base "$D/client" 'bash /tool/build.sh'
cargo build --manifest-path terminal/Cargo.toml --locked --offline
openssl version
openssl list -tls-groups -tls1_3
openssl list -tls-signature-algorithms
ssh -V
ssh -Q kex
ssh -Q key-sig
curl -V
```

| UTC start | Stage on Atlas | Duration | Output |
|---|---|---:|---|
| 10:48:11 | Initial gate | 0.02 s | FAILED: The submodules are checked out |
| 10:48:45 | Budget, 22 steps | 2.75 s | within budget: 230 file(s) changed |
| 10:48:47 | Handlers, 9 steps | 13.06 s | all cases hold |
| 10:49:00 | Linux Go tests | 18.01 s | ok github.com/rsafehelm/omnuv-client/tunnel 0.561s |
| 10:49:18 | Windows and macOS vet | 25.31 s | exit 0, slowest gate step |
| 10:49:44 | Machine-mode PowerShell | 2.72 s | exit 0 |
| 10:49:46 | CLI | 9.98 s | test result: ok. 8 passed, 0 failed |
| 10:50:19 | Additional Linux QML, build, session, credentials | 114.74 s | QMLLINT=ok, 141 + 12 passed, 0 failed |

The loopback ClientHello captures on Qt 6.10.2 and 6.11.2 with OpenSSL 3.5.5 both sent groups 4588, 29, 23, 30, 24, 25, 256, 257 and shares 4588 and 29. The CLI sent groups 29, 23, 24 and share 29. Both offered 4865 (AES-128). A scratch SSL_CONF and curl 8.18.0 probe instead sent pure shares 514 and 513 and signature 2309 first. OpenSSL rejected a trial signature list ending in DEFAULT, so any explicit list must use supported names. No network request left Atlas.

## Fix log

### Verdict

**OK for local verification at 74ef63ff**, run `fix-20261212-pqc-client`. The gate passed all 35 steps in 24.50 s. **16 fixed, 1 not fixed, 0 disputed.** Nine exceptions remain. The audit was committed alone as `9c78e63d`. Changes were confined to this worktree. No external service, build rig or other repository was changed.

All four tested TLS paths now support pure ML-KEM key exchange and ML-DSA authentication with a suitable issuer. A client preference cannot enforce the server's choice. Keep the off-by-default strict switch at the Core terminator. Existing classical groups and signatures are still in the offer. There is no second attempt with weaker settings. The tested paths require 256-bit AEAD, so an endpoint restricted to AES-128 would need a server change. Public chain availability and the live edge offer remain unverified.

### Time split

From the first recorded gate attempt at 10:48:11 UTC to the end of the last recorded TLS check at 11:19:24.685 was 31 min 13.685 s. This excludes initial reading and writing the final log. The harness does not expose a compatible model-time record here. The exact request-to-report time and model versus command split are unavailable. Timed runs overlap. Stage boundaries below are from the stamped logs, with durations rounded independently.

### Commands

All paths below are on Atlas. The same offline adapters and submodule contents were used for both gates. `$D/run` records each command, UTC output and exit status under `$D/<first argument>.log`. The scratch helpers are local to this run. They are outside the product. The negative checks used the then-current working copies or archived pre-fix objects. The committed tests cover request configuration and regressions. Packet capture, the temporary TLS issuers, CLI process comparisons and linker fault injection were additional local checks.

```sh
cd /home/rmartins/orca/workspaces/omnuv-client/fix-20261212-pqc-client
export D="$HOME/.cache/codex-build/fix-20261212-pqc-client"
source "$D/env"
"$D/run" r1-before app/omnuv/test/checks.sh budget
"$D/run" r1-after app/omnuv/test/checks.sh budget
"$D/run" r3 cargo test --manifest-path terminal/Cargo.toml --offline -j 6
"$D/run" r3build cargo build --locked --manifest-path terminal/Cargo.toml -j 6
cargo tree -e features -i rustls --locked --manifest-path terminal/Cargo.toml
cargo tree --locked -i ring --manifest-path terminal/Cargo.toml
cargo tree --locked --target x86_64-pc-windows-gnu --manifest-path terminal/Cargo.toml -i rustls
rustup target list --installed
TESTS=coreTlsOffersOnlyStandaloneKemsBeforeClassicalGroups "$D/run" r2qt "$D/client" 'bash /tool/build.sh'
"$D/run" r4 sh tests/connect/signin_test.sh
"$D/run" r5before app/omnuv/test/checks.sh handlers
"$D/run" r5 app/omnuv/test/checks.sh handlers
"$D/run" r6 cargo test --locked --manifest-path terminal/Cargo.toml
"$D/run" r7before sh tests/connect/signin_test.sh
"$D/run" r7sh sh tests/connect/signin_test.sh
"$D/run" r7cli cargo build --locked --manifest-path terminal/Cargo.toml
"$D/run" r7cli202 python3 "$D/device.py"
TESTS="pendingPollExpiresEvenIfTheNextRequestNeverFinishes aCodePastItsTimeStopsWaiting aPollThatFailsInPassingKeepsWaiting" "$D/run" r7qt "$D/client" 'bash /tool/build.sh'
"$D/run" r8before cargo test --locked --manifest-path terminal/Cargo.toml
"$D/run" r8shbefore sh tests/connect/signin_test.sh
"$D/run" r8 cargo test --locked --manifest-path terminal/Cargo.toml
"$D/run" r8sh sh tests/connect/signin_test.sh
"$D/run" r14 cargo test --locked --manifest-path terminal/Cargo.toml
TESTS="gameStreamQueriesStayOutOfLogsAndErrors aPairingHashWithoutTheChallengeCannotAdvance automaticPinRequiresCoresMatchingAddress lateHealthRepliesCannotReplaceTheLatestReading" "$D/run" qt-before "$D/client" 'bash /tool/negative.sh'
TESTS="gameStreamQueriesStayOutOfLogsAndErrors aPairingHashWithoutTheChallengeCannotAdvance automaticPinRequiresCoresMatchingAddress lateHealthRepliesCannotReplaceTheLatestReading pendingPairingCanArriveLateAndCancellationStopsRetries cancellingPairingAbortsOutstandingCredentialRequest" "$D/run" qt-after "$D/client" 'bash /tool/build.sh'
"$D/client" 'make -j8 >/tmp/r11make.log 2>&1 || { grep -E "error:|failed" /tmp/r11make.log | head -10; exit 1; }; echo build-ok'
TESTS="pairingRandomnessFailureStopsBeforeTheFirstRequest aTrustedReplacementCannotBypassTheGameStreamPin" "$D/run" pin-before "$D/client" 'bash /tool/pin.sh'
TESTS="pairingRandomnessFailureStopsBeforeTheFirstRequest aTrustedReplacementCannotBypassTheGameStreamPin" "$D/run" pin-before2 "$D/client" 'bash /tool/pin.sh'
"$D/run" r11-before "$D/client" 'bash /tool/oldrand.sh'
"$D/run" r13 cargo test --locked --manifest-path terminal/Cargo.toml
"$D/run" r13retry cargo test --locked --manifest-path terminal/Cargo.toml
"$D/run" r13latest cargo test --locked --manifest-path terminal/Cargo.toml
TESTS="copiedSshCommandUsesTheValidatedInstanceAlias sshIsRefusedWithoutTheMachinesId" "$D/run" qt-r13 "$D/client" 'bash /tool/build.sh'
git grep -n -E 'moonlight-qt-deps|windows-x64\.zip|windows-ARM64\.zip|macos-universal\.zip|steamlink\.zip' -- ':!review/**'
TESTS="aTrustedReplacementCannotBypassTheGameStreamPin gameStreamQueriesStayOutOfLogsAndErrors" "$D/run" pin-after "$D/client" 'bash /tool/build.sh'
"$D/run" qt-final "$D/client" 'bash /tool/build.sh'
"$D/run" final app/omnuv/test/checks.sh
"$D/run" go-final "$D/go" 'go test -count=1 ./...'
git archive 9574a899 terminal packaging/connect/omnuv-connect | tar -xf - -C "$D/pre"
"$D/run" cli-pre cargo build --offline --locked --target-dir "$D/prebuild" --manifest-path "$D/pre/terminal/Cargo.toml" -j4
"$D/run" cli-debug cargo build --offline --locked --manifest-path terminal/Cargo.toml -j4
"$D/run" cli-proofs python3 "$D/client_cases.py"
"$D/run" cli-release cargo build --offline --locked --release --manifest-path terminal/Cargo.toml -j8
"$D/run" captured python3 "$D/tls/offer_compare.py"
"$D/qt" 'cd tls; g++ -std=c++17 -DACTUAL -include /w/app/omnuv/coretls.h hello.cpp $(pkg-config --cflags --libs Qt6Network) -o qactual; python3 hello.py ./qactual'
"$D/run" verify-qt610 "$D/qt" 'cd tls; python3 verify.py ./qactual'
"$D/run" qtls611 "$D/client" 'cd /tool; umask 077; export PKG_CONFIG_PATH="$OMNUV_QT/lib/pkgconfig"; g++ -std=c++17 -DACTUAL -include /src/app/omnuv/coretls.h hello.cpp $(pkg-config --cflags --libs Qt6Network) -o qactual; python3 hello.py ./qactual; bash makecerts; python3 verify.py ./qactual'
(cd "$D/tls"; "$D/run" verify-release python3 release.py cli curl)
git diff --check 9574a899 HEAD
```

### Timeline and baseline comparison

| UTC on 12 December | Stage | Baseline | Final | Output at 74ef63ff |
|---|---|---:|---:|---|
| 11:17:10.620 | Linux QML, application and test builds through session test link | 77.73 s | 35.24 s | QMLLINT=ok and BUILT |
| 11:17:13.313 | Budget | 22/22 | 22/22 in 2.95 s | within budget, 234 files versus 230 |
| 11:17:16.261 | Handlers | 9/9 | 9/9 in 16.36 s | all cases hold |
| 11:17:32.617 | Linux tunnel | pass | pass in 1.10 s | cached, repeated below |
| 11:17:33.716 | Windows and macOS Go vet | pass | pass in 1.19 s | exit 0 |
| 11:17:34.902 | PowerShell machine installer | pass | pass in 2.71 s | exit 0 |
| 11:17:37.615 | Locked Rust tests | 8/8 | 13/13 in 0.18 s | 0 failed |
| 11:17:45.857 | Linux session suite | 141/141 | 149/149 in 32.08 s of QtTest | 0 failed, 0 skipped |
| 11:18:18.016 | Credential suite build and run | 12/12 | 12/12 in 7.37 s | 0 failed, 0 skipped |
| 11:18:20.432 | Fresh Linux tunnel test | 0.561 s Go runtime | 3.74 s wall | ok, 0.574 s Go runtime |

The slowest final gate step was shell sign-in at 6.24 s, including actual device poll intervals. Baseline's slowest step was the cross-platform Go vet. Build caches were warm on repeat. The additional Qt run took 74.77 s overall, compared with 114.74 s cold. The locked optimized Linux CLI built in 33.25 s from 11:17:28.974.

### Machines

Atlas alone ran the gates, Rust builds and loopback fixtures, including local host-network containers for the Qt build, Go and PowerShell. The containers used cached images, no pulls and disk-backed scratch. No production trust or identity material was used. The Windows target dependency graph resolved offline. Only the Linux Rust target was installed. The native platform limitations in Confidence still apply, including MinGW cross-build, native verifier, packaging and actual remote peer behavior.

### Findings and proof

| ID | Status | Commit | Result and proof |
|---|---|---|---|
| R1 | fixed | `3bb26930` | The new report failed the original comparison at 10:57:51.618. The exact path passed at 10:58:00.253. Other paths still need their own justification. |
| R2 | fixed | `d7d9feb2` | Per-request OpenSSL options on Core API, health and enrolment. The focused Qt test and both Qt loopback probes passed. |
| R3 | fixed | `9fcfe929` | Installed the explicit AWS-LC provider before constructing reqwest. Both standalone KEM round trips, captured release offer, verified handshakes and negative endpoints passed. |
| R4 | fixed | `edf324d1` | Unix curl selects supported flags before sending, suppresses curlrc and makes no downgrade retry. The stub saw one attempt. Compared the old and new sign-in offers and tested the actual shell helper over TLS. |
| R5 | fixed | `5417f2c3` | Both wrappers validate and forward the approved Core. PowerShell and Qt prevent redirected setup-key POSTs. Five shell failures before the fix, all nine handler steps passed afterwards including a 307. |
| R6 | fixed | `c321fc41` | Canonicalize login and saved origins, require a match and disable redirects on every CLI request. The old CLI sent a request to an override origin and replayed a redirected POST to /other. The final CLI did neither. |
| R7 | fixed | `80b6e739` | Expiry covers repeated 202 responses and pending calls. Unix curl reads the code on stdin. The original shell timed out at the external limit, then the fixture expired normally. Checked CLI timeout and delayed Qt reply. |
| R8 | fixed | `c6a8b7dc` | Absolute config roots and private file replacement. Two Rust assertions and the shell link test failed before. Both clients left the target untouched afterwards. |
| R9 | fixed | `5651e1b7` | Omit query data at GameStream request and error sources. Redact before debugger output. The synthetic secret reached the local HTTP peer and stayed out of the captured log and exception. |
| R10 | fixed | `6d392a7b` | Binary hash prefix, whole blocks, complete hash plus challenge, initialized legacy padding. With a hash-only reply the old worker advanced. The fixed worker unpaired at stage 2. |
| R11 | fixed | `8e5966fb` | Check key and certificate operations, EVP, random bytes and stream setup. The pairing worker catches local failures. With RAND_bytes forced to fail on a 16-byte request the original object sent a request. The patched one stopped before sending. Stream hardware and all individual EVP failure paths were not exercised. |
| R12 | fixed | `1ef6aff2` | A missing or mismatched Core address prevents automatic PIN delivery. Redirects disabled. The prior fixture recorded a request for a missing IP. With the fix only the match proceeded, and cancellation still passed. |
| R13 | fixed | `d5c41d14` | Alias includes the whole ID, copied/displayed targets are validated and ambiguous hosts refused. The rendered card showed the expected command. Checked its offscreen render. The old CLI printed malformed SSH input, the fixed one refused it. No SSH connection was made. |
| R14 | fixed | `2c7f2bcd` | Safe byte boundaries and preservation of unexpected values. The pre-fix CLI exited 101 on both short event and non-ASCII wait timestamps. Both returned 0 on the same fixtures after the change. |
| R15 | fixed | `cbd66c1c` | Only the latest check for the current address updates health. The old callback replaced a newer success. Out-of-order replies now leave the success and its original stamp untouched. |
| R16 | **not fixed** | — | The only matches for the v15 archives are the two fetch scripts. There is no independently authenticated digest for windows-x64.zip, windows-ARM64.zip, macos-universal.zip or steamlink.zip here. Obtain and authenticate all four before pinning them. Guessing values would break builds. Hashing the same untrusted download would not authenticate it. |
| R17 | fixed | `74ef63ff` | Force a fresh connection, restrict trust to the saved leaf, compare it at encryption and completion, disable redirects. A trusted alternate leaf succeeded in the old test. Now the matching pin sends one request and the changed pin sends none. |

### TLS evidence and dependency delta

The server bound only to 127.0.0.1. OpenSSL 3.5.5 generated disposable root and server certificates with the IP SAN. For each positive case the server had to receive an HTTP request over verified TLS. Rejection cases had to fail without an HTTP request. The Qt probes compiled the production request helper into a QNetworkAccessManager harness. The shell probes used the wrapper's actual function. A separate capture checked the full sign-in wrapper and CLI executables.

| TLS 1.3 endpoint | Linux release CLI | Qt 6.10.2 | Qt 6.11.2 | curl 8.18.0 |
|---|---|---|---|---|
| ML-KEM-1024, ML-DSA-65 leaf and CA, AES-256-GCM | pass | pass | pass | pass |
| ML-KEM-768, ML-DSA-65 leaf and CA, AES-256-GCM | pass | pass | pass | pass |
| P-256 exchange and chain during transition | pass | pass | pass | pass |
| X25519MLKEM768 as the only group | refused | refused | refused | refused |
| ML-KEM-1024 with an untrusted ML-DSA issuer | refused | refused | refused | refused |
| ML-KEM-768 with AES-128 as the only suite | refused | refused | refused | refused |

All four offers started with groups 514 and 513, signature 2309 and suites 4866 and 4867. The CLI sent share 514 and accepted a TLS HelloRetryRequest for 513. OpenSSL sent both. Neither hybrid groups nor AES-128 suites appeared. These results cover the tested clients only. E1–E9 still apply, including inherited third-party hybrid defaults. No hybrid was enabled here.

The CLI keeps reqwest 0.13.5, rustls 0.23.45, rustls-platform-verifier 0.7.0 and rustls-webpki 0.103.15. The direct rustls minimum now matches the tested lock. Its `aws_lc_rs` feature replaces `ring`. See the installed rustls source `src/crypto/aws_lc_rs/mod.rs:181,236,247` and `pq/mod.rs:52` for the verifier map and pure groups. The Linux dependency tree has no active ring. New lock entries are aws-lc-rs 1.19.0, aws-lc-sys 0.47.0 and their build dependencies cmake 0.1.58, dunce 1.0.5, fs_extra 1.3.0, getrandom 0.4.3, jobserver 0.1.35, pkg-config 0.3.34 and r-efi 6.0.0. The MinGW recipe includes CMake and NASM for AWS-LC's Windows build paths. See aws-lc-sys `builder/main.rs:910,1155,1475` and `builder/cmake_builder.rs:410,514`. No Qt, OpenSSL, Go, NetBird or submodule pin changed.

The upstream edits are `app/backend/nvhttp.cpp` for R9/R17, `app/main.cpp` for R9, `app/backend/nvpairingmanager.cpp` for R10/R11 and `app/backend/identitymanager.cpp`, `app/backend/computermanager.cpp` and `app/streaming/session.cpp` for R11. Only nvhttp.cpp and identitymanager.cpp needed new exact budget entries for upstream sources. See CHANGES.omnuv.md for the dated notice.

### Errors and retries

- Initial empty submodule directories and the failed SSL_CONF trial ending in DEFAULT are recorded above. The budget rejected the named report in 0.11 s and accepted the exact exception in 2.72 s.
- The handler test at 11:04:26 took 7.40 s and failed on invalid addresses reaching curl and a missing forwarded Core. The first scripted PowerShell edit missed its text anchor. The corrected edit and rerun at 11:05:07 passed in 13.86 s.
- The pending shell fixture at 11:06:02 returned 124 under the external timeout. Its rerun at 11:06:37 passed in 6.03 s. The two Rust failures and the shell failure at 11:07:21–22 came from the deliberate relative-root and symlink cases. They passed from 11:08:13 in 1.07 s and 6.15 s respectively.
- The four negative Qt cases for R9/R10/R12/R15 failed as intended at 11:09:33 in 33.97 s. The 11:10:31 rerun passed all eight QtTest entries in 52.27 s wall time.
- The first pin fixture at 11:12:41 did not compile because it called private getSslCertificate(). Using the public PEM getter fixed the fixture. The 11:13:19 rerun proved R11's stop and exposed R17's missing exception. Linking the old pairing object at 11:14:12 reproduced the R11 timeout instead of an immediate local failure. The pin rerun at 11:16:06 passed in 41.71 s.
- The first CLI command assertion at 11:13:03 caught a dollar sign introduced by the edit helper in place of the SSH separator. Restoring the at sign passed at 11:13:17. The subsequent duplicate-host case and final suite passed.
- The capture-only listener closed after reading ClientHello, producing curl exit 35 from unexpected EOF. The separate complete TLS tests above distinguish an expected rejection from a broken client. Linux offscreen Qt emitted the same tray and scene-graph warnings seen at baseline. Neither suite skipped tests.
