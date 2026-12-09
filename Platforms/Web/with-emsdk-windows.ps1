
param(
    [Parameter(Mandatory = $true)]
    [string[]]$Command
)

$ErrorActionPreference = "Stop"

$Version = "4.0.20"
$Commit = "e4fe26ef59168ff44f4c23c466e497bf60b3411e"
$PythonVersion = "3.13.3"

$PythonHash = "6FE7A540C6B8B185780467CF7495E884EE62316EC4ABB19E1C735B8A77C62465"

$PythonUrl = "https://storage.googleapis.com/webassembly/emscripten-releases-builds/deps/python-3.13.3-0-win-amd64.zip"

$Cache = & cmake -P (Join-Path $PSScriptRoot "toolchain-cache.cmake")
if ($LASTEXITCODE -ne 0 -or [string]::IsNullOrWhiteSpace($Cache)) {
    throw "Cannot resolve Web toolchain cache."
}

$SDK = Join-Path $Cache "emsdk-$Version"
$PythonRoot = Join-Path $SDK "python\3.13.3_64bit"
$Python = Join-Path $PythonRoot "python.exe"
$Ready = Join-Path $SDK ".levye-windows-ready"
$LockPath = Join-Path $Cache ".install-$Version.lock"

function Invoke-Checked {
    param(
        [string]$Executable,
        [string[]]$Arguments
    )

    & $Executable @Arguments

    if ($LASTEXITCODE -ne 0) {
        throw "$Executable failed with exit code $LASTEXITCODE."
    }
}

New-Item -ItemType Directory -Force -Path $Cache | Out-Null

$Lock = $null

try {
    $Deadline = [DateTime]::UtcNow.AddMinutes(15)
    while ($null -eq $Lock) {
        try {
            $Lock = [System.IO.File]::Open(
                $LockPath,
                [System.IO.FileMode]::OpenOrCreate,
                [System.IO.FileAccess]::ReadWrite,
                [System.IO.FileShare]::None
            )
        } catch [System.IO.IOException] {
            if (($_.Exception.HResult -band 0xffff) -notin @(32, 33) -or
                [DateTime]::UtcNow -ge $Deadline) { throw }
            Start-Sleep -Seconds 2
        }
    }

    if (-not (Test-Path "$SDK\emsdk.py")) {
        Write-Host "[Levye] Downloading Emscripten SDK $Version..."

        $CloneStage = "$SDK.clone-stage"
        if (Test-Path -LiteralPath $CloneStage) {
            Remove-Item -LiteralPath $CloneStage -Recurse -Force
        }
        if (Test-Path -LiteralPath $SDK) {
            throw "Incomplete SDK directory: $SDK. Move it aside and retry."
        }
        Invoke-Checked "git" @(
            "clone", "--depth", "1",
            "--branch", $Version,
            "https://github.com/emscripten-core/emsdk.git",
            $CloneStage
        )
        $StageCommit = & git -C $CloneStage rev-parse HEAD
        if ($LASTEXITCODE -ne 0 -or "$StageCommit".Trim() -ne $Commit) {
            throw "Unexpected staged Emscripten SDK revision."
        }
        Move-Item -LiteralPath $CloneStage -Destination $SDK
    }

    $ActualCommit = & git -C $SDK rev-parse HEAD

    if ($LASTEXITCODE -ne 0 -or "$ActualCommit".Trim() -ne $Commit) {
        throw "Unexpected Emscripten SDK revision."
    }

    Remove-Item Env:PYTHONHOME -ErrorAction SilentlyContinue
    Remove-Item Env:PYTHONPATH -ErrorAction SilentlyContinue

    $PythonValid = $false
    if (Test-Path -LiteralPath $Python -PathType Leaf) {
        try {
            Invoke-Checked $Python @("-c", "import sys, ssl, http.server; assert sys.version_info[:3] == (3,13,3)")
            $PythonValid = $true
        } catch {
            Write-Warning "Managed Python is invalid; restoring it."
        }
    }
    if (-not $PythonValid) {
        Remove-Item $Ready -ErrorAction SilentlyContinue

        Write-Host "[Levye] Provisioning Python $PythonVersion..."

        $Archive = Join-Path $Cache "python-$PythonVersion.zip"
        $Stage = Join-Path $Cache "python-$PythonVersion-stage"

        if (Test-Path $Archive) {
            if ((Get-FileHash $Archive -Algorithm SHA256).Hash -ne $PythonHash) {
                Remove-Item $Archive -Force
            }
        }

        if (-not (Test-Path $Archive)) {
            Invoke-Checked "curl.exe" @(
                "--fail", "--location", "--retry", "3",
                "--output", $Archive, $PythonUrl
            )
        }

        if ((Get-FileHash $Archive -Algorithm SHA256).Hash -ne $PythonHash) {
            Remove-Item $Archive -Force
            throw "Python archive checksum mismatch."
        }

        if (Test-Path $Stage) {
            Remove-Item $Stage -Recurse -Force
        }

        Expand-Archive -LiteralPath $Archive -DestinationPath $Stage

        Invoke-Checked "$Stage\python.exe" @(
            "-c",
            "import sys, ssl, http.server; assert sys.version_info[:3] == (3,13,3)"
        )

        if (Test-Path $PythonRoot) {
            Remove-Item $PythonRoot -Recurse -Force
        }

        New-Item -ItemType Directory -Force `
            -Path (Split-Path $PythonRoot) | Out-Null

        Move-Item -LiteralPath $Stage -Destination $PythonRoot
    }

    $env:EMSDK_PYTHON = $Python
    $env:PATH = "$PythonRoot;$env:PATH"

    $RequiredFiles = @(
        "$SDK\.emscripten",
        "$SDK\node\22.16.0_64bit\bin\node.exe",
        "$SDK\upstream\emscripten\emcc.bat",
        "$SDK\upstream\emscripten\emcc.py",
        "$SDK\upstream\bin\clang.exe",
        "$SDK\upstream\bin\wasm-ld.exe"
    )
    foreach ($File in $RequiredFiles) {
        if (-not (Test-Path -LiteralPath $File -PathType Leaf)) {
            Remove-Item -LiteralPath $Ready -ErrorAction SilentlyContinue
        }
    }
    if (-not (Test-Path $Ready)) {
        Write-Host "[Levye] Installing Emscripten $Version..."

        Invoke-Checked $Python @(
            "$SDK\emsdk.py", "install", "node-22.16.0-64bit", "releases-c387d7a7e9537d0041d2c3ae71b7538cc978104e-64bit"
        )

        # emsdk may trust package metadata even when a required file is missing.
        $Packages = @(
            @{ Name = "node-22.16.0-64bit"; Files = @($RequiredFiles[1]) },
            @{ Name = "releases-c387d7a7e9537d0041d2c3ae71b7538cc978104e-64bit"; Files = @($RequiredFiles[2..5]) }
        )
        foreach ($Package in $Packages) {
            $Missing = @($Package.Files | Where-Object {
                -not (Test-Path -LiteralPath $_ -PathType Leaf)
            })
            if ($Missing.Count -gt 0) {
                Write-Warning "Repairing $($Package.Name): $($Missing -join ', ')"
                Invoke-Checked $Python @("$SDK\emsdk.py", "uninstall", $Package.Name)
                Invoke-Checked $Python @("$SDK\emsdk.py", "install", $Package.Name)
            }
        }

        Invoke-Checked $Python @(
            "$SDK\emsdk.py", "activate", "node-22.16.0-64bit", "releases-c387d7a7e9537d0041d2c3ae71b7538cc978104e-64bit"
        )

        foreach ($File in $RequiredFiles) {
            if (-not (Test-Path -LiteralPath $File -PathType Leaf)) {
                throw "Incomplete Emscripten installation: $File. Move the damaged SDK aside and retry."
            }
        }
        New-Item -ItemType File -Force -Path $Ready | Out-Null
    }

} finally {
    if ($null -ne $Lock) {
        $Lock.Dispose()
    }
}

# Configure the managed SDK environment directly.
$env:EMSDK = $SDK
$env:EMSDK_PYTHON = $Python
$env:EMSDK_NODE = Join-Path $SDK "node\22.16.0_64bit\bin\node.exe"
$env:EM_CONFIG = Join-Path $SDK ".emscripten"

$Emscripten = Join-Path $SDK "upstream\emscripten"
$NodeRoot = Split-Path $env:EMSDK_NODE

$env:PATH = "$PythonRoot;$Emscripten;$NodeRoot;$SDK;$env:PATH"

if ($Command.Count -eq 0) {
    throw "No Web toolchain command specified."
}

$Executable = $Command[0]
$Arguments = @($Command | Select-Object -Skip 1)

& $Executable @Arguments
exit $LASTEXITCODE
