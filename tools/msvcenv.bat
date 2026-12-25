@echo off
rem Environnement MSVC (VS 2026) + clang-cl/lld-link (llvm-mingw), puis execute la commande donnee
set "PATH=C:\Program Files (x86)\Microsoft Visual Studio\Installer;%PATH%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
set "PATH=%~dp0clangcl;C:\llvm-mingw\bin;%PATH%"
%*
