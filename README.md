# Tron Royale

A multiplayer lightcycle (Tron) game that runs entirely on an ESP32. The
board hosts its own WiFi access point and a small web server — players
join with their phones, no app or internet connection required.

Last one riding wins. Trails are permanent; hit a wall, a trail, or another
player and you're out.

## How it works

- The ESP32 boots into WiFi Access Point mode (SSID `TronRoyale`) and runs
  an async HTTP + WebSocket server (`ESPAsyncWebServer`).
- `data/index.html` is served from the board's LittleFS filesystem — it's
  the entire client: join screen, lobby, countdown, game canvas, and
  results, all in one file.
- Game state and simulation live entirely in `src/main.cpp` on the device.
  Clients just send turn inputs and receive position updates over the
  WebSocket; the ESP32 is the single source of truth.
- Up to 8 players per match on a 40x40 square grid, with three AI bot
  difficulties available to fill empty slots.
- The lobby screen has a purely cosmetic animated background (tiny
  cycles riding around leaving fading trails) — it's client-side canvas
  JS only, so it adds no load on the ESP32.

## Requirements

- An ESP32 dev board (generic ESP32-WROOM-32 works) and a USB cable.
- [PlatformIO](https://platformio.org/) — either the VS Code extension or
  the `pio` CLI (`pip install platformio`).

No Arduino IDE setup needed; this is a PlatformIO project.

## Build and flash

From the project root:

```sh
# Compile the firmware
pio run

# Upload the web client (data/index.html) to the board's filesystem
pio run -t uploadfs

# Upload the compiled firmware
pio run -t upload
```

If PlatformIO can't find your board automatically, specify the serial
port explicitly (find it in Device Manager on Windows, or `ls /dev/tty.*`
on macOS/Linux):

```sh
pio run -t uploadfs --upload-port COM3
pio run -t upload --upload-port COM3
```

Do both the `uploadfs` and `upload` steps on first flash (and any time
you change `data/index.html`) — the firmware and the web client are
uploaded separately.

To watch the boot log and confirm the AP came up:

```sh
pio device monitor --port COM3 --baud 115200
```

You should see something like:

```
AP IP address: 192.168.4.1
```

## Play

1. Connect a phone or laptop to the WiFi network **TronRoyale**
   (password: `lightcycle`).
2. Open a browser to `http://192.168.4.1`.
3. Enter a name and join. The first player to join becomes the host.
4. The host can add AI bots (Easy/Medium/Hard) to fill the match, then
   press **START MATCH** (needs at least 2 players/bots).
5. Controls are swipe-based: swipe left or right relative to your
   current heading to turn.
6. The host can end a round early at any time with the **END** button
   in the game HUD, which returns everyone to the lobby immediately.
7. After a round ends, the board stays visible behind a translucent
   results panel so you can see how the game ended. The host can then
   **PLAY AGAIN** to restart immediately, or **BACK TO LOBBY** to return
   everyone to the lobby (e.g. to change bots or let more players join).
8. If the host disconnects (closes the tab, loses connection) while no
   other player is connected, the match automatically resets back to a
   clean lobby — no power cycle needed.

## Configuration

Key constants at the top of `src/main.cpp`:

| Constant | Meaning |
|---|---|
| `AP_SSID` / `AP_PASS` | WiFi network name/password the ESP32 broadcasts |
| `MAX_PLAYERS` | Max players+bots per match (default 8) |
| `GRID_W` / `GRID_H` | Arena size in cells (40x40, square) |
| `TICK_MS_START` / `TICK_MS_MIN` | Starting/fastest game speed |
| `SPEEDUP_EVERY` | Ticks between speed increases |
| `BOT_LOOKAHEAD` | How far ahead bots flood-fill to judge open space |

## Troubleshooting

**`pio run` fails with a pip `--user`/`--target` conflict.** Some Python
distributions (notably the Microsoft Store package on Windows) ship a
`pip.ini` that forces `--user` installs, which clashes with
PlatformIO's package manager. Work around it without touching the
(often read-only) config file:

```sh
PIP_USER=no pio run
```

**`pip`/PlatformIO fails with an SSL `CERTIFICATE_VERIFY_FAILED` error.**
This usually means antivirus software (Norton, Kaspersky, etc.) is doing
local HTTPS interception for its web-scanning feature. Windows trusts the
antivirus's injected root certificate, but Python's bundled `certifi`
trust store doesn't. Export the antivirus's root certificate from the
Windows certificate store, append it to `certifi`'s `cacert.pem`, and
point `pip` at the combined bundle for the build:

```sh
SSL_CERT_FILE=/path/to/combined_cacert.pem pio run
```

**Library install errors for `ESPAsyncWebServer`/`AsyncTCP`.** The
original `me-no-dev/*` PlatformIO registry entries for these libraries
are no longer resolvable — that project is archived. This repo already
points `platformio.ini` at the actively maintained continuation,
[`esp32async`](https://github.com/ESP32Async), so a fresh `pio run`
should just work.
