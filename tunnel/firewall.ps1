# What the tunnel asks of Windows Firewall at every start, as SYSTEM, before it
# joins (firewall.go runs it, embedded). One JSON line on stdout, read by the
# daemon; nothing else here is printed.
#
#   1. Its inbound rule, `Omnuv private network`: made when absent; when
#      present, held to its whole shape (enabled, inbound, allow, this program,
#      every protocol, profile, address, interface and service, no IPsec), and
#      made again when any of that is off. A disabled rule used to be left as
#      it was: the daemon checked only that a rule by that name named it.
#   2. Inbound block rules naming this program, in the machine's own store,
#      are removed (the operator, 17 December 2026). A block wins over an
#      allow, and Windows makes one when somebody dismisses its prompt for a
#      program that listens.
#   3. What still stops a peer reaching it is read and not changed: block
#      rules for this program from policy, and an active profile that ignores
#      allow rules ("Block all incoming connections") or the machine's own
#      rules (a domain's policy).
#
# **Asked of the firewall's own objects**, never of netsh's printed text,
# which Windows translates. Every enum is turned into its name before it is
# written: Windows PowerShell 5.1 writes an enum as a number.
#
# The program arrives in ONV_TUNNEL_EXE, never in this script's text. Each
# step has its own catch, so a refusal in one (no elevation, when the daemon
# is run by hand) still lets the others read.

$ErrorActionPreference = 'Stop'
$exe  = $env:ONV_TUNNEL_EXE
$name = 'Omnuv private network'
$out  = [ordered]@{
    rule           = ''
    repaired       = @()
    copies         = 0
    removed_blocks = @()
    blocks         = @()
    profiles       = @()
    errors         = @()
}

# A rule may name the program with an environment variable, and in any case.
function Test-OurProgram([string] $program) {
    if (-not $program) { return $false }
    return ([Environment]::ExpandEnvironmentVariables($program).Trim() -ieq $exe)
}

function New-OurRule {
    New-NetFirewallRule -DisplayName $name -Direction Inbound -Action Allow `
        -Program $exe -Profile Any -Enabled True | Out-Null
}

try {
    if (-not $exe) { throw 'ONV_TUNNEL_EXE is empty' }
    $mine = @(Get-NetFirewallRule -DisplayName $name -PolicyStore PersistentStore -ErrorAction SilentlyContinue)
    $out.copies = $mine.Count
    if ($mine.Count -eq 0) {
        New-OurRule
        $out.rule = 'made'
    }
    else {
        $keep = $mine[0]
        $off = @()
        if ("$($keep.Enabled)" -ne 'True') { $off += 'enabled' }
        if ("$($keep.Direction)" -ne 'Inbound') { $off += 'direction' }
        if ("$($keep.Action)" -ne 'Allow') { $off += 'action' }
        if (@('Any', 'Domain, Private, Public') -notcontains "$($keep.Profile)") { $off += 'profile' }
        if (-not (Test-OurProgram ($keep | Get-NetFirewallApplicationFilter).Program)) { $off += 'program' }
        if ("$(($keep | Get-NetFirewallPortFilter).Protocol)" -ne 'Any') { $off += 'protocol' }
        $address = $keep | Get-NetFirewallAddressFilter
        if ("$($address.LocalAddress)" -ne 'Any' -or "$($address.RemoteAddress)" -ne 'Any') { $off += 'address' }
        if ("$(($keep | Get-NetFirewallInterfaceTypeFilter).InterfaceType)" -ne 'Any') { $off += 'interface' }
        if ("$(($keep | Get-NetFirewallServiceFilter).Service)" -ne 'Any') { $off += 'service' }
        $security = $keep | Get-NetFirewallSecurityFilter
        if ("$($security.Authentication)" -ne 'NotRequired' -or "$($security.Encryption)" -ne 'NotRequired') { $off += 'security' }

        if ($off.Count -gt 0 -or $mine.Count -gt 1) {
            # **Made again rather than set.** One call that makes a rule is
            # the call that was proved; setting every filter back to Any is a
            # dozen, and a port left on a rule turned to every protocol is
            # refused halfway.
            $mine | Remove-NetFirewallRule
            New-OurRule
            $out.rule = 'repaired'
            $out.repaired = $off
        }
        else {
            $out.rule = 'kept'
        }
    }
}
catch { $out.errors += "rule: $($_.Exception.Message)" }

try {
    $ours = @(Get-NetFirewallApplicationFilter -PolicyStore PersistentStore -ErrorAction SilentlyContinue |
              Where-Object { Test-OurProgram $_.Program })
    foreach ($filter in $ours) {
        $rule = $filter | Get-NetFirewallRule
        if ("$($rule.Direction)" -eq 'Inbound' -and "$($rule.Action)" -eq 'Block') {
            $rule | Remove-NetFirewallRule
            $out.removed_blocks += "$($rule.DisplayName)"
        }
    }
}
catch { $out.errors += "blocks: $($_.Exception.Message)" }

try {
    # The active store holds what is in force: the machine's rules and a
    # domain's, which this cannot remove and says it cannot.
    $ours = @(Get-NetFirewallApplicationFilter -PolicyStore ActiveStore -ErrorAction SilentlyContinue |
              Where-Object { Test-OurProgram $_.Program })
    foreach ($filter in $ours) {
        $rule = $filter | Get-NetFirewallRule
        if ("$($rule.Direction)" -eq 'Inbound' -and "$($rule.Action)" -eq 'Block' -and "$($rule.Enabled)" -eq 'True') {
            $out.blocks += [ordered]@{ name = "$($rule.DisplayName)"; source = "$($rule.PolicyStoreSourceType)" }
        }
    }
}
catch { $out.errors += "policy blocks: $($_.Exception.Message)" }

try {
    $active = @(Get-NetConnectionProfile -ErrorAction SilentlyContinue | ForEach-Object {
        $category = "$($_.NetworkCategory)"
        if ($category -eq 'DomainAuthenticated') { 'Domain' } else { $category }
    })
    foreach ($fw in @(Get-NetFirewallProfile -PolicyStore ActiveStore)) {
        $out.profiles += [ordered]@{
            name          = "$($fw.Name)"
            active        = ($active -contains "$($fw.Name)")
            enabled       = "$($fw.Enabled)"
            inbound_rules = "$($fw.AllowInboundRules)"
            local_rules   = "$($fw.AllowLocalFirewallRules)"
        }
    }
}
catch { $out.errors += "profiles: $($_.Exception.Message)" }

$out | ConvertTo-Json -Compress -Depth 4
