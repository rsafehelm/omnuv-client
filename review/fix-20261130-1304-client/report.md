# Client queue audit, fix-20261130-1304-client

## Summary

Atlas, client head `a0d7acd5`, Omnuv TODO at `14d53f63`. All four sections of the client gate passed before edits (13:06:11–13:06:54 UTC). The two November findings can disconnect a device from someone else's network. Both shipped Unix packages already include the Omnuv daemon.

## Findings

| ID | Severity | TODO line | Evidence and planned disposition |
|---|---|---:|---|
| R1 | High | 425 | Linux preinst checks dpkg only. macOS preinstall and both Windows installers can start a conflicting tunnel. Add preflight before changes and exercise refusal with fixtures. Native proof needs the install rigs. |
| R2 | High | 426 | The standalone shell enrol, status and leave commands trust a PATH executable. Require the packaged client and service for network operations. Test a foreign binary with each command. |
| R3 | Medium | 504 | The pinned embed.Options accepts MTU but tunnel.start omits it. Set 1240 on the options passed to the factory and build the three target platforms. |
| R4 | Medium | 296 | The budget gate cannot see a Qt module missing from Windows. Compare QML imports with modules from the local Windows artifact and registered application modules. |
| R5 | Medium | 388 | machineRefusal knows the current invalid-key sentence. Device classify and the UI disagree on it. Share the classification and test the UI wording and a nearby independent error. |
| R6 | Medium | 390 | The duplicate at TODO 383 records Connect 0.2.5 shipping machine mode and Windows guest joins in ce4bf597 and 7255be99. This checkout retains the machine-ID binding and the scratch-root install tests. |
| R7 | High | 1186 | TODO 1205 records the two-account and HTTP checks already run. The real key confirmation, protected key file and sign-out revocation still require lab-windows-install.yml with an account. TODO 114 already settled the token lifetime and unsigned closed-test policy. |
| R8 | Medium | 1213 | The MSI contains the handler and TODO 1222 records its installed registration. A real link click from the installed MSI still requires lab-windows-msi.yml and lab-windows-install.yml. |
| R9 | Medium | 1376 | Both release packages ship Omnuv binaries now. The standalone shell still offers upstream Moonlight for streaming. Remove the obsolete fallback and test bundled and missing clients. |
| R10 | Medium | 2114 | docs/test-plan.md N4–N5 requires a signed-in account and an arranged project, endpoint, deployment and usage. omnuv's lab-windows-drive.yml must exercise the window with that fixture. R11 repairs the local scope. |
| R11 | High | 2132 | The test credential directory does not isolate default QSettings. Route test settings before the first read, including portable mode, and test two scopes and normal startup. |
| R12 | Medium | 2866 | S0 measured 1280 inside gamerig-3 in September. The later relay measurement selected 1240 on machine peers. The active desktop NIC gives only the local link MTU. Raising the existing 1024 VPN stream payload from that alone would affect unrelated VPNs. Needs the guest/stream rig (lab-gaming-rig.yml) to verify the negotiated payload on the actual path with RTP, UDP and IP overhead. |
| R13 | Medium | 3317 | Every child of TODO 3317 is checked at 14d53f63, including Client VPN and both console kinds with hardware evidence. The parent has no remaining implementation requirement in this checkout. |
| R14 | High | 3689 | TODO 592 records certificate adoption before PIN, provider convergence, and completed Linux and Windows streams in 6ebe7fe6 and ce4bf597. registerStreamCertificate sends the public certificate. Retiring the legacy login after older clients are gone is the separate phase 5. |
| R15 | High | 3949 | TODO 1216 records the shipped keyless join link. For the literal profile-file requirement omnuv must provide the authenticated, scoped handoff and create the downloadable file in the buyer console. No file contract exists here. |
| R16 | Medium | 3951 | The existing keyless join link opens the app. The requested install-and-open-file path depends on the file producer and format under R15, then desktop file associations and a package test. |
| R17 | Medium | 3956 | terminal/build.sh and cargo test already exist. The remaining deliverables require an authorized release download, Homebrew tap and Windows distribution channel. No publishing was authorized. |
| R18 | Medium | 3967 | OmnuvView attempts certificate pairing first. The legacy fallback collects the one-time login and submits the PIN through OmnuvSession::deliverPin. The later certificate decision at TODO 592 supersedes putting credentials into an open browser page. |
| R19 | Low | 4009 | The Windows and macOS rig builds have historical native evidence. Accepting the original specific upstream artifacts still requires launching those builds on their own systems (lab-windows-install.yml and lab-macos.yml). |
| R20 | Low | 4021 | OmnuvView uses the selected instance's stream_app for direct Play. It opens the separate app grid when the user chooses an app or Core has supplied no app. The older single-entry-grid finding has been superseded. |
| R21 | Medium | 4031 | The tray, residency, estate and local status are implemented. The widget definition of done includes first install, browser approval, closing the window and connecting from the Windows tray. This needs lab-client-journey.yml and a prepared streaming target. |
| R22 | Medium | 4115 | The terminal build needs a macOS SDK, Rust target and native run. omnuv owns docs/lab-macos.md and release-runner policy. An Atlas cross-compile would not establish a working native release download. |
| R23 | Medium | 4217 | The MSI staging script separates portable.dat, but standard Windows log selection still points at the temporary directory. Verify the installed log directory and portable behavior. |
| R24 | High | 4232 | Desktop and terminal sources use buyer routes. The terminal reads Core's price_per_hour. The deploy dialog combines quantities and rates already supplied by Core, as TODO 359 requires. No provider identity, rate-setting, placement or privileged route was found in the inspected client call sites. |
| R25 | Medium | 4331 | The buyer console owns createProject and selectProject in omnuv/src/console-buyer/src/routes/+page.svelte. The desktop receives no create response. Omnuv must carry the authenticated project selection into the device handoff for the requested no-second-lookup flow. |
| R26 | High | 4336 | The join flow compares scoped records. Verify the periodic refresh against authoritative per-device revocation before claiming reconciliation. |
| R27 | High | 4372 | tunnel/ipc.go accepts membership, peer, port-mapping and tunnel lifecycle verbs. The daemon supplies the library an overlay setup key or its local identity. The buyer token and authenticated Core requests stay in OmnuvSession. Windows process tokens in peer_windows.go authenticate the local pipe caller. |

## By area

Security concerns include tunnel ownership, settings isolation, bearer-token custody and revocation. Correctness concerns include error classification, imports and packaging. MTU and stream packet sizing affect performance. The change budget must admit the required audit report without admitting unrelated files.

## Overall verdict

Request changes. The installer and standalone network commands can disrupt an unrelated device network.

## Confidence

High for exercised local paths. Native platform behavior requires the named rigs. The Linux session-test script resolves a fixed sibling checkout, accepts only a test-name filter, and writes renders to the omnuv repository. It cannot target this worktree as supplied.

## Baseline verification

```sh
source "$HOME/.cache/claude-build/fix-20261130-1304-client/env"
app/omnuv/test/checks.sh
```

33 stages on Atlas, exit 0. Local adapters used the cached upstream/master, the cached PowerShell test image and the pinned Go image on host networking. Pulls and remote Go/Cargo resolution were disabled. External curl requests were directed to a closed loopback port. The optional upstream-download check skipped. Terminal passed 8/8. Local pinned submodule checkouts supplied the build inputs.
