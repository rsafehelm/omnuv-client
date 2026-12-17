package main

import (
	_ "embed"
	"encoding/base64"
	"encoding/binary"
	"encoding/json"
	"fmt"
	"log"
	"strings"
	"sync/atomic"
	"time"
	"unicode/utf16"
)

// The rule's name, held as well as created: the installers make the same rule
// by this name (wix/Omnuv/Product.wxs, packaging/connect/nsis), so the daemon
// replaces theirs rather than adding a second.
const firewallRule = "Omnuv private network"

// What the daemon asks of Windows Firewall at every start (firewall.ps1, which
// says what it does). Platform-neutral here so its reading and its fallback
// are tested on every system; main_windows.go is what runs it.
//
//go:embed firewall.ps1
var firewallScript string

// The script's one line.
type firewallReading struct {
	Rule          string            `json:"rule"`
	Repaired      []string          `json:"repaired"`
	Copies        int               `json:"copies"`
	RemovedBlocks []string          `json:"removed_blocks"`
	Blocks        []firewallBlock   `json:"blocks"`
	Profiles      []firewallProfile `json:"profiles"`
	Errors        []string          `json:"errors"`
}

type firewallBlock struct {
	Name   string `json:"name"`
	Source string `json:"source"`
}

type firewallProfile struct {
	Name         string `json:"name"`
	Active       bool   `json:"active"`
	Enabled      string `json:"enabled"`
	InboundRules string `json:"inbound_rules"`
	LocalRules   string `json:"local_rules"`
}

// What the daemon makes of it: logged, and kept for `firewall-v1`.
//
// **Overrides are what still sends this machine's peers through a relay**
// with the rule in place. Nil when they could not be read, which is not the
// same answer as none: `read` says which.
type firewallVerdict struct {
	CheckedAt     time.Time `json:"checked_at"`
	Via           string    `json:"via"`
	Rule          string    `json:"rule"`
	Repaired      []string  `json:"repaired,omitempty"`
	RemovedBlocks []string  `json:"removed_blocks,omitempty"`
	Read          bool      `json:"read"`
	Overrides     []string  `json:"overrides"`
	Errors        []string  `json:"errors,omitempty"`
}

// The last verdict, for `firewall-v1`; nil until the firewall was asked, and
// on a system that has none of this.
var lastFirewall atomic.Pointer[firewallVerdict]

// How the script and netsh are run: exec on Windows, a stand-in in tests.
type (
	firewallScriptRunner func(script, exe string) ([]byte, error)
	netshRunner          func(args ...string) ([]byte, error)
)

// convergeFirewall puts the rule right and reads what overrides it.
//
// **Never fatal, and never without a rule.** When the script cannot run or
// cannot make the rule, netsh makes it the way the daemon always has: delete
// by name, then add, which needs no reading of netsh's translated text. What
// overrides the rule is then unknown, and the verdict says so.
func convergeFirewall(script firewallScriptRunner, netsh netshRunner, exe string, now time.Time) firewallVerdict {
	v := firewallVerdict{CheckedAt: now.UTC(), Via: "powershell"}
	raw, err := script(firewallScript, exe)
	reading, perr := parseFirewallReading(raw)
	switch {
	case err != nil:
		v.Errors = append(v.Errors, fmt.Sprintf("the firewall script did not run: %v", err))
	case perr != nil:
		v.Errors = append(v.Errors, perr.Error())
	default:
		v.Rule, v.Repaired, v.RemovedBlocks = reading.Rule, reading.Repaired, reading.RemovedBlocks
		v.Errors = append(v.Errors, reading.Errors...)
		// A step that failed leaves its part unread: an override missed is
		// the expensive direction, so a partial reading is not a reading.
		if !hasStep(reading.Errors, "policy blocks") && !hasStep(reading.Errors, "profiles") {
			v.Read = true
			v.Overrides = firewallOverrides(reading)
		}
	}

	if v.Rule == "" {
		v.Via = "netsh"
		_, _ = netsh("advfirewall", "firewall", "delete", "rule", "name="+firewallRule)
		out, err := netsh("advfirewall", "firewall", "add", "rule",
			"name="+firewallRule, "dir=in", "action=allow",
			"program="+exe, "enable=yes", "profile=any")
		if err != nil {
			// "Requires elevation" and "already exists" are different
			// problems, and only one of them is ours.
			v.Rule = "failed"
			v.Errors = append(v.Errors, fmt.Sprintf("netsh could not allow inbound to %s: %v: %s",
				exe, err, strings.TrimSpace(string(out))))
		} else {
			v.Rule = "made"
		}
	}

	logFirewall(v, exe)
	return v
}

// The script's line is the last one that is a JSON object: PowerShell may
// print a warning first, and the line is never split.
func parseFirewallReading(raw []byte) (firewallReading, error) {
	var reading firewallReading
	lines := strings.Split(strings.TrimSpace(string(raw)), "\n")
	for i := len(lines) - 1; i >= 0; i-- {
		line := strings.TrimSpace(lines[i])
		if !strings.HasPrefix(line, "{") {
			continue
		}
		if err := json.Unmarshal([]byte(line), &reading); err != nil {
			return reading, fmt.Errorf("the firewall script's answer is not its JSON: %v", err)
		}
		return reading, nil
	}
	return reading, fmt.Errorf("the firewall script answered nothing: %q", truncate(string(raw), 200))
}

func hasStep(errors []string, step string) bool {
	for _, e := range errors {
		if strings.HasPrefix(e, step+": ") {
			return true
		}
	}
	return false
}

// What still stops a peer reaching this daemon directly, in words a person
// can act on. Only an active profile counts: a setting on a network this
// machine is not on blocks nothing now.
func firewallOverrides(r firewallReading) []string {
	overrides := []string{}
	for _, b := range r.Blocks {
		overrides = append(overrides, fmt.Sprintf(
			"the block rule %q (%s) names this program, and a block wins over an allow", b.Name, b.Source))
	}
	for _, p := range r.Profiles {
		if !p.Active || p.Enabled == "False" {
			continue
		}
		if p.InboundRules == "False" {
			overrides = append(overrides, fmt.Sprintf(
				"the %s profile blocks all incoming connections, so no allow rule applies", p.Name))
		}
		if p.LocalRules == "False" {
			overrides = append(overrides, fmt.Sprintf(
				"the %s profile's policy ignores rules made on this machine, this one among them", p.Name))
		}
	}
	return overrides
}

func logFirewall(v firewallVerdict, exe string) {
	switch v.Rule {
	case "repaired":
		log.Printf("onv-tunnel: firewall: the rule for %s was off (%s) and is made again", exe, strings.Join(v.Repaired, ","))
	case "made", "kept":
		log.Printf("onv-tunnel: firewall: inbound allowed for %s (rule %s, by %s)", exe, v.Rule, v.Via)
	}
	for _, name := range v.RemovedBlocks {
		log.Printf("onv-tunnel: firewall: removed the block rule %q, which named this program", name)
	}
	for _, o := range v.Overrides {
		log.Printf("onv-tunnel: firewall: %s: peers will reach this machine through a relay", o)
	}
	for _, e := range v.Errors {
		log.Printf("onv-tunnel: firewall: %s", e)
	}
	if !v.Read {
		log.Printf("onv-tunnel: firewall: what overrides the rule is unknown")
	}
}

// `-EncodedCommand`'s form: UTF-16LE, base64. The script crosses no command
// line as text, so no quote in it is anyone's to parse.
func encodePowerShell(script string) string {
	units := utf16.Encode([]rune(script))
	buf := make([]byte, 2*len(units))
	for i, u := range units {
		binary.LittleEndian.PutUint16(buf[2*i:], u)
	}
	return base64.StdEncoding.EncodeToString(buf)
}

// The answer to `firewall-v1`.
func firewallAnswer() string {
	v := lastFirewall.Load()
	if v == nil {
		return "err the firewall has not been read on this system"
	}
	raw, err := json.Marshal(v)
	if err != nil {
		return "err firewall reading unavailable"
	}
	return string(raw)
}

func truncate(s string, n int) string {
	if len(s) <= n {
		return s
	}
	return s[:n] + "…"
}
