#!/bin/bash
# Compiles the firmware and uploads it to an ESP32 plugged in over USB.
#   ./flash.sh [port]
# Needs arduino-cli with the esp32 core and the ArduinoJson library (see README).
set -e
cd "$(dirname "$0")"
FQBN="esp32:esp32:esp32"
SKETCH=firmware/missive
command -v arduino-cli >/dev/null || { echo "arduino-cli not found, see README."; exit 1; }
[ -f "$SKETCH/config.h" ] || { echo "Copy $SKETCH/config.example.h to $SKETCH/config.h and fill it in first."; exit 1; }

arduino-cli compile --fqbn "$FQBN" --build-path build "$SKETCH"

PORT="${1:-$(ls /dev/cu.usbserial* /dev/cu.SLAB_USBtoUART* /dev/cu.wchusbserial* /dev/cu.usbmodem* /dev/ttyUSB* /dev/ttyACM* 2>/dev/null | head -1 || true)}"
[ -n "$PORT" ] || { echo "Compiled, but no ESP32 found over USB. Use a data cable, then run ./flash.sh again."; exit 1; }
# Fast first; a hub or a long cable can fail at that speed, so retry slower.
for SPEED in 460800 115200; do
  arduino-cli upload --fqbn "$FQBN:UploadSpeed=$SPEED" --port "$PORT" --input-dir build "$SKETCH" && exit 0
done
echo "Upload failed. Try another cable or plug the ESP32 straight into the computer."
exit 1
