# Missive

A mailbox that prints Telegram messages and photos on thermal paper. When something prints, the red flag goes up.

![Missive printing a message](images/missive.jpg)

```
phone ── Telegram ──▶ bot ◀── WiFi ── ESP32 ── serial ──▶ thermal printer
```

There is no server: the ESP32 long-polls the Telegram Bot API over TLS, decodes the JPEGs, dithers them and drives the printer itself.

## Parts

- ESP32 WROOM DevKit
- QR204 58 mm thermal printer (TTL serial, 9600 baud)
- SG90 servo
- Power supply for the printer: 9 V, 2 A, only if the printer's label says 5–9 V
- USB charger for the ESP32
- 2 lever connectors (Wago) and Dupont wires
- About 280 g of PLA

## Build it

### 1. Print the case

Print the three files in [`case/stl`](case/stl): body, front, flag. PLA, no supports, already oriented. The body and front are grey, the flag is red. 0.28 mm layers and 2 walls are enough.

### 2. Create the bot

In Telegram, open @BotFather, send `/newbot` and keep the token. Open your new bot and send it any message.

To find your own numeric id, open `https://api.telegram.org/bot<TOKEN>/getUpdates` in a browser and read `message.from.id`.

### 3. Wire it

Do this unplugged.

| From | To |
|---|---|
| Power supply + | Wago + |
| Power supply − | Wago − |
| Printer red (power) | Wago + |
| Printer black (power) | Wago − |
| ESP32 GND | Wago − |
| Printer RX | ESP32 GPIO 17 (TX2) |
| Printer TX | ESP32 GPIO 16 (RX2), optional, detects missing paper |
| Servo orange | ESP32 GPIO 13 |
| Servo red | ESP32 VIN |
| Servo brown | ESP32 GND |

The ESP32 runs on its own USB charger. **The 9 V goes to the printer only, never to the ESP32 or the servo.** All grounds must be connected.

### 4. Configure and flash

Install [arduino-cli](https://arduino.github.io/arduino-cli/), then:

```bash
arduino-cli core install esp32:esp32 --additional-urls https://espressif.github.io/arduino-esp32/package_esp32_index.json
arduino-cli lib install ArduinoJson
cp firmware/missive/config.example.h firmware/missive/config.h
```

Put your WiFi, bot token and Telegram id in `config.h`, plug the ESP32 in over USB and run:

```bash
./flash.sh
```

Compiled with esp32 core 3.1.1 and ArduinoJson 7.3.0.

### 5. Assemble

1. Slide the printer into the front from the outside, paper slot up, and lock it with its two wedges.
2. Tape the ESP32 to the bottom of the body.
3. Push the servo head through the side hole from the inside and fix it with hot glue.
4. Screw the servo arm on and glue the flag to it.
5. Pass the cables through the back and press the front in.

### 6. Send a message

Text your bot. It prints, the flag goes up for 5 seconds and the bot answers "Printed".

## Commands

Send `/help` to the bot for the full list. Code comments are in French.

| Command | What it does |
|---|---|
| `/status` | WiFi, paper, uptime |
| `/ok <id>`, `/remove <id>`, `/who` | Allow, remove, list people who can print |
| `/photo 1` to `/photo 5` | Photo brightness |
| `/timezone paris` or `/timezone sf` | Time zone on the paper |
| `/margin 0` to `/margin 20` | Paper fed after each message |
| `/flag` | Raise the flag for 5 s |
| `/image raster`, `columns` or `adafruit` | Image command, if photos come out as garbage |

Strangers who find the bot cannot print: the owner gets a message and decides.

**Remote update:** send the compiled `build/missive.ino.bin` to the bot as a file with the caption `/update`. If the new version cannot reach Telegram, the ESP32 rolls back. That file contains your WiFi password and bot token, so don't share it.

**WiFi change:** with no known network, Missive opens a `Missive-Setup` network. Join it from a phone and pick the new one.

## Change the case

`case/case.py` is the Blender script that generates the parts:

```bash
blender -b --python case/case.py -- out qr204
```

The word on the front is `TEXT`. The lettering uses a macOS font: change `FONT` on another system.

## Credits

Built with Claude Code. JPEG decoding by [picojpeg](https://github.com/richgel999/picojpeg) (public domain). Text is drawn with DejaVu Sans, licence in `tools/fonts`.
