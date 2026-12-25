[![Discord](https://img.shields.io/badge/Discord-Join%20the%20server-5865F2?logo=discord&logoColor=white)](https://discord.gg/fMENAfAXbV)

First public release of the native PC port of **One Piece Unlimited Cruise 1** and **One Piece Unlimited Cruise 2** (Wii, European versions).

> **No game files are included.** You need your own copy of the European Wii discs (`ROUPAF` for UC1, `RIUPAF` for UC2). The launcher rebuilds the game for PC from your disc.

## Download

`OPUC-v1.0.0-Windows-x64.zip` — extract it anywhere, run **`OPUC Launcher.exe`**, then click **"Install a game from my disc…"** and pick your `.rvz`, `.iso`, `.wbfs`, `.ciso`, `.gcz` or `.wia` file. Installation takes a few minutes and about 6 GB per game. Everything needed (compiler, Python) is bundled.

## Features

- **Both games**, installed separately, each with its own executable and saves.
- **Native PC executable**: the game's PowerPC code is recompiled to C++ and compiled on your PC — not an emulator.
- **Graphics**: render resolution up to 4K, 16:9 or 4:3, fullscreen (F11), anisotropic filtering.
- **Image enhancement shader**: FXAA, sharpening, vibrance, contrast, sun rays, vignette (with a reset-to-defaults button).
- **Controls**: Wiimote + Nunchuk mapped to any controller (Xbox, PlayStation, Switch via SDL) and keyboard, fully remappable — shake, tilt, dodge, fishing cast. Controller button icons replace the Wii prompts.
- **In-game settings menu**: press **F10** (or click both sticks).
- **Optional mods** (not recommended for a first playthrough; chosen when starting a new game):
  - **Kaizo**: enemies and bosses use Hard stats, deal double damage and move twice as fast.
  - **Nuzlocke**: a knocked-out crew member is lost for the rest of the playthrough.
- **Wii save import** from the launcher.
- **Languages**: English, French, German, Spanish and Italian (launcher and game).
- **RecompLauncher support**: `recomplauncher.json` is included.

## Requirements

- Windows 10 or 11, 64-bit
- DirectX 12 capable GPU
- About 6 GB of free space per game

## Known issues

- A rare crash can occur while a level is loading. Restarting the game is enough; please report it with the files below if it happens often.

## Reporting a problem

Need help or want to chat? Join the **[Discord server](https://discord.gg/fMENAfAXbV)**.

To report a bug, open an issue and attach `diagnostic.txt` (next to `opuc.ini`) and the files in the `logs\` folder, and describe what you were doing.
**Never attach the `ROUPAF\` or `RIUPAF\` folders**: they contain the game.

---

*One Piece Unlimited Cruise* belongs to its respective owners (Eiichiro Oda / Shueisha / Toei Animation, Bandai Namco Entertainment, Ganbarion, Nintendo). This project is not affiliated with or endorsed by any of them. Third-party licenses are in `THIRD_PARTY.txt` and `LICENSES\` inside the zip.
