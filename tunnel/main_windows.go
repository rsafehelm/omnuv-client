package main

import (
	"context"
	"fmt"
	"log"
	"net"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"time"

	"github.com/Microsoft/go-winio"
	"golang.org/x/sys/windows/svc"
)

// Everything the marketplace creates carries `onv`, including this.
const serviceName = "OnvTunnel"

func socketName() string { return `\\.\pipe\onv-tunnel` }

// Machine-wide, because the tunnel is. The service runs as LocalSystem, whose
// %APPDATA% is inside a system profile nobody can find, and the identity here
// belongs to the machine rather than to whoever happens to be logged in.
func configDir() string {
	base := os.Getenv("ProgramData")
	if base == "" {
		base = `C:\ProgramData`
	}
	return filepath.Join(base, "onv", "tunnel")
}

// **Who may speak to it**, in SDDL: Administrators get everything,
// authenticated users get read and write. The desktop client runs as the
// person who is logged in, and it has to be able to ask for a join — see the
// note on `serve` for what that means and does not mean.
const pipeSecurity = "D:P(A;;GA;;;BA)(A;;GA;;;SY)(A;;GRGW;;;AU)"

func listen() (net.Listener, error) {
	return winio.ListenPipe(socketName(), &winio.PipeConfig{
		SecurityDescriptor: pipeSecurity,
		MessageMode:        false,
	})
}

type handler struct{ t *tunnel }

// The Service Control Manager's side of the contract. Stop and Shutdown take
// the tunnel down; everything else is accepted and ignored, which is what the
// SCM expects.
func (h handler) Execute(_ []string, r <-chan svc.ChangeRequest, s chan<- svc.Status) (bool, uint32) {
	const accepted = svc.AcceptStop | svc.AcceptShutdown
	s <- svc.Status{State: svc.StartPending}

	// **Resume at start, so a machine that has joined before is on its
	// network before anyone logs in.** It creates nothing: with no key, the
	// library is given the identity already on disk, and with no identity it
	// refuses rather than enrolling. In machine mode, the loop that waits for
	// the first-boot drive's join file (machine.go).
	h.t.begin()
	go func() {
		if err := serve(h.t); err != nil {
			log.Printf("onv-tunnel: serve: %v", err)
		}
	}()

	s <- svc.Status{State: svc.Running, Accepts: accepted}
	for c := range r {
		switch c.Cmd {
		case svc.Interrogate:
			s <- c.CurrentStatus
		case svc.Stop, svc.Shutdown:
			s <- svc.Status{State: svc.StopPending}
			_ = h.t.stop()
			return false, 0
		}
	}
	return false, 0
}

// ensureFirewallRule lets peers reach this daemon.
//
// **Why the tunnel needs one when the client already has one.** The installer
// creates a firewall exception for `OmnuvClient.exe`, which streams — but ICE
// is done by *this* process. With no rule for it and all three profiles on,
// inbound UDP to the tunnel is dropped, every connectivity check times out,
// and the peers fall back to a relay. Measured on 16 September: a buyer's
// stream ran at 60 fps through a server in another country while both
// machines sat in the same city.
//
// **Scoped by program, never by port.** The library picks its own port and may
// pick a different one tomorrow; a rule naming the binary covers whatever it
// binds, and needs no adjustment when it changes.
//
// **Held at every start, whole** (17 December 2026). The rule is made when
// absent and made again when anything about it is off, a disabled one
// included; block rules naming this program are removed, since a block wins
// over an allow; and what this cannot change — a domain's block rule, "Block
// all incoming connections", a policy that ignores local rules — is logged
// and kept for `firewall-v1`, because a peer that relays for one of those
// shows nothing wrong anywhere else (firewall.go, firewall.ps1).
//
// Never fatal. Changing the firewall needs elevation, and this daemon is run by
// hand on a lab rig as an ordinary user; a tunnel that refuses to start for want
// of a firewall rule is worse than one that starts and says it could not.
func ensureFirewallRule() {
	exe, err := os.Executable()
	if err != nil {
		log.Printf("onv-tunnel: firewall: cannot find my own path: %v", err)
		return
	}
	v := convergeFirewall(runFirewallScript, runNetsh, exe, time.Now())
	lastFirewall.Store(&v)
}

// Windows' own copies, by path: the service runs as LocalSystem, and a program
// found on PATH is whichever came first there.
func systemProgram(rel string) string {
	root := os.Getenv("SystemRoot")
	if root == "" {
		root = `C:\Windows`
	}
	return filepath.Join(root, rel)
}

// Bounded: a firewall that does not answer must not keep the tunnel from
// joining. A minute is unmeasured; the script reads every rule's program
// twice, which takes seconds on a machine with a few hundred rules.
func runFirewallScript(script, exe string) ([]byte, error) {
	ctx, cancel := context.WithTimeout(context.Background(), time.Minute)
	defer cancel()
	cmd := exec.CommandContext(ctx, systemProgram(`System32\WindowsPowerShell\v1.0\powershell.exe`),
		"-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass",
		"-EncodedCommand", encodePowerShell(script))
	cmd.Env = append(os.Environ(), "ONV_TUNNEL_EXE="+exe)
	var stderr strings.Builder
	cmd.Stderr = &stderr
	out, err := cmd.Output()
	if err != nil {
		return out, fmt.Errorf("%v: %s", err, truncate(strings.TrimSpace(stderr.String()), 300))
	}
	return out, nil
}

func runNetsh(args ...string) ([]byte, error) {
	return exec.Command(systemProgram(`System32\netsh.exe`), args...).CombinedOutput()
}

func run(t *tunnel) error {
	// Before anything joins: a peer that comes up without this reaches its
	// peers through a relay, and nothing in the join reports that.
	ensureFirewallRule()

	// **Asked, not assumed.** The same binary is run by hand on the rig and by
	// the SCM in production, and calling svc.Run outside a service context
	// fails with an error that explains nothing.
	isService, err := svc.IsWindowsService()
	if err != nil {
		return err
	}
	if !isService {
		t.begin()
		return serve(t)
	}
	return svc.Run(serviceName, handler{t: t})
}
