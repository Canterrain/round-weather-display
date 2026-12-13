# Linux target (Raspberry Pi / PC)

Runs the **ESP32-P4 clock UI** on Linux: the same `app_ui*.c` sources from
`targets/esp32-p4/main`, unchanged. Only the platform layer is new:

| | ESP32-P4 | Linux |
|---|---|---|
| Screen | DSI panel via the Waveshare BSP | DRM/KMS (Pi OS Lite, no desktop) or an SDL window (PC) |
| Touch | panel touch controller | any touch screen or mouse via evdev / SDL |
| Settings | NVS flash | files in `~/.local/share/round-weather-clock/nvs` |
| HTTPS (weather, location) | `esp_http_client` | libcurl (`src/http_client_curl.c`) |
| Web page / message API | `esp_http_server` | small socket server (`src/http_server.c`) |
| Wi-Fi | ESP Wi-Fi | NetworkManager via `nmcli` (`src/connectivity_linux.c`) |
| Sound (alarm, radio) | ES8311 codec over I2S | ALSA (`src/audio_beep_linux.c`) |
| FreeRTOS, `esp_*` | ESP-IDF | POSIX shims in `compat/` and `src/compat.c` |

> **Status: step 4.** Everything the ESP32 clock does runs on Linux with the
> same code: screens, settings, live weather, location lookup, Wi-Fi setup,
> the web page (Messages / Settings / Radio), messaging between clocks, the
> alarm (beep or radio) and internet radio.

## Install on a Raspberry Pi

`setup.sh` in the repository root does everything below and starts the clock
at boot as the systemd service `round-weather-clock` (with port 80 allowed and
Wi-Fi rights for the clock user). Logs: `journalctl -u round-weather-clock -f`.
Stop the service before running the clock by hand:
`sudo systemctl stop round-weather-clock`.

## Build

Needs the same LVGL (9.6.0) as the ESP32 build; CMake downloads it and cJSON
from GitHub on the first run.

On Raspberry Pi OS Lite (64-bit) or Debian/Ubuntu:

```bash
sudo apt install -y git cmake build-essential pkg-config libdrm-dev libcurl4-openssl-dev libasound2-dev libsdl2-dev
cd targets/linux
cmake -S . -B build
cmake --build build -j4
```

The first build takes a while (the clock images are large C files). Build on a
Pi 5 or a PC rather than a Pi Zero 2 W; the arm64 program from a Pi 5 runs on
a Zero 2 W with the same OS. Without a desktop the SDL part isn't needed: leave out `libsdl2-dev` and the
build skips the window backend by itself (or pass `-DRWD_WITH_SDL=OFF`).

## Run

```bash
./build/round-weather-clock                 # picks sdl on a desktop, drm without
./build/round-weather-clock --backend drm   # Pi OS Lite, from the console or over SSH
./build/round-weather-clock --backend sdl   # window on a PC
```

| Option | |
|---|---|
| `--rotate DEG` | Turn the picture (and touch) 0/90/180/270 degrees clockwise. The round Waveshare HDMI screen needs `90`. |
| `--sim` / `--no-sim` | Round simulation on/off: the picture is cut round and gets a bezel ring, so you see the real proportions on a square screen. Default on, except with drm on the real 800×800 round screen. |
| `--scale X` | Size on screen. `1` = one screen pixel per clock pixel (fits a 1080p monitor). For true size, measure the circle and scale to the real panel (about 8.6 cm across). |
| `--demo` | Made-up weather and a demo message instead of Open-Meteo (no internet needed). |
| `--audio DEVICE` | ALSA device for alarm and radio (see *Sound*). |
| `--data-dir DIR` | Where settings are kept. |
| `--snapshot FILE.bmp` | Save a screenshot after `--snapshot-after` ms (default 3000) and quit. |
| `-v` | More logging. |

**First start:** the clock opens *Device Setup* and asks for the weather
location, like the ESP32 does. Type a city (e.g. `Amsterdam,NL`) on the
on-screen keyboard and confirm; the clock looks it up, saves it and restarts.
Change it later under Settings (swipe down) → Weather Location.

**Web page:** open `http://<hostname>.local/` (the Pi's own name, e.g.
`http://zero2w.local/`) or the address shown under Settings → Web Page.

**Port 80.** The web page and messaging between clocks use port 80, like the
ESP32 (other clocks always connect to port 80). Linux only lets root use it
unless you allow it once:

```bash
echo 'net.ipv4.ip_unprivileged_port_start=80' | sudo tee /etc/sysctl.d/90-round-weather-clock.conf
sudo sysctl --system
```

Without that the page runs on port 8080 (the address on the clock shows it),
but messages can't be shared with other clocks. `RWD_HTTP_PORT=8088` picks
another port for testing.

**Wi-Fi:** Linux keeps using the network it is already on. Choosing a network
under Settings → Wi-Fi on the clock hands it to NetworkManager after the
restart. If the log says *Not allowed to change Wi-Fi*, the user needs
NetworkManager rights (the default Pi user has them; in the `netdev` group).

**Sound:** alarm and radio use the first USB sound card (a USB-to-jack
adapter works fine), otherwise ALSA's `default` (HDMI, or an I2S amplifier
board set up in `/boot/firmware/config.txt`). Pick one with `--audio`, using
a name from `aplay -l`, e.g. `--audio plughw:CARD=Device,DEV=0`. The volume
arc on the clock and the web page work as on the ESP32; set the device's own
volume once with `alsamixer -c Device`. Like the ESP32, only MP3 streams play.

**Mouse = finger.** Click is a tap, drag with the button held is a swipe
(left: forecast → conditions → radio, right: messages, down: settings).
With drm a round cursor is shown when a mouse is connected.

**In the SDL window:** `+` / `-` resize, `S` screenshot, `Q` or `Esc` quit.

With drm the user needs to be in the `video` and `input` groups (the default
Pi user is), and no desktop may be running on that screen. Night shift dims
the picture itself, as an HDMI screen has no backlight the program can set.
