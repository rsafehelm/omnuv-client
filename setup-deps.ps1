$ErrorActionPreference = 'Stop'

$Organization = "moonlight-stream"
$PrebuiltRepo = "moonlight-qt-deps"
$TargetDir = Join-Path $PSScriptRoot "libs\windows"
$Tag = "v15"
# SHA-256 from assets[].digest at
# https://api.github.com/repos/moonlight-stream/moonlight-qt-deps/releases/tags/v15
$Assets = [ordered]@{
    "Windows-x64.zip"   = "60003d5cf5147100352dede9836c1ba3c537dfff938fe0e3ef947bd4f51ca622"
    "Windows-ARM64.zip" = "db61462026107a3a60b1f00b7469e6ddc4f56ccfc424724e7884f0001fe7c55d"
}

$Work = Join-Path ([IO.Path]::GetTempPath()) ([guid]::NewGuid())
New-Item -ItemType Directory -Path $Work | Out-Null
try {
    # Check both architectures before replacing any installed libraries.
    foreach ($AssetName in $Assets.Keys) {
        $Url = "https://github.com/$Organization/$PrebuiltRepo/releases/download/$Tag/$AssetName"
        $ArchivePath = Join-Path $Work $AssetName

        Write-Host "Downloading $AssetName..." -ForegroundColor Cyan
        curl.exe -s -L -f -o "$ArchivePath" "$Url"
        if ($LASTEXITCODE -ne 0) {
            exit $LASTEXITCODE
        }

        $Expected = $Assets[$AssetName]
        $Actual = (Get-FileHash -LiteralPath $ArchivePath -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($Actual -ne $Expected) {
            [Console]::Error.WriteLine("SHA-256 mismatch for ${AssetName}: expected $Expected, got $Actual")
            exit 1
        }
    }

    if (Test-Path $TargetDir) {
        Write-Host "Cleaning target directory..." -ForegroundColor Cyan
        Remove-Item -Path "$TargetDir\*" -Recurse -Force
    } else {
        New-Item -ItemType Directory -Path $TargetDir | Out-Null
    }

    foreach ($AssetName in $Assets.Keys) {
        Write-Host "Extracting $AssetName..." -ForegroundColor Cyan
        Expand-Archive -LiteralPath (Join-Path $Work $AssetName) -DestinationPath $TargetDir -Force
    }
} finally {
    Remove-Item -LiteralPath $Work -Recurse -Force
}

Write-Host "Dependencies successfully deployed" -ForegroundColor Green
