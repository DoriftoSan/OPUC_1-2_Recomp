# Récupère Aurora (encounter/aurora) au commit testé et applique le correctif du portage.
# Usage (depuis la racine du projet) : powershell -ExecutionPolicy Bypass -File tools\setup_aurora.ps1
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..").Path
Set-Location $root
$commit = 'f77492f74b0a81895511220bafa6bdc7e8bb9734'
$dir = 'ext\aurora'

if (-not (Test-Path "$dir\.git")) {
    New-Item -ItemType Directory -Force ext | Out-Null
    git clone https://github.com/encounter/aurora.git $dir
    if ($LASTEXITCODE -ne 0) { throw 'git clone a échoué' }
}
git -C $dir fetch origin
git -C $dir checkout --force $commit
if ($LASTEXITCODE -ne 0) { throw "commit $commit introuvable" }
git -C $dir submodule update --init --recursive
git -C $dir apply --whitespace=nowarn "$root\patches\aurora.patch"
if ($LASTEXITCODE -ne 0) { throw "le correctif patches\aurora.patch ne s'applique pas" }
Write-Host "Aurora prête ($commit + patches\aurora.patch)"
