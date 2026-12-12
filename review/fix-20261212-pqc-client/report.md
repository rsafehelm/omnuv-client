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
