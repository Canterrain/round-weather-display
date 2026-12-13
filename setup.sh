#!/usr/bin/env bash
set -euo pipefail

# -----------------------------------------------------------------------------
# Round Weather Clock -- installer for Raspberry Pi
#
# Installs the clock (targets/linux: the same clock as the ESP32-P4 version)
# on Raspberry Pi OS 64-bit, Lite or Desktop (Trixie or Bookworm; it checks
# which one and warns about 32-bit or older versions), and starts it at every
# boot. Run it on the Pi itself, in a terminal or over SSH:
#
#   bash setup.sh            install or update
#   bash setup.sh --uninstall
#
# Everything the clock asks (location, clock face, units, language, ...) is
# set on the clock itself or on its web page afterwards.
#
# Optional environment variables:
#   WEATHER_REPO_URL=<git url>     repository to install from
#   WEATHER_BRANCH=<branch>        branch (default: main)
#   RWD_ROTATE=0|90|180|270        turn the picture (round HDMI screen: 90)
#   RWD_AUDIO_DEVICE=<alsa device> sound output (default: first USB sound card)
#
# The ESP32-P4 version is installed from a browser instead; see README.md.
# -----------------------------------------------------------------------------

APP_NAME="round-weather-clock"
REPO_URL="${WEATHER_REPO_URL:-https://github.com/UserR256/round-weather-display.git}"
REPO_BRANCH="${WEATHER_BRANCH:-main}"
TARGET_DIR="$HOME/round-weather-display"
BUILD_DIR="$TARGET_DIR/targets/linux/build"
BINARY="$BUILD_DIR/round-weather-clock"
SERVICE_FILE="/etc/systemd/system/${APP_NAME}.service"
POLKIT_FILE="/etc/polkit-1/rules.d/50-${APP_NAME}.rules"
RUN_USER="$(id -un)"

if [[ "$(id -u)" -eq 0 ]]; then
  echo "Run this as the normal user (e.g. pi), not with sudo; it asks for sudo itself."
  exit 1
fi

# -----------------------------------------------------------------------------
# Uninstall
# -----------------------------------------------------------------------------
if [[ "${1:-}" == "--uninstall" ]]; then
  echo "Removing the clock service (the repository and settings stay)..."
  sudo systemctl disable --now "${APP_NAME}.service" 2>/dev/null || true
  sudo rm -f "$SERVICE_FILE" "$POLKIT_FILE"
  sudo systemctl daemon-reload
  echo "Done. To remove everything: rm -rf $TARGET_DIR ~/.local/share/round-weather-clock"
  exit 0
fi

echo "---------------------------------------"
echo " Round Weather Clock setup"
echo "---------------------------------------"

# -----------------------------------------------------------------------------
# Which system is this? Supported: Raspberry Pi OS 64-bit, Bookworm or Trixie
# (other Debian-based 64-bit systems usually work too).
# -----------------------------------------------------------------------------
OS_ID="unknown"; OS_CODENAME="unknown"; OS_NAME="unknown"
OS_RELEASE_FILE="${RWD_OS_RELEASE:-/etc/os-release}"   # override only for testing
if [[ -r "$OS_RELEASE_FILE" ]]; then
  # shellcheck disable=SC1090
  . "$OS_RELEASE_FILE"
  OS_ID="${ID:-unknown}"
  OS_CODENAME="${VERSION_CODENAME:-unknown}"
  OS_NAME="${PRETTY_NAME:-unknown}"
fi
ARCH="$(uname -m)"
MODEL="$( { tr -d '\0' < /proc/device-tree/model; } 2>/dev/null || echo "unknown")"

echo "System:  $OS_NAME ($ARCH)"
echo "Board:   $MODEL"

ask_continue() {
  read -r -p "Continue anyway? [y/N]: " answer
  [[ "${answer:-n}" =~ ^[Yy] ]] || exit 1
}

case "$ARCH" in
  aarch64)
    ;;
  armv6l|armv7l|armhf)
    echo ""
    echo "This is the 32-bit version of the OS ($ARCH). The clock is made for 64-bit."
    echo "Write the card again with Raspberry Pi Imager: Raspberry Pi OS (other) ->"
    echo "Raspberry Pi OS Lite (64-bit). Every Pi from the Zero 2 W on runs 64-bit."
    ask_continue
    ;;
  *)
    echo ""
    echo "This is not a Raspberry Pi ($ARCH). The installer is made for the Pi;"
    echo "on a PC, build by hand instead (see targets/linux/README.md)."
    ask_continue
    ;;
esac

case "$OS_CODENAME" in
  trixie)
    ;;
  bookworm)
    echo "Note: Bookworm is the previous Raspberry Pi OS ('Legacy' in Imager)."
    echo "      The clock works on it; Trixie is the current version."
    ;;
  bullseye|buster|stretch)
    echo ""
    echo "$OS_NAME is too old for the clock (it needs Bookworm or newer)."
    echo "Write the card again with Raspberry Pi Imager: Raspberry Pi OS Lite (64-bit)."
    exit 1
    ;;
  *)
    echo ""
    echo "This system ($OS_NAME) is not tested. Raspberry Pi OS Lite 64-bit"
    echo "(Trixie or Bookworm) is; other Debian-based systems usually work."
    ask_continue
    ;;
esac

if ! command -v apt-get >/dev/null 2>&1; then
  echo "This installer needs apt-get (Debian / Raspberry Pi OS)."
  exit 1
fi

# -----------------------------------------------------------------------------
# Screen orientation
# -----------------------------------------------------------------------------
ROTATE="${RWD_ROTATE:-}"
if [[ -z "$ROTATE" ]]; then
  echo ""
  echo "Which screen is connected?"
  echo "1. Waveshare round HDMI touch screen (picture turned 90 degrees)"
  echo "2. Other screen, no turning (e.g. a normal monitor for testing)"
  read -r -p "Choose 1 or 2 [1]: " screen_choice
  case "${screen_choice:-1}" in
    2) ROTATE=0 ;;
    *) ROTATE=90 ;;
  esac
fi
case "$ROTATE" in 0|90|180|270) ;; *) echo "RWD_ROTATE must be 0, 90, 180 or 270"; exit 1 ;; esac

# -----------------------------------------------------------------------------
# Packages
# -----------------------------------------------------------------------------
echo ""
echo "Installing packages..."
sudo apt-get update
sudo apt-get install -y git cmake build-essential pkg-config \
  libdrm-dev libcurl4-openssl-dev libasound2-dev alsa-utils network-manager avahi-daemon

# -----------------------------------------------------------------------------
# Get or update the code
# -----------------------------------------------------------------------------
echo ""
if [[ -d "$TARGET_DIR/.git" ]]; then
  echo "Updating $TARGET_DIR ..."
  git -C "$TARGET_DIR" fetch origin "$REPO_BRANCH"
  git -C "$TARGET_DIR" checkout "$REPO_BRANCH"
  git -C "$TARGET_DIR" pull --ff-only origin "$REPO_BRANCH"
else
  echo "Downloading to $TARGET_DIR ..."
  git clone --branch "$REPO_BRANCH" "$REPO_URL" "$TARGET_DIR"
fi

# -----------------------------------------------------------------------------
# Build. The clock images are big C files: a Pi Zero 2 W (512 MB) builds one
# file at a time and needs about an hour; a Pi 4/5 takes a few minutes.
# -----------------------------------------------------------------------------
MEM_MB="$(awk '/MemTotal/ {print int($2/1024)}' /proc/meminfo)"
JOBS="$(nproc)"
MAX_JOBS_BY_MEM=$(( MEM_MB / 700 ))
(( MAX_JOBS_BY_MEM < 1 )) && MAX_JOBS_BY_MEM=1
(( JOBS > MAX_JOBS_BY_MEM )) && JOBS=$MAX_JOBS_BY_MEM

echo ""
echo "Building (${JOBS} at a time, ${MEM_MB} MB RAM)..."
if (( MEM_MB < 1024 )); then
  echo "This Pi has little memory: the first build can take about an hour."
  echo "Tip: build on a Pi 4/5 with the same OS and move the SD card over."
fi
cmake -S "$TARGET_DIR/targets/linux" -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Release -DRWD_WITH_SDL=OFF
cmake --build "$BUILD_DIR" -j "$JOBS"
echo "Built: $("$BINARY" --version)"

# -----------------------------------------------------------------------------
# Wi-Fi changes from the clock: the service runs without a login session, so
# give this user NetworkManager rights explicitly.
# -----------------------------------------------------------------------------
echo ""
echo "Allowing $RUN_USER to change Wi-Fi from the clock..."
sudo tee "$POLKIT_FILE" >/dev/null <<EOF
// Installed by round-weather-display/setup.sh: the clock service (user
// $RUN_USER) may change Wi-Fi through NetworkManager.
polkit.addRule(function (action, subject) {
  if (subject.user == "$RUN_USER" && action.id.indexOf("org.freedesktop.NetworkManager.") == 0) {
    return polkit.Result.YES;
  }
});
EOF

# -----------------------------------------------------------------------------
# Service: starts at boot, restarts if it ever stops. Port 80 (web page and
# messaging between clocks) is allowed through a capability, not root.
# -----------------------------------------------------------------------------
EXTRA_ARGS="--rotate $ROTATE"
if [[ -n "${RWD_AUDIO_DEVICE:-}" ]]; then
  EXTRA_ARGS="$EXTRA_ARGS --audio $RWD_AUDIO_DEVICE"
fi

echo "Installing the service ${APP_NAME}..."
sudo tee "$SERVICE_FILE" >/dev/null <<EOF
[Unit]
Description=Round Weather Clock
After=systemd-user-sessions.service network.target sound.target
Wants=network-online.target

[Service]
User=$RUN_USER
WorkingDirectory=$HOME
Environment=HOME=$HOME
SupplementaryGroups=video input audio render netdev
AmbientCapabilities=CAP_NET_BIND_SERVICE
ExecStart=$BINARY --backend drm $EXTRA_ARGS
Restart=always
RestartSec=3

[Install]
WantedBy=multi-user.target
EOF
sudo systemctl daemon-reload
sudo systemctl enable "${APP_NAME}.service" >/dev/null

# The clock draws straight to the screen, so a desktop must not hold it.
DESKTOP_RUNNING=false
if systemctl is-active --quiet display-manager.service 2>/dev/null; then
  DESKTOP_RUNNING=true
fi

if [[ "$DESKTOP_RUNNING" == true ]]; then
  echo ""
  echo "A desktop is running on this Pi. The clock needs the screen for itself:"
  echo "switch to booting into the console (sudo raspi-config: System Options ->"
  echo "Boot -> Console), or install Raspberry Pi OS Lite. Then reboot."
else
  sudo systemctl restart "${APP_NAME}.service"
fi

# -----------------------------------------------------------------------------
# Done
# -----------------------------------------------------------------------------
HOST="$(hostname)"
echo ""
echo "---------------------------------------"
echo " Setup complete!"
echo "---------------------------------------"
echo "Installed to:   $TARGET_DIR"
echo "System:         $OS_NAME ($ARCH)"
echo "Branch:         $REPO_BRANCH"
echo "Screen turned:  $ROTATE degrees"
echo "Web page:       http://${HOST}.local/"
echo ""
echo "Set the location and the rest on the clock (swipe down) or on the web page."
echo "Logs:     journalctl -u ${APP_NAME} -f"
echo "Restart:  sudo systemctl restart ${APP_NAME}"
echo "Stop:     sudo systemctl stop ${APP_NAME}"
echo "Update:   run this script again"
