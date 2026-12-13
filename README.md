# Round Weather Display

[![Watch the Round Clock Weather Display video](https://github.com/user-attachments/assets/ffa7de12-8ffc-4f03-94cb-a3bf73f059a8)](https://www.youtube.com/watch?v=BLWPl8A7HzA)
**Click the image above to see more about this project on Youtube.**

A round clock and weather display for your nightstand, desk, or anywhere you want to keep an eye on the time and weather.

Pick an analog or digital clock face, swipe over to see the forecast and current conditions, or leave a message for someone at home. When stormy weather is on the way, the clock lets you know. Weather comes from Open-Meteo, with no API key needed.

You can build it with a Raspberry Pi and round HDMI touchscreen, or use the Waveshare ESP32-P4 board with its own round display. Both run the same clock software, so they look and work the same.

## ✨ Features

- Analog and digital clock faces
- 12-hour or 24-hour time, with an optional leading zero
- Current weather and a five-day forecast
- Forecast icons that reflect how most of the day looks
- A conditions screen with wind, pressure, and rain in plain language, like "Rain ending by 4 PM" or "Pressure dropping fast"
- Storm alerts: an amber glow on the clock face when strong winds, thunderstorms, heavy rain, or a sharp pressure drop are on the way
- A small indicator when the weather data is out of date
- Optional red nightshift mode for a dimmer nighttime display
- Household messages you can send from your phone or computer
- Shared messaging between multiple clocks, including a mix of Pi and ESP32-P4 builds
- Settings and WiFi setup from the touchscreen
- An alarm with a beep or internet radio, with volume control on the screen
- Internet radio with your own station list, picked from a search by country or name, or added as a stream URL
- A web page on the clock with Messages, Settings, and Radio tabs, so you don't have to type on the round screen
- English or Dutch on the clock
- Automatic startup when you power it on

## 🖥 Hardware

There are two ways to build this. Choose the hardware you're using, then follow its setup instructions below.

### Raspberry Pi

- [Raspberry Pi Zero 2 W](https://seeedtechnologycoltd.sjv.io/QYvqYA) (affiliate, preferred)
- Or a [Raspberry Pi 4](https://amzn.to/40en56s) or [Raspberry Pi 5](https://amzn.to/3ZEJUQH) (affiliate)
- A Raspberry Pi 3 may also work, but is untested
- [Waveshare round HDMI touchscreen](https://amzn.to/4gHMrDa) (affiliate)
- Raspberry Pi OS Lite 64-bit (Trixie or Bookworm)
- For the alarm and radio: a USB sound card (a USB-to-jack adapter works) or an I2S amplifier board, and a speaker

Additional supplies for the **Raspberry Pi Zero 2 W**:

- [Power supply](https://amzn.to/4zY1Jei) (affiliate)
- [Micro USB to USB-A adapter](https://amzn.to/4hfPgeE) (affiliate)
- [Mini HDMI to HDMI cable](https://amzn.to/4ihBdpX) (affiliate)
- [microSD card](https://amzn.to/4ictxp1) (affiliate)

### ESP32-P4

- [Waveshare ESP32-P4 round touchscreen board](https://amzn.to/4csETBI) (affiliate)
- A [USB-C data cable](https://amzn.to/4gJS7uQ) (affiliate)
- A computer to install the software from your browser

The ESP32-P4 version is built for the **Waveshare ESP32-P4-WIFI6-Touch-LCD-3.4C**, with an 800×800 round touchscreen. The board and display are one unit, so this version doesn't need a Raspberry Pi.

Recent boards ship with an ESP32-P4 **chip revision v3.x**; the firmware now targets v3.x by default. The boot log shows the revision (`chip revision: v3.2`). See [targets/esp32-p4/README.md](targets/esp32-p4/README.md) if you have an older v1.x board.

### 3D Printed Cases

If you're printing a case, the files are here:

- [Pebble case — free on MakerWorld](https://makerworld.com/en/models/3274860-smart-round-weather-clock-pebble-style-case#profileId-3713868)
- [Classic case STEP files — available in my store](https://shop.anoraker.com/products/round-weather-clock-classic-case-step-files)
- [Magnets for Classic Case](https://amzn.to/4yCba1Q)

For the ESP32-P4 with a speaker there are two parametric OpenSCAD designs in [`hardware/`](hardware/) (a standing round case with the speaker in the back cover, and a tilted clock on a speaker base). Their display and speaker dimensions still need checking against your parts; see the LEESMIJ in each folder.

## 🚀 Quick Start

### Raspberry Pi

Start with Raspberry Pi OS installed and the Pi connected to your network. Run these commands on the Pi, either in a terminal or over SSH.

Download the installer:

```bash
wget https://raw.githubusercontent.com/UserR256/round-weather-display/main/setup.sh
```

Run it:

```bash
bash setup.sh
```

It asks which screen is connected, installs what it needs, builds the clock, and sets it up to start automatically. The clock appears when the installer finishes. On first start, set your location on the touchscreen; everything else can be set on the clock or its web page.

Building takes a few minutes on a Pi 4 or 5, and about an hour on a Pi Zero 2 W. You can also build on a Pi 4/5 and move the SD card to the Zero.

Run the installer again to update. `bash setup.sh --uninstall` removes the service.

### ESP32-P4

You can install this version straight from your browser. Use Chrome, Edge, or Firefox on a desktop or laptop.

1. Plug the board into your computer with a USB-C data cable.
2. Open the [Round Weather Display installer](https://canterrain.github.io/round-weather-display/).
3. Click the connect button, choose your board, then click **Install**.
4. Once it finishes and restarts, use the touchscreen to set up WiFi, your location, and your clock preferences.

For updates, plug the board back into your computer and use the same installer. Wireless updates aren't available yet.

> **Note:** the firmware in the browser installer is still built for chip revision v1.x. On a v3.x board it won't install ("requires chip revision in range [v1.0 - v1.99]"). Until the installer is updated, build and flash from source; see [targets/esp32-p4/README.md](targets/esp32-p4/README.md).

## Using the Clock

Your chosen clock face is the home screen. Everything else is one or two swipes away from it:

| From | Gesture | What it does |
| --- | --- | --- |
| Clock | Swipe left | Open the forecast, then the conditions screen |
| Forecast or conditions | Swipe right | Go back toward the clock |
| Clock | Swipe right | Open messages |
| Messages | Swipe left | Return to the clock |
| Clock | Swipe down | Open Settings |
| Settings | Swipe up, or tap Cancel | Return to the clock |
| Conditions | Swipe left | Open the radio |
| Radio | Swipe right | Go back to the weather |

Tap an unread message to mark it read and return to the clock.

### Conditions and storm alerts

The conditions screen leads with a short headline about what matters most right now, such as "Calm and dry", "Thunderstorms likely by 4 PM", or "Much colder tomorrow". Below it are a wind compass and a quick summary of wind, pressure, and rain.

When strong gusts, high winds, thunderstorms, heavy rain or snow, or a sharp pressure drop are expected within the next few hours, the clock face shows an amber glow on its right edge. During an alert, one swipe left opens the conditions screen first, and the forecast is one more swipe away.

### Settings

Swipe down from the clock to change the weather location, room name, device ID, house messages, clock face, time format, units, nightshift, **Language** and **Alarm Settings**. Tap **Wi-Fi** to pick a network. **Save & Restart** applies your changes.

You can change the same settings from your phone or computer on the clock's web page (see [The clock's web page](#-the-clocks-web-page)). Wi-Fi is only changed on the clock itself, so you can't lock yourself out.

### Alarm and radio

Set the alarm under **Settings → Alarm Settings** or on the web page: a time, on/off, and a beep or the radio. A radio alarm plays the station selected on the radio screen; if the stream can't be reached, it falls back to the beep. Swipe left past the conditions screen to reach the radio, where you can start and stop it and step through your stations. The volume arc sets the volume for both the radio and the alarm.

The station list starts with a few Dutch stations. Edit it on the web page's **Radio** tab: search by country (pick only a country for its most popular stations) or by name via [radio-browser.info](https://www.radio-browser.info/), paste a stream URL, reorder, test on the clock, and **Save list**. Up to 16 stations; only MP3 streams play, and playlist links (`.m3u`, `.pls`) or HLS (`.m3u8`) are refused.

## 💬 Household Messages

You can leave a message on the clock from a browser on the same home network. Open the address for your device:

```text
http://<device-ip>/
```

Replace `<device-ip>` with the clock's IP address. On a Raspberry Pi you can also use its name, such as `http://bedroom-clock.local/`. Settings → Web Page on the clock shows the address and a QR code. Messages is the first tab of the clock's web page.

If you have more than one clock, enable shared messaging in the settings. Give each one a room name so it's easy to choose where a message goes. Pi and ESP32-P4 clocks can share messages with each other.

## 🌐 The clock's web page

Open `http://<device-ip>/` in a browser on the same network. The page has three tabs:

| Tab | What you can do |
| --- | --- |
| **Messages** | Send and clear household messages |
| **Settings** | Room name, clock face, time format, language, location, units, nightshift with start and end time, house messages, device ID, plus the alarm and volume. Saving restarts the clock; the page waits until it's back. Alarm and volume apply straight away. |
| **Radio** | Find, add, reorder, and test stations, then save the list |

You can link to a tab directly: `http://<device-ip>/#settings` or `#radio`.

## ⚙️ Configuration

All settings are made on the clock (swipe down from the clock face) or on its web page. They are stored on the clock itself: in flash on the ESP32-P4, and under `~/.local/share/round-weather-clock/` on a Raspberry Pi. A factory reset (Settings → Factory Reset) clears them.

## 🛠️ Development Notes

Both versions run the same C code with LVGL. The clock itself lives in `targets/esp32-p4/main`; the Raspberry Pi version builds those same files for Linux, with a small platform layer that replaces ESP-IDF (screen, touch, Wi-Fi, sound, storage).

| Path | What's there |
| --- | --- |
| `setup.sh` | Raspberry Pi installer |
| `targets/esp32-p4/` | ESP32-P4 firmware (the clock's code) and build scripts |
| `targets/linux/` | Raspberry Pi / Linux platform layer; also runs in a window on a PC |
| `shared/` | Weather icons, reference weather logic with test cases, and behavior notes |
| `docs/` | Browser installer and downloadable ESP32-P4 firmware |

To try the clock on a Linux PC in a window with a round preview, see the [Linux README](targets/linux/README.md).

To build and flash the ESP32-P4 from source, connect the board over USB and run this from the repo root:

```bash
targets/esp32-p4/scripts/setup.sh
```

The script installs ESP-IDF `v5.5.5` if needed, builds the firmware, and flashes the board. You can also use it for updates. More details are in the [ESP32-P4 README](targets/esp32-p4/README.md).

Run the weather and location checks with:

```bash
npm run test:all
```

You can also run `npm run test:forecast`, `npm run test:location`, `npm run test:conditions`, or `npm run test:esp32-parity` separately. See the [test notes](targets/esp32-p4/tests/README.md) for details and the [shared behavior spec](shared/spec/product-spec.md) for how the clock screens should work.

## Related Projects

- [Weather Display](https://github.com/Canterrain/weather-display), my wider clock and weather display for under a cabinet or on a desk
- [Inky Planner](https://github.com/Canterrain/Inky-Planner), a daily planner for Raspberry Pi and Inky e-paper displays

## 📃 License

This project is licensed under the [Creative Commons Attribution-NonCommercial 4.0 International License](https://creativecommons.org/licenses/by-nc/4.0/).

© 2026 Josh Hendrickson

Shout out to the [Magic Mirror](https://github.com/MagicMirrorOrg/MagicMirror) team for inspiring some of this project.

Made by [Josh Hendrickson](https://anoraker.com)
