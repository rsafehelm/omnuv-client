# Omnuv Connect — joins this device to your private network.
#
# One command, and it installs nothing. The key comes from your Omnuv console,
# under Network; the client in this package does the joining and says whether
# it worked.
#
#   omnuv-connect enrol                  join the private network (asks for the key)
#   omnuv-connect enrol -Yes             without the confirmation window
#   omnuv-connect handle omnuv://…       what the console's buttons open
#
# **The streaming client is ours and ships with this package.** It used to be
# fetched with `winget install MoonlightGameStreamingProject.Moonlight`, which
# installed *upstream's* build over the top of the product: a client with no
# Omnuv view, no tray, no sign-in and no segue — none of I0-I4. `-Gaming` is
# gone with it, because there is nothing left to opt into. A buyer who follows
# the product's own path must end up running the client this repository
# builds, and `gaming-rig-e2e` step 6 would otherwise have certified a stream
# driven by a different program.
#
# **And the tunnel is ours too now, so this script installs nothing.** It used
# to fetch the vendor's Windows installer and drive its `netbird` command. The
# tunnel is the `OnvTunnel` service the installer registers, built from
# `client/embed` of the pinned 0.84.0, and the client talks to it over
# `\\.\pipe\onv-tunnel`. It keeps running when the window closes. So `enrol`
# forwards to the client, and the two verbs with no work left here are gone:
#
#   status   the window shows it, live, in the row that says so.
#   leave    the app's Leave network, which also asks Core to remove the
#            device; signing out does the same.
param(
    [Parameter(Position = 0)][string]$Command = 'help',
    [Parameter(Position = 1)][string]$Key,
    [string]$ManagementUrl = '@MANAGEMENT_URL@',
    [string]$CoreUrl = '@CORE_URL@',
    # Join without the Yes/No window, once the script has said where the key
    # leads. For a run with no desktop to show the window on.
    [switch]$Yes,
    # The installer's way to hand over a key: a file only it and this can
    # read, removed once read, rather than an argument (H3b).
    [string]$KeyFile,
    # Anything left over. A link is exactly one argument; one that arrives as
    # several had a quote in it that ended its own (H3c).
    [Parameter(ValueFromRemainingArguments = $true)][string[]]$Extra
)

$ErrorActionPreference = 'Stop'
$Version = '@VERSION@'

function Say($m) { Write-Host $m }
function Die($m) { Write-Error "omnuv-connect: $m"; exit 1 }

# Ours, beside this script. The same resolution `Start-Stream` does, and for
# the same reason: nothing on PATH is allowed to stand in for the client this
# package shipped.
function Client-Path {
    $exe = Join-Path $PSScriptRoot 'OmnuvClient.exe'
    if (-not (Test-Path $exe)) { Die 'the Omnuv client is missing from this installation: reinstall Omnuv Connect' }
    return $exe
}

function Start-Stream($HostName, $App) {
    # Verified against the client's own parser: stream <host> "<app>".
    # **Ours, beside this script, before anything on PATH.** `Get-Command
    # moonlight` finds upstream's build if a buyer happens to have one, and
    # streaming through that would exercise a client with none of our work in
    # it — which is exactly what the winget line used to guarantee.
    $exe = Client-Path
    if ($App) { Start-Process -FilePath $exe -ArgumentList @('stream', $HostName, $App) }
    else      { Start-Process -FilePath $exe -ArgumentList @('stream', $HostName) }
}

function Start-Ssh($HostName, $User, $Instance) {
    $target = if ($User) { "$User@$HostName" } else { $HostName }
    # Windows ships OpenSSH, so this needs nothing installed. `cmd.exe` keeps
    # the window open after ssh exits, and it parses its command line, which is
    # why nothing reaches it that `Assert-Link*` has not already checked.
    # **The host key is the machine's, by its id** (the assets-by-id audit,
    # 4 October 2026; the desktop's form since omnuv-client 6721f714): keyed
    # by the host, a machine made again under a deleted one's name met the
    # old key.
    Start-Process -FilePath 'cmd.exe' -ArgumentList @('/k', 'ssh', "-oHostKeyAlias=omnuv-$Instance", $target)
}

# **A link is input from any web page, not from the console.** Anything can
# emit omnuv://, and the scheme is registered machine-wide, so every value is
# checked against what the console actually sends before it reaches a program.
# `omnuv://ssh?host=x%26calc` used to become `cmd.exe /k ssh x&calc`, and a
# host starting with `-` becomes an ssh option (`-oProxyCommand=…`).
# `-cmatch` with `\A…\z`: `-match` ignores case and lets `$` match before a
# trailing newline.
function Assert-LinkHost($HostName) {
    $label = '[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?'
    if ($HostName.Length -gt 253 -or $HostName -cnotmatch "\A$label(?:\.$label)*\z") {
        Die "that link names a machine this will not open: $HostName"
    }
}
function Assert-LinkUser($User) {
    if ($User -and $User -cnotmatch '\A[A-Za-z_][A-Za-z0-9_.-]{0,31}\z') {
        Die "that link names a user this will not open: $User"
    }
}
# An instance is named by its id, a uuid and nothing else (the Instances
# redesign: the app asks Core where it answers now).
function Assert-LinkInstance($Id) {
    if ($Id -cnotmatch '\A[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}\z') {
        Die "that link names an instance this will not open: $Id"
    }
}
function Assert-LinkApp($App) {
    if ($App -and ($App.Length -gt 128 -or $App -cmatch '\A-|["\x00-\x1f\x7f]')) {
        Die "that link names an application this will not open: $App"
    }
}

# A link that joins moves this device onto the signed-in account's network,
# so a click is not consent: the person is asked, and anything but Yes stops it.
function Confirm-LinkEnrol {
    Add-Type -AssemblyName PresentationFramework
    $answer = [System.Windows.MessageBox]::Show(
        "A link asks to join this device to the private network of the account signed in to Omnuv.`n`nOnly continue if you started this from your Omnuv console.",
        'Omnuv Connect', 'YesNo', 'Warning', 'No')
    if ($answer -ne 'Yes') { Die 'joining was cancelled' }
}

# **Where a key leads, before it is spent (H3).** A pasted key could be
# anybody's, and the management address alone does not say whose network it
# joins. Core answers for a key it minted: which device, network, project and
# organization. A key it did not mint, one already spent, and no answer at all
# each stop here, before the key reaches the client. Could not ask is not a yes.
function Confirm-KeyDestination($Key) {
    if (-not $CoreUrl -or $CoreUrl -match '^@.*@$') { Die 'no Omnuv address was built into this package; pass -CoreUrl' }
    $origin = $null
    if ($CoreUrl -notmatch '\Ahttps?://([a-z0-9._-]+|\[[0-9a-f:.]+\])(:[0-9]+)?/?\z' -or
        -not [Uri]::TryCreate($CoreUrl, [UriKind]::Absolute, [ref]$origin) -or $origin.Port -eq 0 -or
        ($origin.Scheme -eq 'http' -and (-not $origin.IsLoopback -or $origin.HostNameType -notin 'IPv4','IPv6'))) {
        Die 'a key needs an https:// Core origin or a loopback address'
    }
    $script:CoreUrl = $origin.GetLeftPart([UriPartial]::Authority)
    $body = @{ key = $Key } | ConvertTo-Json -Compress
    $status = 0; $answer = $null
    try {
        $r = Invoke-WebRequest -MaximumRedirection 0 -UseBasicParsing -Method Post -Uri ($CoreUrl.TrimEnd('/') + '/v1/devices/key-info') `
            -ContentType 'application/json' -Body $body
        $status = [int]$r.StatusCode
        $answer = $r.Content | ConvertFrom-Json
    } catch {
        $resp = $_.Exception.Response
        if ($resp) { $status = [int]$resp.StatusCode }
    }
    if ($status -eq 404) { Die "$CoreUrl did not issue that key. Check you copied it from your own console." }
    if ($status -ne 200 -or -not $answer) { Die "could not ask $CoreUrl where that key leads (HTTP $status), so it was not used. Try again." }
    if ($answer.usable -ne $true) { Die 'that key has already been used, was cancelled, or has expired. Add the device again in the console.' }
    $where = "This key joins this computer, as `"$($answer.device)`", to the network `"$($answer.network)`" of project `"$($answer.project)`" in the organization `"$($answer.organization)`", at $CoreUrl."
    Say $where
    if ($Yes) { return }
    # A window rather than a console prompt: the installer runs this with no
    # console, and the same question is asked the same way from either.
    try { Add-Type -AssemblyName PresentationFramework } catch { Die 'no window to confirm in; run again with -Yes if that is right' }
    $choice = [System.Windows.MessageBox]::Show("$where`n`nJoin it?", 'Omnuv Connect', 'YesNo', 'Question', 'No')
    if ($choice -ne 'Yes') { Die 'not joined; the key was not used' }
}

# The console emits omnuv:// links so a person clicks a button instead of
# copying a key or remembering a machine's name.
function Invoke-Link($Url) {
    if ($Url -notmatch '^omnuv://') { Die "not an omnuv link: $Url" }
    $rest   = $Url -replace '^omnuv://', ''
    $action = ($rest -split '\?', 2)[0].TrimEnd('/')
    $query  = if ($rest -match '\?') { ($rest -split '\?', 2)[1] } else { '' }
    $q = @{}
    foreach ($pair in ($query -split '&')) {
        if ($pair -match '=') {
            $kv = $pair -split '=', 2
            # The inner parentheses are load-bearing: in a method call a comma
            # separates arguments, so without them `-replace '\+', ' '` became
            # two arguments and every link with a query failed to parse.
            $q[$kv[0]] = [System.Uri]::UnescapeDataString(($kv[1] -replace '\+', ' '))
        }
    }
    switch ($action.ToLower()) {
        { $_ -in 'enrol', 'enroll', 'join' } {
            # **A link never carries a key (H3, 22 September 2026).** Any web
            # page can open omnuv://, so a key in a link is a key a hostile page
            # can choose: one for the attacker's own network, which the device
            # would join, and whose peers could then reach it. A keyed link is
            # refused. Without a key the app joins as the signed-in account,
            # asking Core for a key exactly as its Join button does, so the
            # network is the account's own.
            if ($q['key']) {
                Die 'a link can no longer carry a network key. Open Omnuv, sign in and use Join this device, or in the console use "Get command" and run the command it shows.'
            }
            Confirm-LinkEnrol
            # Windows PowerShell can launch a GUI program in the background
            # when it ends the pipeline. Consume its stdout so we wait for
            # this client and LASTEXITCODE belongs to this join.
            & (Client-Path) enrol | Write-Output
            if ($LASTEXITCODE -ne 0) { Die 'the device did not join. Open Omnuv and sign in, then use Join this device.' }
        }
        'stream' {
            if ($q['instance']) {
                Assert-LinkInstance $q['instance']
                Start-Process -FilePath (Client-Path) -ArgumentList @('stream-instance', $q['instance'])
                return
            }
            if (-not $q['host']) { Die 'that link names no machine' }
            Assert-LinkHost $q['host']
            Assert-LinkApp $q['app']
            Start-Stream $q['host'] $q['app']
        }
        'open' {
            # The app checks this device is on the instance's network, then
            # opens the page in the browser. Off it (exit 3) the app's window
            # opens instead, and offers Join; any other refusal is passed on.
            if (-not $q['instance']) { Die 'that link names no instance' }
            Assert-LinkInstance $q['instance']
            $exe = Client-Path
            $run = Start-Process -FilePath $exe -ArgumentList @('open-instance', $q['instance']) -Wait -PassThru
            if ($run.ExitCode -eq 3) { Start-Process -FilePath $exe; return }
            if ($run.ExitCode -ne 0) { Die 'the instance was not opened; Omnuv said why in its window' }
        }
        'ssh' {
            if (-not $q['host']) { Die 'that link names no machine' }
            Assert-LinkHost $q['host']
            Assert-LinkUser $q['user']
            # No id, no ssh: without it the host key could only be the name's.
            if (-not $q['instance']) { Die "that link names no instance, and ssh needs the machine's id for its host key" }
            Assert-LinkInstance $q['instance']
            Start-Ssh $q['host'] $q['user'] $q['instance']
        }
        default { Die "unknown link: omnuv://$action" }
    }
}

switch ($Command.ToLower()) {
    'handle'  {
        if ($Extra -or $Yes -or $PSBoundParameters.ContainsKey('ManagementUrl') -or $PSBoundParameters.ContainsKey('CoreUrl')) { Die 'that link is malformed: it arrived as more than one argument' }
        Invoke-Link $Key
    }
    { $_ -in 'enrol', 'enroll', 'join' } {
        # **The key never goes on a command line (H3b, 22 September 2026).**
        # Any process can read another's, so it comes from a file the
        # installer wrote, or is asked for, and reaches the client on its
        # standard input. A key typed as an argument still works, and is
        # already on this script's command line when it does.
        if ($KeyFile) {
            try { $Key = (Get-Content -LiteralPath $KeyFile -Raw).Trim() }
            finally { Remove-Item -LiteralPath $KeyFile -Force -ErrorAction SilentlyContinue }
        }
        if (-not $Key -and [Environment]::UserInteractive -and -not [Console]::IsInputRedirected) {
            $secure = Read-Host -AsSecureString 'Paste the key from your Omnuv console'
            $Key = [System.Net.NetworkCredential]::new('', $secure).Password.Trim()
        }
        if (-not $Key) { Die 'usage: omnuv-connect enrol   (and paste the key from your Omnuv console when asked)' }
        if (-not $ManagementUrl -or $ManagementUrl -match '^@.*@$') {
            Die 'no network address was built into this package; pass -ManagementUrl'
        }
        Confirm-KeyDestination $Key
        Say 'Joining your private network…'
        # **Forwarded, not reimplemented.** The client holds the tunnel, so it
        # is the only thing that can join with it. It prints `state=` lines and
        # exits non-zero if the device did not end up on the network; both are
        # passed straight through rather than summarised, because its sentence
        # names the obstacle and a summary of ours would not.
        # Keep the GUI client upstream of a consumer, as in Invoke-Link.
        $Key | & (Client-Path) enrol --key-stdin --management-url $ManagementUrl --core-url $CoreUrl | Write-Output
        if ($LASTEXITCODE -ne 0) { Die 'the device did not join. Check the key has not already been used.' }
        Say ''
        Say 'Connected. Your machines are reachable by name, for example:'
        Say '    ssh gpu-1.internal'
        Say '    or open Omnuv Connect, which lists them by name'
        Say ''
        Say 'This device now appears in your Omnuv console under Network, where you can revoke it.'
    }
    'version' { Say "omnuv-connect $Version" }
    default   { Get-Content $PSCommandPath | Select-Object -Skip 1 -First 8 | ForEach-Object { $_ -replace '^# ?', '' } }
}
