# What firewall.ps1 does to a firewall, against stand-in cmdlets holding an
# invented one: rules in the machine's own store and a domain's, profiles, and
# the networks this machine is on. Fixtures, not Windows: they hold the
# script to its promises; whether Windows' own cmdlets behave as these do is
# the installer rig's to prove (lab-windows-install.yml).
# Run: pwsh -NoProfile -File tunnel/firewall_test.ps1
$here   = Split-Path -Parent $MyInvocation.MyCommand.Path
$script = Join-Path $here 'firewall.ps1'
$fail   = 0
$env:ProgramFiles = 'C:\Program Files'
$exe = 'C:\Program Files\Omnuv\Tunnel\onvtunneld.exe'
$other = 'C:\Program Files\Other\other.exe'

# ---- the stand-in firewall --------------------------------------------------
$global:rules = @()
$global:profiles = @()
$global:networks = @()
$global:elevated = $true
$global:next = 0

function global:Rule([hashtable] $p) {
    $global:next++
    $r = [pscustomobject]@{
        Name = "rule-$($global:next)"; DisplayName = ''; Enabled = 'True'; Direction = 'Inbound'
        Action = 'Allow'; Profile = 'Any'; Program = ''; Protocol = 'Any'; LocalAddress = 'Any'
        RemoteAddress = 'Any'; InterfaceType = 'Any'; Service = 'Any'; Authentication = 'NotRequired'
        Encryption = 'NotRequired'; PolicyStoreSourceType = 'Local'
    }
    foreach ($k in $p.Keys) { $r.$k = $p[$k] }
    $r
}
function global:InStore($store) {
    if ($store -eq 'PersistentStore') { @($global:rules | Where-Object { $_.PolicyStoreSourceType -eq 'Local' }) }
    else { @($global:rules) }
}
function global:Get-NetFirewallRule {
    [CmdletBinding()] param([string] $DisplayName, [string] $PolicyStore = 'PersistentStore',
        [Parameter(ValueFromPipeline = $true)] $AssociatedNetFirewallApplicationFilter)
    process {
        if ($AssociatedNetFirewallApplicationFilter) { return $AssociatedNetFirewallApplicationFilter.Rule }
        InStore $PolicyStore | Where-Object { $_.DisplayName -eq $DisplayName }
    }
}
function global:Get-NetFirewallApplicationFilter {
    [CmdletBinding()] param([string] $PolicyStore = 'PersistentStore', [Parameter(ValueFromPipeline = $true)] $Rule)
    process {
        $from = if ($Rule) { @($Rule) } else { InStore $PolicyStore }
        foreach ($r in $from) { [pscustomobject]@{ Program = $r.Program; Rule = $r } }
    }
}
function global:Get-NetFirewallPortFilter { param([Parameter(ValueFromPipeline = $true)] $Rule) process { [pscustomobject]@{ Protocol = $Rule.Protocol } } }
function global:Get-NetFirewallAddressFilter { param([Parameter(ValueFromPipeline = $true)] $Rule) process { [pscustomobject]@{ LocalAddress = $Rule.LocalAddress; RemoteAddress = $Rule.RemoteAddress } } }
function global:Get-NetFirewallInterfaceTypeFilter { param([Parameter(ValueFromPipeline = $true)] $Rule) process { [pscustomobject]@{ InterfaceType = $Rule.InterfaceType } } }
function global:Get-NetFirewallServiceFilter { param([Parameter(ValueFromPipeline = $true)] $Rule) process { [pscustomobject]@{ Service = $Rule.Service } } }
function global:Get-NetFirewallSecurityFilter { param([Parameter(ValueFromPipeline = $true)] $Rule) process { [pscustomobject]@{ Authentication = $Rule.Authentication; Encryption = $Rule.Encryption } } }
function global:New-NetFirewallRule {
    param($DisplayName, $Direction, $Action, $Program, $Profile, $Enabled)
    if (-not $global:elevated) { throw 'Access is denied.' }
    $global:rules += Rule @{ DisplayName = $DisplayName; Direction = $Direction; Action = $Action; Program = $Program; Profile = $Profile; Enabled = $Enabled }
}
function global:Remove-NetFirewallRule {
    param([Parameter(ValueFromPipeline = $true)] $Rule)
    process {
        if (-not $global:elevated) { throw 'Access is denied.' }
        if ($Rule.PolicyStoreSourceType -ne 'Local') { throw 'No MSFT_NetFirewallRule objects found' }
        $global:rules = @($global:rules | Where-Object { $_.Name -ne $Rule.Name })
    }
}
function global:Get-NetConnectionProfile { $global:networks | ForEach-Object { [pscustomobject]@{ NetworkCategory = $_ } } }
function global:Get-NetFirewallProfile { param($PolicyStore) $global:profiles }

function global:FwProfile([string] $name, [string] $inbound = 'NotConfigured', [string] $local = 'NotConfigured', [string] $enabled = 'True') {
    [pscustomobject]@{ Name = $name; Enabled = $enabled; AllowInboundRules = $inbound; AllowLocalFirewallRules = $local }
}

# ---- cases --------------------------------------------------------------------
function Run {
    $env:ONV_TUNNEL_EXE = $exe
    $lines = @(& $script)
    if ($lines.Count -ne 1) { throw "expected one line, got $($lines.Count): $lines" }
    $lines[0] | ConvertFrom-Json
}
function Reset {
    $global:rules = @(); $global:elevated = $true
    $global:profiles = @((FwProfile 'Domain'), (FwProfile 'Private'), (FwProfile 'Public'))
    $global:networks = @('Private')
}
function Ours { @($global:rules | Where-Object { $_.DisplayName -eq 'Omnuv private network' }) }
function Check([string] $what, [bool] $ok, $detail) {
    if ($ok) { "ok    $what" } else { "FAIL  ${what}: $($detail | ConvertTo-Json -Compress -Depth 4)"; $script:fail = 1 }
}

Reset
$r = Run
$o = Ours
Check 'no rule: one is made, whole' ($r.rule -eq 'made' -and $o.Count -eq 1 -and $o[0].Program -eq $exe -and
    $o[0].Enabled -eq 'True' -and $o[0].Direction -eq 'Inbound' -and $o[0].Action -eq 'Allow' -and $o[0].Profile -eq 'Any') $r

$before = $o[0].Name
$r = Run
Check 'a right rule is kept, not made again' ($r.rule -eq 'kept' -and (Ours).Count -eq 1 -and (Ours)[0].Name -eq $before -and $r.repaired.Count -eq 0) $r

foreach ($case in @(
        @{ what = 'disabled'; set = @{ Enabled = 'False' }; off = 'enabled' },
        @{ what = 'blocking'; set = @{ Action = 'Block' }; off = 'action' },
        @{ what = 'TCP only'; set = @{ Protocol = 'TCP' }; off = 'protocol' },
        @{ what = 'one profile'; set = @{ Profile = 'Domain' }; off = 'profile' },
        @{ what = 'another program'; set = @{ Program = $other }; off = 'program' },
        @{ what = 'the local subnet only'; set = @{ RemoteAddress = 'LocalSubnet' }; off = 'address' },
        @{ what = 'IPsec required'; set = @{ Authentication = 'Required' }; off = 'security' })) {
    Reset
    $fields = @{ DisplayName = 'Omnuv private network'; Program = $exe }
    foreach ($k in $case.set.Keys) { $fields[$k] = $case.set[$k] }
    $global:rules = @(Rule $fields)
    $r = Run
    $o = Ours
    Check "a rule $($case.what) is made again" ($r.rule -eq 'repaired' -and @($r.repaired) -contains $case.off -and $o.Count -eq 1 -and
        $o[0].Enabled -eq 'True' -and $o[0].Action -eq 'Allow' -and $o[0].Program -eq $exe -and $o[0].Protocol -eq 'Any' -and
        $o[0].Profile -eq 'Any' -and $o[0].RemoteAddress -eq 'Any' -and $o[0].Authentication -eq 'NotRequired') $r
}

Reset
$global:rules = @((Rule @{ DisplayName = 'Omnuv private network'; Program = $exe }), (Rule @{ DisplayName = 'Omnuv private network'; Program = $exe }))
$r = Run
Check 'two copies become one' ($r.rule -eq 'repaired' -and $r.copies -eq 2 -and (Ours).Count -eq 1) $r

# Windows' prompt names the program as it was started, in any case, and a
# rule may name it through a variable.
Reset
$global:rules = @(
    (Rule @{ DisplayName = 'onvtunneld.exe'; Program = '%ProgramFiles%\omnuv\TUNNEL\onvtunneld.exe'; Action = 'Block' }),
    (Rule @{ DisplayName = 'other block'; Program = $other; Action = 'Block' }),
    (Rule @{ DisplayName = 'our outbound block'; Program = $exe; Action = 'Block'; Direction = 'Outbound' }),
    (Rule @{ DisplayName = 'domain block'; Program = $exe; Action = 'Block'; PolicyStoreSourceType = 'GroupPolicy' }))
$r = Run
$names = @($global:rules | ForEach-Object { $_.DisplayName })
Check "our own inbound block is removed, and named" (@($r.removed_blocks) -contains 'onvtunneld.exe' -and $names -notcontains 'onvtunneld.exe') $r
Check "another program's block and our outbound one stay" ($names -contains 'other block' -and $names -contains 'our outbound block') $names
Check "a domain's block stays, and is reported as the domain's" ($names -contains 'domain block' -and @($r.blocks).Count -eq 1 -and
    $r.blocks[0].name -eq 'domain block' -and $r.blocks[0].source -eq 'GroupPolicy' -and @($r.removed_blocks) -notcontains 'domain block') $r

Reset
$global:networks = @('Public', 'DomainAuthenticated')
$global:profiles = @((FwProfile 'Domain' -local 'False'), (FwProfile 'Private' -inbound 'False'), (FwProfile 'Public' -inbound 'False'))
$r = Run
$by = @{}; foreach ($p in $r.profiles) { $by[$p.name] = $p }
Check 'profiles: which are active, and their two settings' ($by['Public'].active -eq $true -and $by['Public'].inbound_rules -eq 'False' -and
    $by['Domain'].active -eq $true -and $by['Domain'].local_rules -eq 'False' -and $by['Private'].active -eq $false) $r

# Run by hand, as an ordinary user: nothing changes, and what can be read is.
Reset
$global:elevated = $false
$global:rules = @(Rule @{ DisplayName = 'blocked'; Program = $exe; Action = 'Block' })
$r = Run
Check 'without elevation: the refusal is said, and the rest still read' ($r.rule -eq '' -and @($r.removed_blocks).Count -eq 0 -and
    (@($r.errors) -join '|') -like 'rule: Access is denied.*' -and @($r.profiles).Count -eq 3 -and @($r.blocks).Count -eq 1) $r

if ($fail) { exit 1 }
