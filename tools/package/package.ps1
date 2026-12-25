# Construit le paquet distribuable du launcher (dist\OPUC\ et dist\OPUC-v<version>-Windows-x64.zip,
# nom attendu par RecompLauncher : système et processeur dans le nom).
#
# Le paquet ne contient AUCUNE donnée ni aucun code du jeu : seulement le runtime
# (opuc.exe + Aurora), le launcher, la chaîne de compilation (clang/lld, Python,
# dtk) et la configuration de la recompilation. game.dll est produit chez
# l'utilisateur à partir de son propre disque.
#
# Usage (depuis la racine du projet) : powershell -ExecutionPolicy Bypass -File tools\package\package.ps1 [-Version 1.0.4]
param([switch]$NoZip, [string]$Version = '1.0.4')
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
Set-Location $root

$llvm = 'C:\llvm-mingw'
$python = Split-Path (Get-Command python).Source
$vcredist = Get-ChildItem 'C:\Program Files\Microsoft Visual Studio\*\*\VC\Redist\MSVC\*\x64\Microsoft.VC*.CRT' -Directory |
            Sort-Object FullName | Select-Object -Last 1
$csc = "$env:WINDIR\Microsoft.NET\Framework64\v4.0.30319\csc.exe"
$build = "$root\build\msvc"
$split = "$build\split"
$dist = "$root\dist\OPUC"

function Step($t) { Write-Host "== $t" -ForegroundColor Cyan }
function Invoke-Checked($exe, [string[]]$argv) {
    & $exe @argv
    if ($LASTEXITCODE -ne 0) { throw "$exe a échoué ($LASTEXITCODE)" }
}

# ---- 1. runtime séparé ---------------------------------------------------------
Step 'Construction monolithique (objets de référence)'
Invoke-Checked cmd @('/c', 'tools\msvcenv.bat ninja -C build\msvc opuc')
Step 'Frontière runtime / code du jeu'
Invoke-Checked python @('-I', 'tools\package\mkdefs.py', "$build\CMakeFiles\ppc_gen.dir\gen", "$build\CMakeFiles\opuc.dir\runtime", $split, "$llvm\bin\llvm-nm.exe")
Invoke-Checked "$llvm\bin\llvm-lib.exe" @("-def:$split\game.def", '-machine:x64', "-out:$split\game.lib")
foreach ($d in 'vcruntime140', 'ucrtbase') {
    Invoke-Checked "$llvm\bin\llvm-lib.exe" @("-def:tools\package\$d.def", '-machine:x64', "-out:$split\$d.lib")
}
Step 'Construction de opuc.exe sans le code du jeu'
Invoke-Checked cmd @('/c', 'tools\msvcenv.bat cmake -S . -B build\msvc')
Invoke-Checked cmd @('/c', 'tools\msvcenv.bat ninja -C build\msvc opuc_host')

# ---- 2. assemblage ----------------------------------------------------------------
Step "Assemblage de $dist"
if (Test-Path $dist) { Remove-Item -Recurse -Force $dist }
$dirs = 'runtime', 'toolchain\bin', 'toolchain\python', 'sdk\include', 'sdk\lib', 'sdk\src', 'sdk\recomp', 'sdk\config\ROUPAF', 'sdk\config\RIUPAF', 'sdk\icons\kenney', 'LICENSES'
foreach ($d in $dirs) { New-Item -ItemType Directory -Force "$dist\$d" | Out-Null }

# runtime
Copy-Item "$build\host\opuc.exe", "$build\host\opuc.pdb" "$dist\runtime"
Get-ChildItem "$build\*.dll" | Copy-Item -Destination "$dist\runtime"
# caches de shaders de départ (réglages de rendu uniquement, aucune donnée du jeu) : moins de pauses
# la première fois qu'un effet apparaît (runtime/gfx.cpp, resourcesPath)
foreach ($id in 'ROUPAF', 'RIUPAF') {
    $db = "tools\package\pipelines\$id\initial_pipeline_cache.db"   # absent du dépôt source : facultatif
    if (Test-Path $db) {
        New-Item -ItemType Directory -Force "$dist\runtime\pipelines\$id" | Out-Null
        Copy-Item $db "$dist\runtime\pipelines\$id"
    }
}
Get-ChildItem "$($vcredist.FullName)\*.dll" | Copy-Item -Destination "$dist\runtime"

# chaîne de compilation (LLVM, redistribuable : Apache 2.0 avec exception LLVM)
Copy-Item "$llvm\bin\clang-23.exe" "$dist\toolchain\bin\clang-cl.exe"
Copy-Item "$llvm\bin\ld.lld.exe" "$dist\toolchain\bin\lld-link.exe"
foreach ($f in 'libLLVM-23.dll', 'libclang-cpp.dll', 'libc++.dll', 'libunwind.dll') { Copy-Item "$llvm\bin\$f" "$dist\toolchain\bin" }
New-Item -ItemType Directory -Force "$dist\toolchain\lib\clang\23" | Out-Null
Copy-Item -Recurse "$llvm\lib\clang\23\include" "$dist\toolchain\lib\clang\23\include"
Copy-Item 'tools\dtk.exe' "$dist\toolchain"

# Python minimal (python.exe + bibliothèque standard zippée, sans site-packages)
foreach ($f in 'python.exe', 'python3.dll', 'python310.dll', 'vcruntime140.dll', 'vcruntime140_1.dll') { Copy-Item "$python\$f" "$dist\toolchain\python" }
Invoke-Checked python @('-I', 'tools\package\pyzip.py', "$python\Lib", "$dist\toolchain\python\python310.zip")
Set-Content -Encoding ascii "$dist\toolchain\python\python310._pth" "python310.zip`r`n."

# kit de construction de game.dll
Copy-Item 'runtime\ppc_context.h' "$dist\sdk\include"
Copy-Item "$build\host\opuc.lib", "$split\vcruntime140.lib", "$split\ucrtbase.lib", "$split\game.def" "$dist\sdk\lib"
Copy-Item 'tools\package\game_stub.cpp' "$dist\sdk\src"
Copy-Item 'tools\recomp\recomp.py' "$dist\sdk\recomp"
# icônes Xbox (Kenney, CC0) et manifeste des pastilles Wii à remplacer (positions seulement, aucune donnée du jeu)
Copy-Item 'tools\icons\xbox_icons.py', 'tools\icons\manifest.json', 'tools\icons\manifest_RIUPAF.json' "$dist\sdk\icons"
Copy-Item 'tools\icons\kenney\*' "$dist\sdk\icons\kenney"
# configuration de la recompilation des deux épisodes (UC1 = ROUPAF, UC2 = RIUPAF)
foreach ($id in 'ROUPAF', 'RIUPAF') {
    foreach ($f in 'config.yml', 'symbols.txt', 'hle.txt', 'hooks.txt', 'game.txt') { Copy-Item "config\$id\$f" "$dist\sdk\config\$id" }
}

# launcher
Step 'Compilation du launcher'
# numéro de version inscrit dans les trois exécutables (AssemblyInfo.cs)
$verDir = "$root\build\launcher"
New-Item -ItemType Directory -Force $verDir | Out-Null
$verCs = "$verDir\Version.cs"
[IO.File]::WriteAllText($verCs, "static class BuildInfo { public const string Version = `"$Version.0`"; }`r`n")
Invoke-Checked $csc @('/nologo', '/target:winexe', '/optimize+', "/out:$dist\OPUC Launcher.exe", '/win32icon:tools\package\opuc.ico',
                      '/r:System.Windows.Forms.dll', '/r:System.Drawing.dll', '/r:System.Core.dll',
                      '/resource:tools\launcher\covers\chart1.png,chart1.png', '/resource:tools\launcher\covers\chart2.png,chart2.png', 'tools\launcher\Launcher.cs', 'tools\launcher\Games.cs', 'tools\launcher\Lang.cs', 'tools\launcher\WiiSave.cs', 'tools\launcher\AssemblyInfo.cs', $verCs)
# exécutables de lancement direct, un par épisode (raccourcis du bureau) ; icône = image du disque
# (discN.ico, fabriquée depuis discN.png par tools\package\make_ico.ps1)
# (absente du dépôt source : on prend alors l'icône du launcher)
foreach ($n in 1, 2) {
    $ico = "tools\launcher\covers\disc$n.ico"
    if (-not (Test-Path $ico)) { $ico = 'tools\package\opuc.ico' }
    Invoke-Checked $csc @('/nologo', '/target:winexe', '/optimize+', "/define:UC$n", "/out:$dist\One Piece Unlimited Cruise $n.exe", "/win32icon:$ico",
                          '/r:System.Windows.Forms.dll', '/r:System.Core.dll', 'tools\launcher\Play.cs', 'tools\launcher\Games.cs', 'tools\launcher\Lang.cs', 'tools\launcher\AssemblyInfo.cs', $verCs)
}

# licences des composants tiers
$lic = @{
    'LLVM.txt' = "$llvm\LICENSE.TXT"; 'Python.txt' = "$python\LICENSE.txt"; 'Aurora.txt' = 'ext\aurora\LICENSE'
    'abseil.txt' = "$build\_deps\abseil-cpp-src\LICENSE"; 'fmt.txt' = "$build\_deps\fmt-src\LICENSE"
    'freetype.txt' = "$build\_deps\freetype-src\LICENSE.TXT"; 'imgui.txt' = "$build\_deps\imgui-src\LICENSE.txt"
    'libpng.txt' = "$build\_deps\png-src\LICENSE"; 'tracy.txt' = "$build\_deps\tracy-src\LICENSE"
    'xxhash.txt' = "$build\_deps\xxhash-src\LICENSE"; 'zlib.txt' = "$build\_deps\zlib-src\LICENSE.md"
    'zstd.txt' = "$build\_deps\zstd-src\LICENSE"; 'nlohmann_json.txt' = "$build\_deps\nlohmann_json-src\LICENSE.MIT"
    # textes sans copie locale (récupérés des dépôts officiels)
    'Dawn.txt' = 'tools\package\licenses\Dawn.txt'
    'DirectXShaderCompiler.txt' = 'tools\package\licenses\DirectXShaderCompiler.txt'
    'decomp-toolkit.txt' = 'tools\package\licenses\decomp-toolkit.txt'
}
foreach ($k in $lic.Keys) { Copy-Item $lic[$k] "$dist\LICENSES\$k" }
Copy-Item -Recurse "$build\_deps\sdl3_prebuilt-src\licenses" "$dist\LICENSES\SDL3"
Copy-Item 'tools\package\THIRD_PARTY.txt', 'tools\package\LISEZMOI.txt' $dist
# description du paquet pour RecompLauncher (à la racine, à côté de « OPUC Launcher.exe »)
Copy-Item 'tools\package\recomplauncher.json' $dist

# ---- 3. contrôle : aucun fichier du jeu dans le paquet -----------------------------
Step 'Contrôle du contenu'
$bad = Get-ChildItem -Recurse $dist | Where-Object {
    $_.Name -match '^ppc_funcs.*\.(cpp|h)$|^ppc_func_table|\.(dol|rvz|iso|wbfs|thp|brstm|brsar|aar|tpl)$|^game\.dll$' }
if ($bad) { $bad | ForEach-Object { Write-Host "  interdit : $($_.FullName)" -ForegroundColor Red }; throw 'fichiers du jeu dans le paquet' }
$size = (Get-ChildItem -Recurse $dist | Measure-Object Length -Sum).Sum / 1MB
Write-Host ("Paquet : {0:N0} Mo" -f $size)

if (-not $NoZip) {
    Step 'Archive zip'
    $zip = "$root\dist\OPUC-v$Version-Windows-x64.zip"
    Get-ChildItem "$root\dist\OPUC-*.zip" | Remove-Item  # anciennes archives (dont OPUC-launcher.zip)
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [IO.Compression.ZipFile]::CreateFromDirectory($dist, $zip, [IO.Compression.CompressionLevel]::Optimal, $true)
    Write-Host ("{0} ({1:N0} Mo)" -f $zip, ((Get-Item $zip).Length / 1MB))
}
