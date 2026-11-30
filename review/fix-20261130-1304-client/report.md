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

34 stage headings on Atlas, exit 0. Local adapters used the cached upstream/master, the cached PowerShell test image and the pinned Go image on host networking. Pulls and remote Go/Cargo resolution were disabled. External curl requests were directed to a closed loopback port. The optional upstream-download check skipped. Terminal passed 8/8. Local pinned submodule checkouts supplied the build inputs.

## Fix log

Four items are fixed, sixteen remain open and seven are disputed. Nine commits change the client, packaging or tests. Five of those nine deliver a local repair with outstanding acceptance. The other eighteen commits record the item-level disposition. The Linux package test used a disposable foreign executable that records invocation. Its presence stopped dpkg before it unpacked the Omnuv daemon. The sentinel stayed untouched. Removing the fixture allowed the same package to unpack.

| Finding | TODO line | Outcome | Commit | Proof or remaining work |
|---|---:|---|---|---|
| R1 | 425 | Not fixed: needs a rig run | 9ce24437 | Linux, macOS, MSI and NSIS now check before installation changes. Linux package, executable and process fixtures and the full 0.2.9 deb passed. The old Linux and macOS checks accepted foreign installations. The Windows WMI fixture detects the exact service/process and accepts the nearby names. A changed process query failed. Run lab-windows-msi.yml, lab-windows-install.yml and lab-macos-connect-pkg.yml with a foreign installation and on a clean system. |
| R2 | 426 | Not fixed: needs a rig run | 593c50bb | Enrol, join, status and leave require the packaged client. With the old shell handler the foreign sentinel was invoked. The repaired handler refused every unbundled operation and the packaged stand-in still worked. PowerShell uses the client. Native package acceptance remains in lab-macos-connect-pkg.yml and lab-windows-install.yml. |
| R3 | 504 | Not fixed: needs a rig run | 5c2ae547 | The Go factory receives MTU 1240 on device start. The old factory options failed TestDeviceUsesMeasuredMTU. Built daemon binaries for Linux, Windows and macOS on amd64 and arm64, and the Linux desktop package. Rebuild and exercise the native desktop artifacts in lab-windows-build.yml and lab-macos.yml. |
| R4 | 296 | Fixed | a4efb9e5 | The client gate scans desktop QML imports against modules in the Windows MSI and registered internal modules. The current tree passed and adding an import of QtCore failed with its source path. Module inventory came from local dist/Omnuv.msi, SHA-256 d62ff5e413b9de5bb6715171edb3b0197d7f6771d9ac6a5942b8532718fd99d7. |
| R5 | 388 | Fixed | 95954a82 | Go recognizes the management server's spent-key response and preserves its cause. The desktop shows an actionable explanation for both error paths. Restoring the old classifiers broke the Go and Qt tests. Unrelated NotFound and similar error text keep their original handling. |
| R6 | 390 | Disputed | 2ce1d6bc | Shipped machine-mode join and the guest evidence are already recorded at TODO 383. |
| R7 | 1186 | Not fixed: needs a rig run | 7e04b719 | Run lab-windows-install.yml with the two accounts for key confirmation, file protection and sign-out revocation. |
| R8 | 1213 | Not fixed: needs a rig run | ef1b245b | Verify the installed MSI launches the handler on a real scheme click in lab-windows-msi.yml and lab-windows-install.yml. |
| R9 | 1376 | Fixed | 635abe66 | The legacy stream link launches the packaged client. The missing-client fixture caught the old Moonlight invocation. The matching packaged-client fixture passed. Removed the obsolete wrapper-only Debian Flatpak recommendation. |
| R10 | 2114 | Not fixed: needs omnuv and a rig run | 2e7f5cb3 | Supply the arranged account, estate, endpoint and usage to lab-windows-drive.yml and exercise N4–N5. |
| R11 | 2132 | Fixed | 64b72cc6 | QSettings follows the credential test directory, including portable launch. Two scoped profiles and an ordinary settings store stay separate. The old initialization exposed the ordinary account in the first test scope. |
| R12 | 2866 | Not fixed: needs a rig run | 147bf804 | Run lab-gaming-rig.yml and measure the guest stream payload on the negotiated path. The local NIC MTU cannot establish the end-to-end stream size. |
| R13 | 3317 | Disputed | 8b7f2f47 | All constituent buyer access items have already passed in the pinned queue. |
| R14 | 3689 | Disputed | db91f010 | Certificate-first pairing shipped and completed Linux and Windows streams at TODO 592. |
| R15 | 3949 | Not fixed: needs omnuv | f3beeb02 | The console must authenticate and issue the scoped downloadable profile under a defined file contract. |
| R16 | 3951 | Not fixed: needs omnuv | ef02bc99 | Requires the R15 console file and format before desktop file associations and package acceptance can be verified. |
| R17 | 3956 | Not fixed: needs release channels | 31e35b96 | Publish the terminal to the authorized downloads, tap and Windows channel. The build and tests already exist. |
| R18 | 3967 | Disputed | db6883fc | The later certificate-first decision covers the normal flow. The existing fallback submits the one-time login/PIN through the client. |
| R19 | 4009 | Not fixed: needs a rig run | f77cc671 | Launch the specified original artifacts on Windows and macOS using lab-windows-install.yml and lab-macos.yml. |
| R20 | 4021 | Disputed | c563e1de | The default Play action already launches the Core-selected stream application directly. |
| R21 | 4031 | Not fixed: needs a rig run | 4c94673e | Run lab-client-journey.yml with a Windows install, browser approval, resident tray and prepared streaming target. |
| R22 | 4115 | Not fixed: needs omnuv and a native runner | 3d7046c3 | Establish the macOS terminal release runner, SDK and published download in the release repository. |
| R23 | 4217 | Not fixed: needs a rig run | a0646d8e | Installed Windows logs use local app data. Portable logs remain with the portable client. A mutation returning the temporary directory failed the Qt path test. Verify the installed log and diagnostic export using lab-windows-install.yml. |
| R24 | 4232 | Disputed | 14454aad | The call-site audit found buyer-scoped APIs and Core-supplied rates. The local display estimate is required by TODO 359. |
| R25 | 4331 | Not fixed: needs omnuv | 1259f0e3 | The console owns project creation. Pass its authenticated selection in the console-to-device handoff to support immediate project selection. |
| R26 | 4336 | Not fixed: needs omnuv | e8ecaaf5 | Background refresh stops the same verified local membership when a complete successful Core listing omits it. Seven response and identity fixtures passed, including malformed and forbidden replies. Restoring the old refresh failed the revoked-device case. Omnuv must expose an authorized per-device answer when the old network list is inaccessible before the client can distinguish revocation from a move in that case. |
| R27 | 4372 | Disputed | 313ba8a4 | The buyer token stays in the app. The tunnel IPC and daemon use a setup key, local identity and authenticated local caller. |

The only dependency metadata change removed the obsolete wrapper-only Flatpak recommendation in R9. Dependency versions stayed pinned.

## Verification record

Atlas ran the baseline and final gates, the Qt build and the disposable Debian package tests. All native OS evidence in the Findings section predates this run. No rig, site or real NetBird took part.

| UTC start | Duration or endpoint | Stage | Result |
|---|---|---|---|
| 13:06:11 | 43 s | Baseline client checks at a0d7acd5 | Exit 0, 34 stage headings. |
| 13:08:48 | 13:32:03 | Audit, repairs, focused tests and per-item dispositions | Nine local repairs, including deliberately failing controls. R3 produced six daemon binaries. |
| 13:25:09 | 13:25:59 | Worktree Qt build, lint, session and credential suites | QML lint passed. Session 137/137 in 29.843 s. Credentials 12/12 in 79 ms. |
| 13:32:12 | 21 s | Full client checks at 313ba8a4 | Exit 0, 35 stage headings. The additional stage checks the Windows QML import inventory. The terminal suite passed 8/8. |
| 13:33:23 | 46 s | Rebuild, stage and unpack the complete Linux deb | 49 libraries and 45 plugins. Foreign-binary refusal left the system untouched. Clean unpack installed both executables. |

The supplied session-test.sh resolves a fixed sibling source, build volume and render destination. Its one positional argument filters tests. For this run the inner recipe read this worktree at /src, used a private copy of the cached build tree and wrote renderings under the run cache. It used the same Qt 6.11.2 toolchain and eight parallel make jobs. Loopback fixture hosts supplied all replies. The Windows package itself was inspected offline.

Commands below ran from the client worktree on Atlas. The run cache retains the exact wrapper scripts, package commands, compiler output, command logs and negative-control logs.

```sh
cd /home/rmartins/orca/workspaces/omnuv-client/fix-20261130-1304-client
source "$HOME/.cache/claude-build/fix-20261130-1304-client/env"
app/omnuv/test/checks.sh
"$sc/session-run"
"$sc/prove-deb"
git diff --check a0d7acd5
```

The environment adapters use the previously cached upstream/master at 990229fbb8bd31348adb773c1a3f0a624145cb1d, the local PowerShell test image and offline Go/Cargo inputs. The ordinary remote freshness/download probes therefore have no online result. Build caches and TMPDIR were disk-backed. All run containers used host networking and automatic removal.

### Timed repeat of the final gate

The final gate also passed with a timestamp on each stage heading. Durations below measure elapsed time from one heading to the next. Shell sign-in against the stand-in Core was the slowest stage at 3.61 s. The full package proof took 46 s separately.

```sh
app/omnuv/test/checks.sh 2>&1 | python3 "$sc/time-gate.py" "$sc/gate-times.md" > "$sc/gate-timed.log"
```

| UTC start | Seconds | Stage |
|---|---:|---|
| 13:38:04 | 0.00 | The submodules are checked out |
| 13:38:04 | 0.06 | Compare against the upstream base |
| 13:38:04 | 0.05 | QML imports exist in the Windows package |
| 13:38:04 | 0.01 | Only the command-line actions write to stdout |
| 13:38:04 | 0.02 | Icons are named, and durations collapse |
| 13:38:04 | 0.04 | Every connection stage has a sentence |
| 13:38:04 | 0.01 | A buyer is never shown an error code |
| 13:38:04 | 0.01 | The command line opens our segue |
| 13:38:04 | 0.01 | The segue reports the sentence it rendered |
| 13:38:04 | 0.01 | The stream credential never reaches a log or a setting |
| 13:38:04 | 0.02 | The launch ladder matches the console's |
| 13:38:04 | 0.02 | The stream mark's colours match Theme's |
| 13:38:04 | 0.02 | Material's accent is Theme's |
| 13:38:04 | 0.02 | An unknown reading is never a zero |
| 13:38:04 | 0.02 | The stream thresholds still derive the lab's numbers |
| 13:38:04 | 0.02 | The in-stream text stays inside the overlay font |
| 13:38:04 | 0.06 | The tray icon never claims health it was not given |
| 13:38:04 | 0.03 | The tray, the card and Theme group Core's words the same way |
| 13:38:04 | 1.99 | The stream quality ladder, run |
| 13:38:06 | 0.06 | The estate's words, run |
| 13:38:06 | 0.05 | Stream settings' frame rates, run |
| 13:38:06 | 0.03 | The shipped fonts are the ones app/omnuv/fonts/README.md pins |
| 13:38:06 | 0.57 | Shell handler (Linux and macOS) |
| 13:38:07 | 3.61 | Shell sign-in against a stand-in Core |
| 13:38:10 | 2.68 | Shell enrol names where a key leads before spending it |
| 13:38:13 | 0.15 | The .deb refuses in words where netbird already holds the network |
| 13:38:13 | 0.10 | The .deb records whoever installed it as the tunnel's owner |
| 13:38:13 | 0.12 | The macOS package records whoever installed it as the tunnel's owner |
| 13:38:13 | 2.29 | The Windows installers record the person at the desk as the tunnel's owner |
| 13:38:16 | 0.84 | PowerShell handler (Windows) |
| 13:38:17 | 2.95 | PowerShell enrol names where a key leads before spending it |
| 13:38:20 | 0.97 | Test (Linux) |
| 13:38:21 | 0.96 | Vet the Windows and macOS builds |
| 13:38:21 | 2.69 | The machine-mode install script, under pwsh |
| 13:38:24 | 0.13 | Test |

The baseline stage count was initially transcribed as 33. Counting the actual baseline.log headings gives 34. The baseline start and end were read from the dispatch record and log timestamps because the baseline lacked separate clock files. The intentional failing controls for R1–R5, R9, R11, R23 and R26 are retained under the run cache as R*-negative.log. A focused R26 polling check initially had no completed fixture result. The completed negative run failed on the expected missing device-list request, and the repaired suite subsequently passed all seven cases.

The Codex session record through 13:40:49 UTC gives 2146.6 s elapsed since the request, 37.6 s waiting for tool returns and 2108.9 s between tool calls or replies. The last figure includes harness scheduling and is a floor through the reporting cutoff. Asynchronous builds overlap that time. The complete timestamped command inputs and returned diagnostics are in the local Codex dispatch record at `/home/rmartins/.codex/sessions/2026/11/30/rollout-2026-11-30T13-04-59-01a22c8f-01b9-7812-893b-6882e9c88919.jsonl`.
