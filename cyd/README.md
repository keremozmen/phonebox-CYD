# PhoneBox CYD — experimental native client

An ESP32 client for the upstream PhoneBox desktop agent. This is an initial
implementation, not a full Android port or a verified hardware release.
No modifications to the desktop agent are required.

## Hardware
Original ESP32-2432S028R, ILI9341 display (320×240 landscape), XPT2046
resistive touch, 4 MB flash. See `include/board.h` for touch calibration.
Other board variants may need a different driver, calibration or rotation.

## Implemented
- System tab: CPU, GPU and RAM percentages, CPU/GPU temperatures where available.
- Media tab: track/artist, previous/play-pause/next, master volume and mute.
- Keys tab: first 24 shortcuts from the PC settings, six per screen.
- Automatic Wi-Fi reconnect, HTTPS polling, JSON filtering, offline state.
- USB serial provisioning; browser pairing and individually revocable sessions.
- Dedicated network task so TLS and polling do not block the touchscreen.

The desktop agent is unchanged. This version reads the shortcut catalogue but
does **not** implement the PhoneBox page/widget layout editor, all 163 widgets,
images, audio streaming, OTA or web flashing. No PSRAM is required by design.
Large API responses (>48 KiB) are rejected to limit memory use.
The fixed UI uses the default LVGL font; extended scripts and glyphs may be missing.

## Flash and pair
1. Install PlatformIO Core and Python 3 on your PC.
2. From the repository root: `cd cyd`, then `pio run -e cyd28`.
3. Connect the CYD over USB and run `pio run -e cyd28 -t upload`.
4. Install and start the upstream PhoneBox desktop agent. In Settings > General >
   Wi-Fi & Tailscale, enable Wi-Fi and Browser panel, save and restart as needed.
5. Install pyserial: `python -m pip install pyserial`.
6. Run `python tools/provision.py COM5` (replace COM5 with your serial port).
   The script reads the agent's certificate fingerprint from its localhost API,
   asks for the 2.4 GHz Wi-Fi credentials and the one-time **Add a browser** code.
   Close any serial monitor before setup. Use the same PC as the agent.
7. The CYD stores the resulting session and reconnects on boot. To revoke it,
   use the agent's browser list. To wipe saved Wi-Fi/session data locally, run
   `python tools/provision.py COM5 --clear`.

The ESP32 pins the complete SHA-256 fingerprint of the agent certificate before
sending any HTTP request, including pairing. There is no automatic trust of
unknown certificates, plaintext fallback or redirect following. If the agent
regenerates its certificate, pair again over USB. Use only a trusted USB cable
and local PC; NVS is not encrypted in this development firmware, so physical
access to the board can expose stored credentials. Never commit private values.
The browser session has fewer permissions than an Android phone key.

## Development
PlatformIO target `cyd28` pins Arduino ESP32, LVGL, TFT_eSPI and ArduinoJson
versions. `cyd28-alt` is an untested alternative ILI9341 initialization.
Keep the board adapter separate from the PhoneBox HTTPS API client.
The next milestone is mapping `/api/config` pages and supported widget types
to native LVGL elements with touch-aware scaling.

Protocol references: [upstream development guide](../docs/DEVELOPMENT.md),
[browser pairing](../docs/GUIDE.md#browser-panel-any-phone-tablet-or-computer).
License: MIT (see repository root).
