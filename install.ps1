$ErrorActionPreference = "Stop"

$RootDir  = Split-Path -Parent $MyInvocation.MyCommand.Path
$BuildDir = Join-Path $RootDir "build"
$InstDir  = Join-Path $env:LOCALAPPDATA "pc-control"
$BinDest  = Join-Path $InstDir "pc-control.exe"

Write-Host "[1/3] Building pc-control (Release C++23 native binary)..."
cmake -S $RootDir -B $BuildDir -DCMAKE_BUILD_TYPE=Release
cmake --build $BuildDir --config Release --parallel

$BuiltBin = Join-Path $BuildDir "Release\pc-control.exe"
if (-not (Test-Path $BuiltBin)) {
    $BuiltBin = Join-Path $BuildDir "pc-control.exe"
}

Write-Host "[2/3] Installing binary to $BinDest..."
New-Item -ItemType Directory -Force -Path $InstDir | Out-Null
Copy-Item -Force $BuiltBin $BinDest

# Add install directory to user PATH if missing
$UserPath = [Environment]::GetEnvironmentVariable("Path", "User")
if ($UserPath -notlike "*$InstDir*") {
    [Environment]::SetEnvironmentVariable("Path", "$UserPath;$InstDir", "User")
    Write-Host "  -> Added $InstDir to User PATH (restart terminal to pick up)."
}

Write-Host "[3/3] Installing SKILL.md into agent skill directories..."
$SkillTargets = @(
    (Join-Path $env:USERPROFILE ".agents\skills\pc-control"),
    (Join-Path $env:USERPROFILE ".codex\skills\pc-control"),
    (Join-Path $env:USERPROFILE ".claude\skills\pc-control"),
    (Join-Path $env:USERPROFILE ".gemini\config\skills\pc-control")
)
foreach ($Dir in $SkillTargets) {
    $Parent = Split-Path -Parent $Dir
    if ((Test-Path $Parent) -or ($Dir -eq $SkillTargets[0])) {
        New-Item -ItemType Directory -Force -Path $Dir | Out-Null
        Copy-Item -Force (Join-Path $RootDir "skill\SKILL.md") (Join-Path $Dir "SKILL.md")
        Write-Host "  -> Installed skill to $Dir\SKILL.md"
    }
}

Write-Host ""
Write-Host "Done! Verify with:"
Write-Host "  `"$BinDest`" doctor"
Write-Host "Then register the MCP server using a template from $RootDir\configs\."
