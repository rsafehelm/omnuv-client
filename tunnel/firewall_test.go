package main

import (
	"encoding/base64"
	"encoding/binary"
	"encoding/json"
	"errors"
	"reflect"
	"strings"
	"testing"
	"time"
	"unicode/utf16"
)

// The daemon's half of the firewall step: what it makes of the script's line,
// and the rule it still makes when the script cannot. The script itself is
// held to its promises by firewall_test.ps1, against stand-in cmdlets; the
// real firewall is the installer rig's (lab-windows-install.yml).

const testExe = `C:\Program Files\Omnuv\Tunnel\onvtunneld.exe`

type netshCalls struct {
	calls [][]string
	add   error
}

func (n *netshCalls) run(args ...string) ([]byte, error) {
	n.calls = append(n.calls, args)
	if len(args) > 2 && args[2] == "add" && n.add != nil {
		return []byte("The requested operation requires elevation."), n.add
	}
	return nil, nil
}

func answering(line string, err error) firewallScriptRunner {
	return func(script, exe string) ([]byte, error) { return []byte(line), err }
}

func reading(r firewallReading) string {
	raw, _ := json.Marshal(r)
	return string(raw)
}

var activeProfiles = []firewallProfile{
	{Name: "Domain", Active: false, Enabled: "True", InboundRules: "NotConfigured", LocalRules: "NotConfigured"},
	{Name: "Private", Active: true, Enabled: "True", InboundRules: "NotConfigured", LocalRules: "NotConfigured"},
	{Name: "Public", Active: false, Enabled: "True", InboundRules: "NotConfigured", LocalRules: "NotConfigured"},
}

func TestAKeptRuleWithNothingAgainstItIsAReadingOfNone(t *testing.T) {
	n := &netshCalls{}
	v := convergeFirewall(answering(reading(firewallReading{Rule: "kept", Copies: 1, Profiles: activeProfiles}), nil),
		n.run, testExe, time.Unix(0, 0))
	if v.Via != "powershell" || v.Rule != "kept" || !v.Read || v.Overrides == nil || len(v.Overrides) != 0 {
		t.Fatalf("a clean reading: %+v", v)
	}
	if len(n.calls) != 0 {
		t.Fatalf("netsh is the fallback, not a second pass: %v", n.calls)
	}
}

func TestWhatOverridesTheRuleIsNamed(t *testing.T) {
	r := firewallReading{
		Rule: "repaired", Repaired: []string{"enabled", "protocol"}, Copies: 2,
		RemovedBlocks: []string{"onvtunneld.exe"},
		Blocks:        []firewallBlock{{Name: "Block Omnuv", Source: "GroupPolicy"}},
		Profiles: []firewallProfile{
			// Active, every allow ignored: counts.
			{Name: "Public", Active: true, Enabled: "True", InboundRules: "False", LocalRules: "NotConfigured"},
			// Active, local rules ignored by policy: counts.
			{Name: "Domain", Active: true, Enabled: "True", InboundRules: "NotConfigured", LocalRules: "False"},
			// The same setting on a network this machine is not on: does not.
			{Name: "Private", Active: false, Enabled: "True", InboundRules: "False", LocalRules: "False"},
		},
	}
	v := convergeFirewall(answering(reading(r), nil), (&netshCalls{}).run, testExe, time.Unix(0, 0))
	if v.Rule != "repaired" || !reflect.DeepEqual(v.Repaired, []string{"enabled", "protocol"}) ||
		!reflect.DeepEqual(v.RemovedBlocks, []string{"onvtunneld.exe"}) {
		t.Fatalf("what was done is carried: %+v", v)
	}
	if len(v.Overrides) != 3 {
		t.Fatalf("three overrides, the inactive profile's not among them: %q", v.Overrides)
	}
	for i, want := range []string{`"Block Omnuv" (GroupPolicy)`, "Public profile blocks all incoming", "Domain profile's policy ignores"} {
		if !strings.Contains(v.Overrides[i], want) {
			t.Fatalf("override %d should say %q: %q", i, want, v.Overrides[i])
		}
	}
}

func TestAProfileWithTheFirewallOffOverridesNothing(t *testing.T) {
	r := firewallReading{Rule: "kept", Profiles: []firewallProfile{
		{Name: "Private", Active: true, Enabled: "False", InboundRules: "False", LocalRules: "False"},
	}}
	v := convergeFirewall(answering(reading(r), nil), (&netshCalls{}).run, testExe, time.Unix(0, 0))
	if !v.Read || len(v.Overrides) != 0 {
		t.Fatalf("a firewall that is off blocks nothing: %+v", v)
	}
}

// **Could not look and nothing is wrong are never the same answer.**
func TestAPartialReadingIsNotAReading(t *testing.T) {
	for _, step := range []string{"policy blocks", "profiles"} {
		r := firewallReading{Rule: "kept", Errors: []string{step + ": Access is denied."}}
		v := convergeFirewall(answering(reading(r), nil), (&netshCalls{}).run, testExe, time.Unix(0, 0))
		if v.Read || v.Overrides != nil {
			t.Fatalf("%s unread, yet a reading: %+v", step, v)
		}
		if !reflect.DeepEqual(v.Errors, r.Errors) {
			t.Fatalf("the step's own error is kept: %q", v.Errors)
		}
	}
}

func TestWithoutTheScriptNetshStillMakesTheRule(t *testing.T) {
	for what, run := range map[string]firewallScriptRunner{
		"did not run":         answering("", errors.New("exit status 1")),
		"answered no JSON":    answering("Get-NetFirewallRule : not recognised", nil),
		"could not make rule": answering(reading(firewallReading{Errors: []string{"rule: Access is denied."}, Profiles: activeProfiles}), nil),
	} {
		n := &netshCalls{}
		v := convergeFirewall(run, n.run, testExe, time.Unix(0, 0))
		want := [][]string{
			{"advfirewall", "firewall", "delete", "rule", "name=" + firewallRule},
			{"advfirewall", "firewall", "add", "rule", "name=" + firewallRule, "dir=in", "action=allow",
				"program=" + testExe, "enable=yes", "profile=any"},
		}
		if !reflect.DeepEqual(n.calls, want) {
			t.Fatalf("%s: netsh deletes by name, then adds: %q", what, n.calls)
		}
		if v.Via != "netsh" || v.Rule != "made" || len(v.Errors) == 0 {
			t.Fatalf("%s: %+v", what, v)
		}
		// Only the script that ran to its end read anything.
		if v.Read != (what == "could not make rule") {
			t.Fatalf("%s: read=%t", what, v.Read)
		}
	}
}

func TestARuleNobodyCouldMakeSaysWhy(t *testing.T) {
	n := &netshCalls{add: errors.New("exit status 1")}
	v := convergeFirewall(answering("", errors.New("exit status 1")), n.run, testExe, time.Unix(0, 0))
	if v.Rule != "failed" || !strings.Contains(strings.Join(v.Errors, "|"), "requires elevation") {
		t.Fatalf("the refusal's own words: %+v", v)
	}
}

func TestTheLineIsFoundAfterAWarning(t *testing.T) {
	r, err := parseFirewallReading([]byte("WARNING: something\r\n" + reading(firewallReading{Rule: "made"}) + "\r\n"))
	if err != nil || r.Rule != "made" {
		t.Fatalf("%v %+v", err, r)
	}
}

// The script travels as -EncodedCommand, and the program beside it in the
// environment: nothing in either is parsed by a shell.
func TestTheScriptIsSentWhole(t *testing.T) {
	raw, err := base64.StdEncoding.DecodeString(encodePowerShell(firewallScript))
	if err != nil || len(raw)%2 != 0 {
		t.Fatalf("not UTF-16LE base64: %v", err)
	}
	units := make([]uint16, len(raw)/2)
	for i := range units {
		units[i] = binary.LittleEndian.Uint16(raw[2*i:])
	}
	if string(utf16.Decode(units)) != firewallScript {
		t.Fatal("the script does not survive its encoding")
	}
	if !strings.Contains(firewallScript, "'"+firewallRule+"'") {
		t.Fatal("the script and the daemon name different rules")
	}
	if !strings.Contains(firewallScript, "$env:ONV_TUNNEL_EXE") {
		t.Fatal("the script must take the program from its environment")
	}
}

func TestTheVerdictIsTheOwnersToRead(t *testing.T) {
	lastFirewall.Store(nil)
	tn := &tunnel{state: stateStopped, dir: t.TempDir()}
	if got := answer(tn, "firewall-v1"); !strings.HasPrefix(got, "err ") {
		t.Fatalf("nothing read yet is an error, not an empty reading: %q", got)
	}
	v := firewallVerdict{Via: "powershell", Rule: "kept", Read: true, Overrides: []string{}}
	lastFirewall.Store(&v)
	defer lastFirewall.Store(nil)
	var back firewallVerdict
	if err := json.Unmarshal([]byte(answer(tn, "firewall-v1")), &back); err != nil || back.Rule != "kept" || !back.Read {
		t.Fatalf("%v %+v", err, back)
	}
	if got := answer(tn, "firewall-v1 extra"); !strings.HasPrefix(got, "err ") {
		t.Fatalf("firewall-v1 takes nothing: %q", got)
	}
}
