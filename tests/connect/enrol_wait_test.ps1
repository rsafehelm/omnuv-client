# PowerShell on Linux waits even for the last native command. Simulate the
# Windows GUI dispatch rule at the call site and use a real child for stdin,
# stdout and exit. Neither a desktop nor a Core is needed.
$ErrorActionPreference = 'Stop'
$root = Join-Path ([IO.Path]::GetTempPath()) ("onv-wait-" + [guid]::NewGuid())
New-Item -ItemType Directory -Path $root | Out-Null
try {
    $source = Get-Content -Raw (Join-Path $PSScriptRoot '../../packaging/connect/omnuv-connect.ps1')
    $script = Join-Path $root 'omnuv-connect.ps1'
    $child = Join-Path $root 'OmnuvClient.exe'
    Set-Content $child @'
#!/bin/sh
set -eu
[ "$1" = enrol ]
if [ "$#" -gt 1 ]; then
    [ "$*" = "enrol --key-stdin --management-url https://overlay.example --core-url https://core.example" ]
    [ "$(cat)" = fixture-key ]
fi
echo 'state=joined  address=10.208.4.2'
exit "$ONV_FIXTURE_EXIT"
'@
    chmod +x $child
    # Keep both invocation pipelines intact. Substitute only the program
    # resolution and the window, and answer the key-info call in memory.
    $source = $source.Replace('return $exe', "return 'Invoke-Gui'")
    $source = $source.Replace('function Confirm-LinkEnrol {', 'function Confirm-LinkEnrol { $global:confirmed = $true; return;')
    Set-Content $script $source
    function Invoke-WebRequest {
        [pscustomobject]@{StatusCode = 200; Content = '{"usable":true,"device":"fixture"}'}
    }
    function Invoke-Gui {
        if ($MyInvocation.PipelinePosition -eq $MyInvocation.PipelineLength) {
            # GUI executable launched in the background. LASTEXITCODE is stale.
            return
        }
        $input | & $child @args
    }
    $failed = 0
    foreach ($path in 'key', 'link') {
        foreach ($code in 0, 7) {
            $env:ONV_FIXTURE_EXIT = "$code"
            $global:LASTEXITCODE = if ($code) { 0 } else { 7 }
            $global:confirmed = $false
            $lines = [Collections.Generic.List[string]]::new()
            $refused = $false
            try {
                if ($path -eq 'link') {
                    & $script handle 'omnuv://join' | ForEach-Object { $lines.Add("$_") }
                } else {
                    $file = Join-Path $root 'key'
                    Set-Content $file 'fixture-key'
                    & $script enrol -Yes -KeyFile $file -ManagementUrl https://overlay.example -CoreUrl https://core.example |
                        ForEach-Object { $lines.Add("$_") }
                }
            } catch {
                if (-not $_.ToString().Contains('the device did not join')) { throw }
                $refused = $true
            }
            if ($refused -ne ($code -ne 0) -or $lines -notcontains 'state=joined  address=10.208.4.2' -or
                ($path -eq 'link' -and -not $global:confirmed) -or ($path -eq 'key' -and (Test-Path $file))) {
                "FAIL  $path exit $code"
                $failed++
            } else { "ok    $path exit $code" }
        }
    }
} finally {
    Remove-Item -Recurse -Force -LiteralPath $root
}
exit $failed
