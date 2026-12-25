# OPUC v1.0.3

## New
- **Automatic game updates**: when a new version needs your game to be rebuilt, the launcher's "Play" button becomes "Update and play". One click rebuilds the game from your already extracted disc (a few minutes, no disc needed, saves untouched), then starts it. Desktop shortcuts also check and hand over to the launcher, so you can no longer play with an outdated game by mistake.
- **Launcher version** is now shown at the bottom of the launcher window.
- **Performance report in the logs**: every 5 seconds the game log (`logs\ROUPAF.log` / `logs\RIUPAF.log`) now shows where frame time goes (game code, graphics translation, rendering, spare time). If you report slowdowns, please attach this file: it tells whether your CPU or your GPU is the limit.

## Fixes
- `logs\installation.log` now keeps its last lines, including the error message when an installation fails.

To update, extract the zip over your existing folder: your games and saves are kept. If you come from v1.0.1 or older, the launcher will ask to update your games once.
