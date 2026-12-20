# One Piece Unlimited Cruise 1 & 2 — PC port (static recompilation)

<a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

[![Discord](https://img.shields.io/badge/Discord-Join%20the%20server-5865F2?logo=discord&logoColor=white)](https://discord.gg/fMENAfAXbV)

> **This repository does not contain the games.** The launcher rebuilds them for PC from **your own copy** of the European Wii discs. No game file is distributed here.

Native PC port of **One Piece Unlimited Cruise 1 – The Treasure Beneath the Waves** and **One Piece Unlimited Cruise 2 – Awakening of a Hero** (Wii, European releases). The game's PowerPC code is translated to C++ and compiled for Windows on your own PC: this is not an emulator.

## Requirements

- **Windows only**: Windows 10 or 11, 64-bit, DirectX 12 capable GPU.
- About 6 GB of free space per game.
- Your own copy of the European disc, as `.rvz`, `.iso`, `.wbfs`, `.ciso`, `.gcz` or `.wia`:
  - One Piece Unlimited Cruise 1 (ID `ROUPAF`)
  - One Piece Unlimited Cruise 2 (ID `RIUPAF`)
- An Xbox or compatible controller is recommended (Switch and PlayStation controllers work through SDL); keyboard is supported too.

## Installation

**With [RecompLauncher](https://recomplauncher.com):** add the game, pick your disc image when asked (one per game), and press Play. The launcher runs the setup for you.

**By hand:**

1. Download `OPUC-vX.Y.Z-Windows-x64.zip` from the **[Releases](../../releases)** page and extract it anywhere.
2. Run **`OPUC Launcher.exe`**.
3. Click **"Install a game from my disc…"** and pick your file. The game is detected automatically; the launcher extracts the disc, checks the version, then recompiles the game (a few minutes). The compiler and Python are bundled: nothing else to install.
4. Repeat with the other disc for the second game.

Afterwards, run **`One Piece Unlimited Cruise 1.exe`** or **`2.exe`** directly (or the desktop shortcut).

The launcher and in-game menu are available in English, French, German, Spanish and Italian (Windows language by default).

## Features

- Render resolution up to 4K, 21:9, 16:9 or 4:3, fullscreen (F11), anisotropic filtering.
- Image enhancement shader: FXAA, sharpening, vibrance, contrast, sun rays, vignette.
- Wiimote + Nunchuk controls fully remappable on controller and keyboard (shake, tilt, dodge, fishing cast…).
- In-game settings menu: **F10** (or click both sticks).
- **Kaizo mode** (optional): stronger enemies and bosses, twice as fast and dealing double damage.
- **Nuzlocke mode** (optional): a crew member who is knocked out is lost for the rest of the playthrough; if the whole crew falls, the save is over. Can be combined with Kaizo.
- Both mods are **not recommended for a first playthrough**. They are chosen when starting a new game and stay tied to that save.
- Save files compatible with the Wii ones.

Default controls and all details are in `LISEZMOI.txt` (French) inside the zip.

## Reporting a problem

For help, questions or to share your runs, join the **[Discord server](https://discord.gg/fMENAfAXbV)**.

To report a bug, open an issue and attach:
- `diagnostic.txt` (next to `opuc.ini`, written every session: hardware, detected controllers, settings);
- the logs from the `logs\` folder;
- what you were doing, and roughly when in the session.

**Never attach** the `ROUPAF\` or `RIUPAF\` folders: they contain the game.

---

## How this port was made

This recompilation was built largely with Claude Code (Anthropic's AI coding agent), working step by step with me who directed the work, played and tested every change and decided what the port should become.

---

## Legal

*One Piece Unlimited Cruise* and all related names and artwork belong to their respective owners (Eiichiro Oda / Shueisha / Toei Animation, Bandai Namco Entertainment, Ganbarion, Nintendo). This project is **not affiliated with or endorsed by** any of them. It contains no game code or game data: you must own the game and provide your own disc image. Please support the official releases.

Third-party components bundled in the release (Aurora, Dawn, DirectX Shader Compiler, SDL 3, LLVM, Python, decomp-toolkit, Kenney Input Prompts…) are listed in `THIRD_PARTY.txt`, with their full license texts in the `LICENSES\` folder of the zip.
