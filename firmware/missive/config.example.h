// Copy this file to config.h and fill it in. config.h is git-ignored: never commit it.
#pragma once

// First WiFi (2.4 GHz only). If no known network is found, Missive opens its own
// "Missive-Setup" network so you can pick another one from a phone.
#define WIFI_SSID "your-wifi"
#define WIFI_PASS "your-password"
#define SETUP_AP_NAME "Missive-Setup"

// Token given by @BotFather. Two printers cannot share one bot:
// each would steal the other's messages.
#define BOT_TOKEN "your-bot-token"

// Your numeric Telegram id. Only the owner can allow other people (/ok <id>),
// change settings and push updates.
#define OWNER_ID "your-telegram-id"

// 58 mm thermal printer (384 dots), serial
#define TX_PIN 17            // ESP32 TX -> printer RX
#define RX_PIN 16            // ESP32 RX <- printer TX (optional: paper detection)
#define PRINTER_BAUD 9600    // written on the printer's label

#define DEFAULT_TZ "paris"   // time printed on messages: "paris" or "sf" (/timezone)
#define PHOTO_LEVEL 2        // photo brightness, 1 (dark) to 5 (very light) (/photo)
#define PHOTO_MAX_ROWS 1024  // max photo height in dot rows (8 rows = 1 mm)
#define END_FEED_LINES 3     // blank lines after each message (/margin)

// Flag (SG90 servo)
#define FLAG_PIN 13
#define FLAG_DOWN_DEG 90
#define FLAG_UP_DEG 0
#define FLAG_SECONDS 5       // how long it stays up
