/*
 * Missive — une imprimante thermique qui imprime les messages et les photos
 * qu'on lui envoie sur Telegram.
 *
 * Autonome : l'ESP32 parle directement à Telegram, aucun ordinateur allumé.
 *  - texte (avec date, heure, prénom) et photos, quelle que soit leur taille
 *  - seules les personnes autorisées par le propriétaire peuvent imprimer
 *  - l'expéditeur reçoit "Printed" une fois le papier sorti
 *  - WiFi réglable depuis un téléphone (réseau "Missive-Setup") sans reflasher
 *  - se relève seule : reconnexion WiFi, chien de garde, pas de boucle de
 *    plantage sur un message, mise à jour à distance avec retour arrière
 *
 * Carte : ESP32 Dev Module. Réglages personnels dans config.h (à créer depuis config.example.h).
 */
#include <WiFi.h>
#include <WiFiMulti.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <Update.h>
#include <esp_task_wdt.h>
#include <esp_ota_ops.h>
#include <time.h>
#include <ArduinoJson.h>
#include <Ticker.h>

#include "config.h"
#include "telegram_ca.h"
#include "missive_text.h"
#include "missive_image.h"
#include "missive_font.h"

#define FW_VERSION "5.12"

#define COLS 31                    // 32 colonnes moins 1 : pas de saut de ligne fantôme sur une ligne pleine
#define RULE "-------------------------------"
#define POLL_SECONDS 25            // attente longue côté Telegram
#define WDT_SECONDS 240            // au-delà sans signe de vie : redémarrage
#define WIFI_BOOT_MS 45000UL       // recherche du WiFi au démarrage avant d'ouvrir le réglage
#define WIFI_LOST_RESTART_MS 600000UL
#define POLL_DEAD_RESTART_MS 900000UL
#define PORTAL_RETRY_MS 120000UL
#define MIN_HEAP_BLOCK 25000
#define MAX_JPEG_FILE 6000000L
#define RTC_MAGIC 0x4D495353UL

// Flux d'un fichier Telegram en cours de téléchargement
struct NetCtx {
  WiFiClient* stream;
  long remaining;
};

HardwareSerial printerSerial(2);
// Commandes ESC/POS standard, comprises par les imprimantes thermiques courantes.
// (La bibliothèque Adafruit envoyait à chaque impression des commandes propres
// à un autre modèle, que cette imprimante imprimait : un « 8 » parasite, qui
// restait en attente et coupait l'image suivante en deux.)
struct EscPos {
  void cmd(uint8_t a, uint8_t b) { const uint8_t c[2] = {a, b}; printerSerial.write(c, 2); }
  void cmd(uint8_t a, uint8_t b, uint8_t n) { const uint8_t c[3] = {a, b, n}; printerSerial.write(c, 3); }
  void begin() { cmd(0x1B, '@'); delay(50); }          // ESC @ : remise à zéro
  void setCodePage(uint8_t n) { cmd(0x1B, 't', n); }   // ESC t n : alphabet
  void setCharset(uint8_t n) { cmd(0x1B, 'R', n); }    // ESC R n : variante nationale
  void boldOn() { cmd(0x1B, 'E', 1); }
  void boldOff() { cmd(0x1B, 'E', 0); }
  void feed(uint8_t n) { cmd(0x1B, 'd', n); }          // ESC d n : avance de n lignes
  void println(const char* s) {
    printerSerial.write((const uint8_t*)s, strlen(s));
    printerSerial.write((uint8_t)'\n');
    delay(60);   // pas plus vite que l'imprimante (environ 40 mm/s)
  }
} printer;

// Fin d'impression : avance le papier pour que la fin du message dépasse du bord.
extern uint8_t endFeedLines;
// Par sauts de ligne simples plutôt que ESC d : la QR701 de la 2e Missive ne
// faisait pas avancer le papier avec ESC d, alors que toutes comprennent le saut de ligne.
void endFeed() {
  for (uint8_t i = 0; i < endFeedLines; i++) printerSerial.write((uint8_t)'\n');
  delay(40 * endFeedLines);
}
WiFiMulti wifiMulti;
WiFiClientSecure tls;
HTTPClient http;
Preferences prefs;
WebServer portalServer(80);
DNSServer dnsServer;

long long nextOffset = 0;          // prochain message Telegram à lire
// Réglage des accents : 0 = sans accents, 1 à 5 = un alphabet de l'imprimante,
// 6 = texte imprimé comme une image (par défaut : accents toujours justes).
// /accents on imprime une page d'essai avec les 6 façons.
struct AccentSetting { uint8_t enc; int8_t codePage; uint8_t charset; bool chinese; bool image; };
static const AccentSetting kAccent[] = {
  {missive::ENC_ASCII, -1, 0, false, false},    // 0 : sans accents, police de l'imprimante
  {missive::ENC_LATIN1, 16, 0, false, false},   // 1 : page Windows-1252
  {missive::ENC_CP437, 2, 0, false, false},     // 2 : page 850
  {missive::ENC_CP437, 4, 0, false, false},     // 3 : page 863 (français canadien)
  {missive::ENC_GB2312, -1, 0, true, false},    // 4 : mode chinois, lettres pinyin
  {missive::ENC_FRANCE, 0, 1, false, false},    // 5 : jeu international France
  {missive::ENC_ASCII, -1, 0, false, true},     // 6 : texte en image
};
const int ACCENT_MODES = 6;
const int ACCENT_IMAGE = 6;
const char* ACCENT_SAMPLE = "été à ça où crêpe";
int accentMode = ACCENT_IMAGE;
int textEnc() { return kAccent[accentMode].enc; }
bool textAsImage() { return kAccent[accentMode].image; }
const int TEXT_MARGIN = 2;   // points laissés à gauche et à droite du texte en image
String allowedCsv = ",";           // ",id,id," : personnes autorisées en plus du propriétaire
String tzName = DEFAULT_TZ;
uint8_t photoLevel = PHOTO_LEVEL;        // clarté des photos, 1 (sombre) à 5 (très claire) (/photo)
const float kPhotoGamma[6] = {1.3f, 1.0f, 1.3f, 1.7f, 2.2f, 2.8f};
uint8_t endFeedLines = END_FEED_LINES;
uint8_t bandRows = 24;   // lignes de points par envoi de photo (/band)   // lignes de papier avancées après chaque impression (/margin)
String imageMode = "raster";       // commande d'image comprise par l'imprimante : raster, columns ou adafruit
bool paperSense = false;           // l'imprimante sait dire s'il reste du papier
bool portalActive = false;
bool announced = false;
bool otaConfirmed = false;
uint32_t lastPollOk = 0;
uint32_t wifiLostAt = 0;
uint32_t portalLastTry = 0;
int pollFailures = 0;
String lastAsked;

RTC_NOINIT_ATTR uint32_t rtcPortalNotice;   // notice WiFi déjà imprimée depuis la mise sous tension

// Pile élargie : la poignée de main TLS et le décodage d'image s'y empilent.
SET_LOOP_TASK_STACK_SIZE(16 * 1024);

// Après une mise à jour à distance, le nouveau programme n'est validé qu'une
// fois Telegram joint (voir pollTelegram). S'il plante avant, l'ESP32 revient
// tout seul à la version précédente.
extern "C" bool verifyRollbackLater() { return true; }

// ---------------------------------------------------------------- utilitaires

void feedWatchdog() { esp_task_wdt_reset(); }

void setupWatchdog() {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  esp_task_wdt_config_t cfg = {};
  cfg.timeout_ms = WDT_SECONDS * 1000;
  cfg.idle_core_mask = 0;
  cfg.trigger_panic = true;
  esp_task_wdt_reconfigure(&cfg);
#else
  esp_task_wdt_init(WDT_SECONDS, true);
#endif
  esp_task_wdt_add(NULL);
}

void applyTimezone() {
  const char* tz = (tzName == "sf") ? "PST8PDT,M3.2.0,M11.1.0" : "CET-1CEST,M3.5.0,M10.5.0/3";
  setenv("TZ", tz, 1);
  tzset();
}

const char* resetReasonText() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "power on";
    case ESP_RST_SW: return "software restart";
    case ESP_RST_PANIC: return "crash";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return "watchdog (stuck)";
    case ESP_RST_BROWNOUT: return "voltage drop (weak power supply?)";
    default: return "other";
  }
}

bool isOwner(const String& id) { return id == OWNER_ID; }
bool isAllowed(const String& id) { return isOwner(id) || allowedCsv.indexOf("," + id + ",") >= 0; }

bool isDigits(const String& s) {
  if (s.length() == 0 || s.length() > 20) return false;
  for (size_t i = 0; i < s.length(); i++)
    if (!isDigit(s[i])) return false;
  return true;
}

String idString(JsonVariantConst v) {
  char buf[24];
  snprintf(buf, sizeof buf, "%lld", v.as<long long>());
  return String(buf);
}

// ---------------------------------------------------------------- imprimante

// État du papier. -1 si l'imprimante ne répond pas (fil RX absent, par exemple).
int printerStatus() {
  while (printerSerial.available()) printerSerial.read();
  printerSerial.write((uint8_t)27);
  printerSerial.write((uint8_t)'v');
  printerSerial.write((uint8_t)0);
  uint32_t t0 = millis();
  while (millis() - t0 < 400) {
    if (printerSerial.available()) return printerSerial.read();
    delay(5);
  }
  return -1;
}

bool paperMissing() {
  if (!paperSense) return false;
  int a = printerStatus();
  if (a < 0 || !(a & 0x04)) return false;
  int b = printerStatus();
  return b >= 0 && (b & 0x04);
}

// Remet l'imprimante dans un état connu avant chaque impression (elle peut
// avoir été débranchée puis rebranchée sans que l'ESP32 redémarre).
void printerPrepareMode(int m) {
  printer.begin();
  if (m <= 0 || m > ACCENT_MODES) return;
  const AccentSetting& a = kAccent[m];
  delay(20);
  // FS & : mode caractères chinois ; FS . : en sortir
  const uint8_t fs[2] = {0x1C, (uint8_t)(a.chinese ? '&' : '.')};
  printerSerial.write(fs, 2);
  delay(20);
  if (a.codePage >= 0) printer.setCodePage(a.codePage);
  printer.setCharset(a.charset);
}

void printerPrepare() { printerPrepareMode(accentMode); }

void printWrapped(const std::string& bytes) {
  for (const std::string& line : missive::wrap(bytes, COLS, textEnc() == missive::ENC_GB2312)) {
    printer.println(line.c_str());
    feedWatchdog();
  }
}

void printBitmapRows(const MissiveBitmap& bmp);
void sendBitmapRows(const MissiveBitmap& bmp);

void printHeader(const String& name, time_t when) {
  char date[24] = "";
  struct tm tmv;
  localtime_r(&when, &tmv);
  strftime(date, sizeof date, "%d %b %H:%M", &tmv);
  if (textAsImage()) {
    // Filet, prénom en gras à gauche, date à droite, filet.
    const MissiveFont& R = MISSIVE_FONT_REGULAR;
    const MissiveFont& B = MISSIVE_FONT_BOLD;
    std::u32string d = missive::toGlyphs(date, R);
    const int dw = missive::textWidth(R, d);
    std::u32string who = missive::toGlyphs(name.c_str(), B);
    while (!who.empty() && missive::textWidth(B, who) > MISSIVE_PRINT_W - 2 * TEXT_MARGIN - dw - 12) who.pop_back();
    const int rows = 2 + 6 + R.height + 4 + 2;
    uint8_t* buf = (uint8_t*)calloc(rows, MISSIVE_ROW_BYTES);
    if (buf) {
      memset(buf, 0xFF, 2 * MISSIVE_ROW_BYTES);
      memset(buf + (size_t)(rows - 2) * MISSIVE_ROW_BYTES, 0xFF, 2 * MISSIVE_ROW_BYTES);
      missive::drawText(who, B, buf, MISSIVE_ROW_BYTES, MISSIVE_PRINT_W, rows, TEXT_MARGIN, 8);
      missive::drawText(d, R, buf, MISSIVE_ROW_BYTES, MISSIVE_PRINT_W, rows, MISSIVE_PRINT_W - TEXT_MARGIN - dw, 8);
      MissiveBitmap bmp = {buf, rows, MISSIVE_PRINT_W, 0, 0};
      printBitmapRows(bmp);
      free(buf);
      return;
    }
  }
  std::string who = missive::toPrinter(name.c_str(), textEnc());
  printer.println(RULE);
  printer.boldOn();
  printer.println(missive::headerLine(who, date, COLS).c_str());
  printer.boldOff();
  printer.println(RULE);
}

void printNote(const char* asciiText) {
  printerPrepare();
  printWrapped(asciiText);
  endFeed();
}

// Trois façons d'envoyer une image, selon ce que comprend l'imprimante :
//  - raster   : GS v 0, le standard des imprimantes ESC/POS (par défaut)
//  - columns : ESC *, plus ancien, accepté presque partout
//  - adafruit : DC2 *, propre aux imprimantes CSN-A2 vendues par Adafruit
// Une imprimante qui ne comprend pas la commande imprime les données comme du texte.
void printBitmapRows(const MissiveBitmap& bmp) {
  delay(700);   // laisse sortir la ligne de texte précédente
  sendBitmapRows(bmp);
}

void sendBitmapRows(const MissiveBitmap& bmp) {
  if (imageMode == "adafruit") {
    const int SLICE = 40;
    for (int y = 0; y < bmp.rows; y += SLICE) {
      int h = bmp.rows - y < SLICE ? bmp.rows - y : SLICE;
      const uint8_t head[4] = {0x12, '*', (uint8_t)h, MISSIVE_ROW_BYTES};
      printerSerial.write(head, 4);
      printerSerial.write(bmp.bits + (size_t)y * MISSIVE_ROW_BYTES, (size_t)h * MISSIVE_ROW_BYTES);
      feedWatchdog();
    }
  } else if (imageMode == "columns") {
    static uint8_t band[MISSIVE_PRINT_W * 3];   // 24 points de haut, 3 octets par colonne
    const uint8_t spacing[3] = {0x1B, '3', 24};
    printerSerial.write(spacing, 3);            // interligne de 24 points : les bandes se touchent
    for (int y = 0; y < bmp.rows; y += 24) {
      memset(band, 0, sizeof band);
      for (int r = 0; r < 24 && y + r < bmp.rows; r++) {
        const uint8_t* row = bmp.bits + (size_t)(y + r) * MISSIVE_ROW_BYTES;
        for (int x = 0; x < MISSIVE_PRINT_W; x++)
          if (row[x >> 3] & (0x80 >> (x & 7))) band[x * 3 + (r >> 3)] |= (uint8_t)(0x80 >> (r & 7));
      }
      const uint8_t head[5] = {0x1B, '*', 33, (uint8_t)(MISSIVE_PRINT_W & 0xFF), (uint8_t)(MISSIVE_PRINT_W >> 8)};
      printerSerial.write(head, 5);
      printerSerial.write(band, sizeof band);
      printerSerial.write((uint8_t)'\n');
      feedWatchdog();
    }
    const uint8_t normal[2] = {0x1B, '2'};
    printerSerial.write(normal, 2);
  } else {
    const int BAND = bandRows;
    for (int y = 0; y < bmp.rows; y += BAND) {
      int h = bmp.rows - y < BAND ? bmp.rows - y : BAND;
      const uint8_t head[8] = {0x1D, 'v', '0', 0, MISSIVE_ROW_BYTES, 0, (uint8_t)h, 0};
      printerSerial.write(head, 8);
      printerSerial.write(bmp.bits + (size_t)y * MISSIVE_ROW_BYTES, (size_t)h * MISSIVE_ROW_BYTES);
      feedWatchdog();
    }
  }
  printerSerial.flush();
  delay(300);
}

// ---------------------------------------------------------------- texte en image

std::vector<std::u32string> textLines(const std::string& utf8) {
  return missive::wrapPx(missive::toGlyphs(utf8, MISSIVE_FONT_REGULAR), MISSIVE_FONT_REGULAR,
                         MISSIVE_PRINT_W - 2 * TEXT_MARGIN);
}

// Imprime des lignes de texte dessinées, 8 par 8 pour garder peu de mémoire.
// Renvoie faux si la mémoire manque (rien n'est alors imprimé).
bool printGlyphLines(const std::vector<std::u32string>& lines) {
  const MissiveFont& F = MISSIVE_FONT_REGULAR;
  const int pitch = F.height + 4;   // 30 lignes de points par ligne de texte
  const int CHUNK = 8;              // 8 x 30 = 240 : multiple de 24 pour le mode columns
  uint8_t* buf = (uint8_t*)malloc((size_t)CHUNK * pitch * MISSIVE_ROW_BYTES);
  if (!buf) return false;
  for (size_t i = 0; i < lines.size(); i += CHUNK) {
    const int n = (int)(lines.size() - i < (size_t)CHUNK ? lines.size() - i : CHUNK);
    const int rows = n * pitch;
    memset(buf, 0, (size_t)rows * MISSIVE_ROW_BYTES);
    for (int k = 0; k < n; k++)
      missive::drawText(lines[i + k], F, buf, MISSIVE_ROW_BYTES, MISSIVE_PRINT_W, rows, TEXT_MARGIN, k * pitch + 2);
    MissiveBitmap bmp = {buf, rows, MISSIVE_PRINT_W, 0, 0};
    if (i == 0) printBitmapRows(bmp);
    else sendBitmapRows(bmp);
  }
  free(buf);
  return true;
}

bool hasPrintableText(const String& utf8) {
  if (textAsImage()) return !textLines(utf8.c_str()).empty();
  return !missive::wrap(missive::toPrinter(utf8.c_str(), textEnc()), COLS).empty();
}

// Imprime un texte de message, en image ou avec la police de l'imprimante.
void printText(const String& utf8) {
  if (textAsImage() && printGlyphLines(textLines(utf8.c_str()))) return;
  printWrapped(missive::toPrinter(utf8.c_str(), textEnc()));
}

// Petite bande d'essai (3 mm de haut) : damier, hachures, barres.
void printTestStrip() {
  static uint8_t bits[24 * MISSIVE_ROW_BYTES];
  memset(bits, 0, sizeof bits);
  for (int y = 0; y < 24; y++) {
    for (int x = 0; x < MISSIVE_PRINT_W; x++) {
      bool on;
      if (x < 128) on = (((x >> 3) + (y >> 3)) & 1) != 0;
      else if (x < 256) on = ((x + y) & 7) < 3;
      else on = (x & 15) < 8;
      if (on) bits[y * MISSIVE_ROW_BYTES + (x >> 3)] |= (uint8_t)(0x80 >> (x & 7));
    }
  }
  MissiveBitmap strip = {bits, 24, MISSIVE_PRINT_W, 0, 0};
  printBitmapRows(strip);
}

// ---------------------------------------------------------------- Telegram

// Appelle une méthode de l'API. Vrai si Telegram a répondu "ok".
bool tgCall(const char* method, const JsonDocument& req, JsonDocument& resp, uint32_t timeoutMs) {
  String body;
  serializeJson(req, body);
  http.setConnectTimeout(15000);
  http.setTimeout(timeoutMs);
  if (!http.begin(tls, String("https://api.telegram.org/bot") + BOT_TOKEN + "/" + method)) return false;
  http.addHeader("Content-Type", "application/json");
  int code = http.POST(body);
  bool ok = false;
  if (code > 0) {
    String payload = http.getString();
    ok = !deserializeJson(resp, payload) && resp["ok"].as<bool>();
    if (!ok) Serial.printf("[tg] %s -> HTTP %d\n", method, code);
  } else {
    Serial.printf("[tg] %s -> error %d (%s)\n", method, code, http.errorToString(code).c_str());
  }
  http.end();
  if (code <= 0) tls.stop();
  return ok;
}

bool tgSend(const String& chatId, const String& text) {
  JsonDocument req, resp;
  req["chat_id"] = atoll(chatId.c_str());
  req["text"] = text;
  for (int attempt = 0; attempt < 2; attempt++) {
    if (tgCall("sendMessage", req, resp, 20000)) return true;
    delay(500);
  }
  return false;
}

bool tgFilePath(const String& fileId, String& path) {
  JsonDocument req, resp;
  req["file_id"] = fileId;
  if (!tgCall("getFile", req, resp, 20000)) return false;
  path = resp["result"]["file_path"] | "";
  return path.length() > 0;
}

bool fileOpen(const String& path, NetCtx& ctx) {
  http.setConnectTimeout(15000);
  http.setTimeout(20000);
  if (!http.begin(tls, String("https://api.telegram.org/file/bot") + BOT_TOKEN + "/" + path)) return false;
  int code = http.GET();
  if (code != 200) return false;
  ctx.stream = http.getStreamPtr();
  ctx.remaining = http.getSize();
  return ctx.stream != NULL && ctx.remaining > 0;
}

void fileClose() {
  http.end();
  tls.stop();   // le flux n'est pas forcément lu jusqu'au bout : ne pas réutiliser la connexion
}

// Lecture du flux pour le décodeur : >0 octets lus, 0 fin, <0 erreur réseau.
int netRead(void* p, uint8_t* buf, int maxLen) {
  NetCtx* c = (NetCtx*)p;
  if (c->remaining <= 0) return 0;
  uint32_t t0 = millis();
  for (;;) {
    int avail = c->stream->available();
    if (avail > 0) {
      int want = maxLen;
      if (want > avail) want = avail;
      if ((long)want > c->remaining) want = (int)c->remaining;
      int n = c->stream->read(buf, want);
      if (n > 0) {
        c->remaining -= n;
        return n;
      }
    } else if (!c->stream->connected()) {
      return -1;
    }
    if (millis() - t0 > 15000) return -1;
    feedWatchdog();
    delay(1);
  }
}

// Télécharge et prépare une image. 0 si réussi (bmp.bits est alors à libérer).
int fetchBitmap(const String& fileId, MissiveBitmap& bmp) {
  bmp = MissiveBitmap{NULL, 0, 0, 0, 0};
  String path;
  if (!tgFilePath(fileId, path)) return -1;
  NetCtx ctx = {NULL, 0};
  int rc = -2;
  if (fileOpen(path, ctx)) rc = missive_decode_jpeg(netRead, &ctx, PHOTO_MAX_ROWS, kPhotoGamma[photoLevel], &bmp);
  fileClose();
  Serial.printf("[photo] %s -> rc=%d %dx%d => %dx%d\n", path.c_str(), rc, bmp.srcW, bmp.srcH, bmp.width, bmp.rows);
  return rc;
}

// ---------------------------------------------------------------- impressions

// Avant d'imprimer : noter qui attend (pour le prévenir si l'ESP32 redémarre en
// route) et fermer la connexion, qui ne survivrait pas à une longue impression.
void jobBegin(const String& chatId) {
  prefs.putString("job", chatId);
  http.end();
  tls.stop();
}
void jobEnd() { prefs.remove("job"); }

// Drapeau : le moteur se tourne, puis on coupe son signal pour qu'il ne grésille pas.
// Des minuteries le font même pendant que la carte attend Telegram.
Ticker flagDownTimer, flagIdleTimer;
void flagIdle() { ledcWrite(FLAG_PIN, 0); }
void flagMove(int deg) {
  uint32_t us = 500 + (uint32_t)deg * 1900 / 180;          // 500 µs = 0°, 2400 µs = 180°
  ledcWrite(FLAG_PIN, us * 16384 / 20000);                  // 50 Hz sur 14 bits
  flagIdleTimer.once_ms(700, flagIdle);
}
void flagDown() { flagMove(FLAG_DOWN_DEG); }
void flagUp() {
  flagMove(FLAG_UP_DEG);
  flagDownTimer.once(FLAG_SECONDS, flagDown);
}

void replyPrinted(const String& chatId, bool paperOut) {
  if (paperOut) tgSend(chatId, "⚠️ Sent to the printer, but it says it is out of paper. If nothing came out, change the roll and send your message again.");
  else tgSend(chatId, "✅ Printed");
}

void jobText(const String& chatId, const String& name, time_t when, const String& text) {
  String body = hasPrintableText(text) ? text : String("(no printable text in this message)");
  bool paperOut = paperMissing();
  jobBegin(chatId);
  printerPrepare();
  printHeader(name, when);
  printText(body);
  endFeed();
  jobEnd();
  flagUp();
  replyPrinted(chatId, paperOut);
}

void jobPhoto(const String& chatId, const String& name, time_t when, String* fileIds, int count, const String& caption) {
  MissiveBitmap bmp;
  bmp.bits = NULL;
  int rc = -1;
  for (int i = 0; i < count && bmp.bits == NULL; i++) {
    rc = fetchBitmap(fileIds[i], bmp);
    if (rc != MIMG_OK && rc != PJPG_UNSUPPORTED_MODE && rc != MIMG_ERR_DIMS) {
      delay(1000);
      rc = fetchBitmap(fileIds[i], bmp);   // souci réseau : deuxième essai
    }
  }
  if (bmp.bits == NULL) {
    tgSend(chatId, String("❌ I couldn't print this image (error ") + rc + "). Try sending it as a photo, not as a file.");
    return;
  }
  bool paperOut = paperMissing();
  jobBegin(chatId);
  printerPrepare();
  printHeader(name, when);
  printBitmapRows(bmp);
  free(bmp.bits);
  if (hasPrintableText(caption)) {
    printer.feed(1);
    printText(caption);
  }
  endFeed();
  jobEnd();
  flagUp();
  replyPrinted(chatId, paperOut);
}

// Mise à jour à distance : le propriétaire envoie le .bin avec la légende /update
void jobUpdate(const String& chatId, const String& fileId) {
  tgSend(chatId, "⏳ Updating, don't unplug anything…");
  String path;
  NetCtx ctx = {NULL, 0};
  bool ok = tgFilePath(fileId, path) && fileOpen(path, ctx) && Update.begin(ctx.remaining);
  if (ok) {
    static uint8_t buf[1024];
    int n;
    while ((n = netRead(&ctx, buf, sizeof buf)) > 0) {
      if (Update.write(buf, n) != (size_t)n) {
        ok = false;
        break;
      }
    }
    if (n < 0) ok = false;
    if (ok) ok = Update.end(true);
    else Update.abort();
  }
  fileClose();
  if (!ok) {
    tgSend(chatId, String("❌ Update refused: ") + Update.errorString() + ". Nothing changed.");
    return;
  }
  tgSend(chatId, "✅ Update installed, restarting. If it doesn't work, I will go back to the previous version by myself.");
  delay(500);
  ESP.restart();
}

// ---------------------------------------------------------------- commandes

void saveAllowed() { prefs.putString("allowed", allowedCsv); }

String statusText() {
  uint32_t s = millis() / 1000;
  char up[32];
  snprintf(up, sizeof up, "%lu d %lu h %lu min", (unsigned long)(s / 86400), (unsigned long)((s / 3600) % 24), (unsigned long)((s / 60) % 60));
  int count = 0;
  for (size_t i = 1; i < allowedCsv.length(); i++)
    if (allowedCsv[i] == ',') count++;
  String t = String("🖨 Missive v") + FW_VERSION + "\n";
  t += String("Online for ") + up + "\n";
  t += "WiFi: " + WiFi.SSID() + " (" + (int)WiFi.RSSI() + " dBm)\n";
  t += String("Paper: ") + (!paperSense ? "not measured" : (paperMissing() ? "EMPTY" : "ok")) + "\n";
  t += String("Accents: ") + (accentMode == ACCENT_IMAGE ? String("text as image") : accentMode ? "line " + String(accentMode) : String("off")) + "\n";
  t += "Timezone: " + tzName + "\n";
  t += "Image mode: " + imageMode + "\n";
  t += String("End margin: ") + endFeedLines + " lines\n";
  t += String("Photo brightness: ") + photoLevel + " of 5\n";
  t += String("People allowed: ") + count + " (besides the owner)\n";
  t += String("Free memory: ") + (ESP.getFreeHeap() / 1024) + " KB\n";
  t += String("Last boot: ") + resetReasonText();
  return t;
}

void handleCommand(const String& chatId, const String& text) {
  String cmd = text, arg;
  int sp = text.indexOf(' ');
  if (sp > 0) {
    cmd = text.substring(0, sp);
    arg = text.substring(sp + 1);
    arg.trim();
  }
  int at = cmd.indexOf('@');
  if (at > 0) cmd = cmd.substring(0, at);
  cmd.toLowerCase();
  arg.toLowerCase();
  const bool owner = isOwner(chatId);

  if (cmd == "/start" || cmd == "/help") {
    String t = "💌 Missive\nSend me a message or a photo: I print it right away and answer \"Printed\" once the paper is out.\n\n/status: printer status";
    if (owner) t += "\n/ok <id>: allow someone\n/remove <id>: remove someone\n/who: list the people allowed\n/accents on: accent test page\n/accents 1 to 6: pick the right line (6 = text as image, default)\n/accents off: no accents, faster printing\n/timezone paris|sf: printed time\n/image raster|columns|adafruit: how photos are sent (prints a test strip)\n/margin 0 to 20: paper fed after each message\n/photo 1 to 5: photo brightness (1 dark, 5 very light)\n/band 1 to 255: rows per chunk, if photos have white lines\n/flag: raise the flag for a few seconds, like after a message\n/flag up, /flag down: move it and leave it there\n.bin file with the caption /update: remote update";
    tgSend(chatId, t);
  } else if (cmd == "/status") {
    tgSend(chatId, statusText());
  } else if (!owner) {
    tgSend(chatId, "Only the owner can use this command. To print, just send a message or a photo.");
  } else if (cmd == "/ok" && isDigits(arg)) {
    if (!isAllowed(arg)) {
      allowedCsv += arg + ",";
      saveAllowed();
    }
    tgSend(chatId, "✅ " + arg + " can now print.");
    tgSend(arg, "✅ You're in. I print every message and photo you send me.");
  } else if (cmd == "/remove" && isDigits(arg)) {
    allowedCsv.replace("," + arg + ",", ",");
    saveAllowed();
    tgSend(chatId, "🚫 " + arg + " can no longer print.");
  } else if (cmd == "/who") {
    String list = allowedCsv.substring(1);
    list.replace(",", "\n");
    list.trim();
    tgSend(chatId, list.length() ? "People allowed (besides you):\n" + list : "Nobody but you for now.");
  } else if (cmd == "/accents" && (arg == "on" || arg == "test")) {
    jobBegin(chatId);
    printerPrepareMode(0);
    printWrapped("Accent test: which line is right?");
    for (int m = 1; m < ACCENT_IMAGE; m++) {
      printerPrepareMode(m);
      for (const std::string& line : missive::wrap(std::to_string(m) + " : " + missive::toPrinter(ACCENT_SAMPLE, kAccent[m].enc), COLS,
                                                   kAccent[m].enc == missive::ENC_GB2312)) {
        printer.println(line.c_str());
      }
      feedWatchdog();
    }
    printerPrepareMode(0);
    printGlyphLines(textLines(std::to_string(ACCENT_IMAGE) + " : " + ACCENT_SAMPLE));
    printerPrepare();
    endFeed();
    jobEnd();
    tgSend(chatId, String("A test page just came out, with ") + ACCENT_MODES + " numbered lines. Find the one where \"" + ACCENT_SAMPLE +
                   "\" is spelled right, then send /accents and its number (for example /accents 6). If none is right, send /accents off.");
  } else if (cmd == "/accents" && (arg == "off" || (arg.length() == 1 && arg[0] >= '1' && arg[0] < '1' + ACCENT_MODES))) {
    accentMode = (arg == "off") ? 0 : arg[0] - '0';
    prefs.putUChar("accent", (uint8_t)accentMode);
    jobBegin(chatId);
    printerPrepare();
    printText("Accents: é è ê à ç ù ô î ñ ü");
    endFeed();
    jobEnd();
    tgSend(chatId, accentMode ? "Accents set to line " + arg + ". A check line just came out: if é è à ç look right, you're done."
                              : String("Accents off: é becomes e, ç becomes c."));
  } else if (cmd == "/image" && (arg == "raster" || arg == "columns" || arg == "adafruit")) {
    imageMode = arg;
    prefs.putString("imgmode", imageMode);
    jobBegin(chatId);
    printerPrepare();
    printWrapped(std::string("Image mode test \"") + arg.c_str() + "\":");
    printTestStrip();
    endFeed();
    jobEnd();
    tgSend(chatId, "Image mode: " + imageMode + ". A test strip just came out. If you see a checkerboard, hatching and bars, this is the right mode: send your photo again. If you see random characters, try another one (/image raster, /image columns or /image adafruit).");
  } else if (cmd == "/margin" && isDigits(arg) && arg.length() <= 2 && arg.toInt() <= 20) {
    endFeedLines = (uint8_t)arg.toInt();
    prefs.putUChar("marge", endFeedLines);
    jobBegin(chatId);
    printerPrepare();
    printText("End margin: " + String(endFeedLines) + " lines. This whole sentence should be visible.");
    endFeed();
    jobEnd();
    tgSend(chatId, "📏 Margin set: " + String(endFeedLines) + " lines of paper after each message. A test line just came out: if its end is still hidden, send a bigger number (for example /margin " +
                   String(endFeedLines + 3 > 20 ? 20 : endFeedLines + 3) + ").");
  } else if (cmd == "/band" && isDigits(arg) && arg.length() <= 3 && arg.toInt() >= 1 && arg.toInt() <= 255) {
    bandRows = (uint8_t)arg.toInt();
    prefs.putUChar("bande", bandRows);
    tgSend(chatId, "🧪 Photos are now sent in bands of " + arg + " rows. Send the same photo again to compare the white lines (default: /band 24).");
  } else if (cmd == "/flag" && arg == "up") {
    flagDownTimer.detach();
    flagMove(FLAG_UP_DEG);
    tgSend(chatId, "🚩 Flag up. It stays up until /flag down.");
  } else if (cmd == "/flag" && arg == "down") {
    flagDownTimer.detach();
    flagDown();
    tgSend(chatId, "🏳️ Flag down.");
  } else if (cmd == "/flag" && arg.length() == 0) {
    flagUp();
    tgSend(chatId, String("🚩 Flag up, back down in ") + FLAG_SECONDS + " seconds.");
  } else if (cmd == "/photo" && arg.length() == 1 && arg[0] >= '1' && arg[0] <= '5') {
    photoLevel = (uint8_t)(arg[0] - '0');
    prefs.putUChar("photo", photoLevel);
    tgSend(chatId, "📷 Photo brightness: " + arg + " of 5. Send a photo to check. Still too dark? Go up (/photo " + String(photoLevel < 5 ? photoLevel + 1 : 5) + "). Too pale? Go down.");
  } else if (cmd == "/timezone" && (arg == "paris" || arg == "sf")) {
    tzName = arg;
    prefs.putString("tz", tzName);
    applyTimezone();
    tgSend(chatId, "🕐 Printed time: " + tzName + ".");
  } else {
    tgSend(chatId, "Unknown command. Send /help for the list.");
  }
}

// ---------------------------------------------------------------- messages

// Choisit la taille de photo à imprimer : la plus petite qui couvre la largeur
// du papier, puis en secours la plus grande en dessous.
int pickPhotoSizes(JsonArrayConst sizes, String* out) {
  int bestW = 0, fallbackW = 0, maxW = 0;
  const char* best = NULL;
  const char* fallback = NULL;
  const char* largest = NULL;
  for (JsonObjectConst s : sizes) {
    int w = s["width"] | 0;
    const char* id = s["file_id"] | (const char*)NULL;
    if (!id) continue;
    if (w > maxW) { maxW = w; largest = id; }
    if (w >= MISSIVE_PRINT_W && (best == NULL || w < bestW)) { bestW = w; best = id; }
  }
  if (best == NULL) { best = largest; bestW = maxW; }
  if (best == NULL) return 0;
  for (JsonObjectConst s : sizes) {
    int w = s["width"] | 0;
    const char* id = s["file_id"] | (const char*)NULL;
    if (id && w < bestW && w > fallbackW) { fallbackW = w; fallback = id; }
  }
  int n = 0;
  out[n++] = best;
  if (fallback) out[n++] = fallback;
  return n;
}

void askAccess(const String& chatId, const String& name, const char* username) {
  tgSend(chatId, "🔒 This printer is private. I told its owner: try again once they have added you.");
  if (lastAsked == chatId) return;
  lastAsked = chatId;
  String who = name;
  if (username && *username) who += String(" (@") + username + ")";
  tgSend(OWNER_ID, "🔔 " + who + " wants to print on Missive.\nTo allow them, send: /ok " + chatId);
}

void handleMessage(JsonObjectConst msg) {
  if (strcmp(msg["chat"]["type"] | "", "private") != 0) return;
  const String chatId = idString(msg["chat"]["id"]);
  const String name = msg["from"]["first_name"] | "?";
  const time_t when = (time_t)(msg["date"] | 0L);
  const String text = msg["text"] | "";
  const String caption = msg["caption"] | "";

  if (!isAllowed(chatId)) {
    askAccess(chatId, name, msg["from"]["username"] | "");
    return;
  }
  if (text.startsWith("/")) {
    handleCommand(chatId, text);
    return;
  }
  if (text.length()) {
    jobText(chatId, name, when, text);
    return;
  }

  String ids[3];
  int n = 0;
  if (msg["photo"].is<JsonArrayConst>()) {
    n = pickPhotoSizes(msg["photo"].as<JsonArrayConst>(), ids);
  } else if (msg["document"].is<JsonObjectConst>()) {
    JsonObjectConst doc = msg["document"];
    const String fileName = doc["file_name"] | "";
    const char* mime = doc["mime_type"] | "";
    const char* id = doc["file_id"] | (const char*)NULL;
    if (isOwner(chatId) && caption == "/update" && fileName.endsWith(".bin") && id) {
      jobUpdate(chatId, id);
      return;
    }
    if (id && strcmp(mime, "image/jpeg") == 0 && (doc["file_size"] | 0L) <= MAX_JPEG_FILE) ids[n++] = id;
    const char* thumb = doc["thumbnail"]["file_id"] | (const char*)NULL;
    if (thumb && strncmp(mime, "image/", 6) == 0) ids[n++] = thumb;
  }
  if (n > 0) {
    jobPhoto(chatId, name, when, ids, n, caption);
    return;
  }
  tgSend(chatId, "I can only print text and photos 🙂");
}

void pollTelegram() {
  JsonDocument req, resp;
  req["offset"] = nextOffset;
  req["limit"] = 1;
  req["timeout"] = POLL_SECONDS;
  req["allowed_updates"][0] = "message";
  if (!tgCall("getUpdates", req, resp, (POLL_SECONDS + 15) * 1000UL)) {
    pollFailures++;
    if (millis() - lastPollOk > POLL_DEAD_RESTART_MS) ESP.restart();
    uint32_t wait = 2000UL * pollFailures;
    delay(wait > 30000UL ? 30000UL : wait);
    return;
  }
  pollFailures = 0;
  lastPollOk = millis();
  if (!otaConfirmed) {
    otaConfirmed = true;
    esp_ota_mark_app_valid_cancel_rollback();
  }
  for (JsonObjectConst upd : resp["result"].as<JsonArrayConst>()) {
    // Le message est acquitté AVANT d'être traité : s'il fait planter
    // l'impression, il ne reviendra pas en boucle au redémarrage.
    nextOffset = upd["update_id"].as<long long>() + 1;
    prefs.putLong64("offset", nextOffset);
    if (upd["message"].is<JsonObjectConst>()) handleMessage(upd["message"]);
  }
  if (ESP.getMaxAllocHeap() < MIN_HEAP_BLOCK) ESP.restart();   // mémoire trop morcelée : on repart propre
}

// Première connexion après un démarrage : prévenir, et signaler une impression interrompue.
void announceOnline() {
  announced = true;
  lastPollOk = millis();
  const bool powerOn = esp_reset_reason() == ESP_RST_POWERON;
  if (powerOn || prefs.getBool("justcfg", false)) {
    prefs.remove("justcfg");
    printNote((String("Missive is connected to WiFi \"") + missive::toPrinter(WiFi.SSID().c_str(), false).c_str() + "\". Ready to print.").c_str());
  }
  String job = prefs.getString("job", "");
  if (job.length()) {
    prefs.remove("job");
    tgSend(job, "⚠️ I restarted while printing your last message. If it didn't come out in full, send it again.");
  }
  tgSend(OWNER_ID, String("🖨 Missive v") + FW_VERSION + " is online (" + resetReasonText() + ", WiFi " + WiFi.SSID() + ").");
}

// ---------------------------------------------------------------- réglage du WiFi

String htmlEscape(const String& s) {
  String o = s;
  o.replace("&", "&amp;");
  o.replace("<", "&lt;");
  o.replace(">", "&gt;");
  o.replace("\"", "&quot;");
  return o;
}

const char PORTAL_HEAD[] PROGMEM =
  "<!doctype html><html lang=en><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
  "<title>Missive</title><style>body{font:17px system-ui,sans-serif;margin:2em auto;max-width:22em;padding:0 1em;color:#222}"
  "select,input,button{font:inherit;width:100%;padding:.7em;margin:.3em 0 1.1em;box-sizing:border-box;border:1px solid #999;border-radius:8px}"
  "button{background:#222;color:#fff;border:0}</style><h2>Missive</h2>";

void portalPage() {
  String page = FPSTR(PORTAL_HEAD);
  page += "<p>Pick the WiFi network for the printer.</p><form method=post action=/save><label>Network<select name=s>";
  int n = WiFi.scanNetworks();
  for (int i = 0; i < n; i++) {
    String ssid = htmlEscape(WiFi.SSID(i));
    if (ssid.length() && page.indexOf("'" + ssid + "'") < 0) page += "<option value='" + ssid + "'>" + ssid + "</option>";
  }
  WiFi.scanDelete();
  page += "</select></label><label>Password<input name=p type=text autocapitalize=off autocorrect=off></label><button>Connect</button></form>";
  portalServer.send(200, "text/html; charset=utf-8", page);
}

void portalSave() {
  String ssid = portalServer.arg("s"), pass = portalServer.arg("p");
  if (ssid.length() == 0) {
    portalServer.sendHeader("Location", "/");
    portalServer.send(302, "text/plain", "");
    return;
  }
  prefs.putString("w_ssid", ssid);
  prefs.putString("w_pass", pass);
  prefs.putBool("justcfg", true);
  String page = FPSTR(PORTAL_HEAD);
  page += "<p>Saved. Missive restarts and connects to \"" + htmlEscape(ssid) + "\".</p><p>If the password is right, it prints a line within a minute. If not, the Missive-Setup network comes back.</p>";
  portalServer.send(200, "text/html; charset=utf-8", page);
  delay(1500);
  ESP.restart();
}

void portalRedirect() {
  portalServer.sendHeader("Location", "http://192.168.4.1/");
  portalServer.send(302, "text/plain", "");
}

void startPortal() {
  portalActive = true;
  portalLastTry = millis();
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(SETUP_AP_NAME);
  dnsServer.start(53, "*", WiFi.softAPIP());
  portalServer.on("/", HTTP_GET, portalPage);
  portalServer.on("/save", HTTP_POST, portalSave);
  portalServer.onNotFound(portalRedirect);
  portalServer.begin();
  Serial.println("[wifi] no known network, setup open on " SETUP_AP_NAME);
  if (rtcPortalNotice != RTC_MAGIC) {   // une seule notice papier par mise sous tension
    rtcPortalNotice = RTC_MAGIC;
    printNote("Missive can't find the WiFi.\n\n"
              "1. On your phone, join the WiFi network \"" SETUP_AP_NAME "\".\n"
              "2. A page opens by itself (if not, go to 192.168.4.1).\n"
              "3. Pick your WiFi, type its password, confirm.");
  }
}

void stopPortal() {
  dnsServer.stop();
  portalServer.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  portalActive = false;
}

void portalLoop() {
  dnsServer.processNextRequest();
  portalServer.handleClient();
  // Le WiFi connu est peut-être revenu (box redémarrée) : on retente tant que personne n'est sur la page.
  if (millis() - portalLastTry > PORTAL_RETRY_MS && WiFi.softAPgetStationNum() == 0) {
    portalLastTry = millis();
    if (wifiMulti.run(8000) == WL_CONNECTED) stopPortal();
  }
  delay(5);
}

// ---------------------------------------------------------------- démarrage

void setup() {
  ledcAttach(FLAG_PIN, 50, 14);
  flagDown();
  Serial.begin(115200);
  Serial.println("\n--- Missive v" FW_VERSION " ---");
  if (esp_reset_reason() == ESP_RST_POWERON) rtcPortalNotice = 0;

  prefs.begin("missive", false);
  nextOffset = prefs.getLong64("offset", 0);
  accentMode = prefs.getUChar("accent", ACCENT_IMAGE);
  if (accentMode > ACCENT_MODES) accentMode = ACCENT_IMAGE;
  allowedCsv = prefs.getString("allowed", ",");
  tzName = prefs.getString("tz", DEFAULT_TZ);
  imageMode = prefs.getString("imgmode", "raster");
  endFeedLines = prefs.getUChar("marge", END_FEED_LINES);
  photoLevel = prefs.getUChar("photo", PHOTO_LEVEL);
  bandRows = prefs.getUChar("bande", 24);
  if (bandRows < 1) bandRows = 24;
  if (photoLevel < 1 || photoLevel > 5) photoLevel = PHOTO_LEVEL;
  if (endFeedLines > 20) endFeedLines = END_FEED_LINES;
  applyTimezone();

  printerSerial.begin(PRINTER_BAUD, SERIAL_8N1, RX_PIN, TX_PIN);
  printer.begin();
  delay(600);
  int st = printerStatus();
  paperSense = (st >= 0) && !(st & 0x04);   // elle répond, et dit qu'il y a du papier : la mesure est fiable
  Serial.printf("[printer] status %d, paper sensing %s\n", st, paperSense ? "on" : "off");

  setupWatchdog();

  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setHostname("missive");
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);
  String ssid = prefs.getString("w_ssid", ""), pass = prefs.getString("w_pass", "");
  if (ssid.length()) wifiMulti.addAP(ssid.c_str(), pass.length() ? pass.c_str() : NULL);
  wifiMulti.addAP(WIFI_SSID, WIFI_PASS);

  tls.setCACert(TELEGRAM_CA);
  tls.setHandshakeTimeout(30);
  http.setReuse(true);

  uint32_t t0 = millis();
  while (wifiMulti.run(8000) != WL_CONNECTED && millis() - t0 < WIFI_BOOT_MS) feedWatchdog();
  if (WiFi.status() != WL_CONNECTED) startPortal();
}

void loop() {
  feedWatchdog();
  if (portalActive) {
    portalLoop();
    return;
  }
  if (WiFi.status() != WL_CONNECTED) {
    if (wifiLostAt == 0) wifiLostAt = millis();
    tls.stop();
    wifiMulti.run(8000);
    if (WiFi.status() != WL_CONNECTED && millis() - wifiLostAt > WIFI_LOST_RESTART_MS) ESP.restart();
    return;
  }
  wifiLostAt = 0;
  if (!announced) announceOnline();
  pollTelegram();
}
