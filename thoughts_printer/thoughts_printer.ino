// thoughts printer — polls savannahdu.com/api/print-queue and prints new rows.
// Libraries: "Adafruit Thermal Printer Library", "ArduinoJson" (v7). Board: ESP32 Dev Module.
// Wiring: printer RX -> GPIO 17, printer GND -> ESP32 GND.

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include "Adafruit_Thermal.h"
#include "secrets.h"

// ── settings ─────────────────────────────────────────────────────────
const char*    QUEUE_URL        = "https://savannahdu.com/api/print-queue";
// const uint32_t POLL_MS          = 15UL * 60 * 1000;  // set to 1 min while testing
const uint32_t POLL_MS          = 1UL * 60 * 1000;  // set to 1 min while testing
const bool     PRINT_BACKLOG    = false; // first boot: false = mark existing print=yes rows as done
const int      COLS             = 32;    // characters per line on 58mm paper
const int      TOP_MARGIN_LINES = 2;     // blank space at the top for your clip
const int      RX_PIN = 16, TX_PIN = 17;

// ── state ────────────────────────────────────────────────────────────
Adafruit_Thermal printer(&Serial2);
Preferences prefs;

const int MAX_IDS = 1000;               // remembered printed ids (hashed), survives power loss
uint32_t printed[MAX_IDS];
int nPrinted = 0;

struct Pending { uint32_t id; uint32_t content; };
const int MAX_PENDING = 64;             // rows seen once, waiting to be unchanged on the next poll
Pending pending[MAX_PENDING];
int nPending = 0;

uint32_t lastPoll = 0;

// ── helpers ──────────────────────────────────────────────────────────
uint32_t fnv(const char* s) {
  uint32_t h = 2166136261u;
  while (*s) { h ^= (uint8_t)*s++; h *= 16777619u; }
  return h;
}

void loadPrinted() {
  prefs.begin("thoughts", false);
  if (prefs.isKey("ids")) {
    nPrinted = min((int)(prefs.getBytesLength("ids") / 4), MAX_IDS);
    prefs.getBytes("ids", printed, nPrinted * 4);
  }
}

bool isPrinted(uint32_t h) {
  for (int i = 0; i < nPrinted; i++) if (printed[i] == h) return true;
  return false;
}

void markPrinted(uint32_t h) {
  if (isPrinted(h)) return;
  if (nPrinted >= MAX_IDS) {             // drop the oldest
    memmove(printed, printed + 1, (MAX_IDS - 1) * 4);
    nPrinted--;
  }
  printed[nPrinted++] = h;
  prefs.putBytes("ids", printed, nPrinted * 4);
}

// The printer only knows ASCII: swap smart punctuation, drop emoji etc.
String toAscii(const String& in) {
  String out;
  out.reserve(in.length());
  size_t i = 0;
  while (i < in.length()) {
    uint8_t c = in[i];
    uint32_t cp; int len;
    if (c < 0x80)                { cp = c;        len = 1; }
    else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; len = 2; }
    else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; len = 3; }
    else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; len = 4; }
    else { i++; continue; }
    for (int k = 1; k < len && i + k < in.length(); k++) cp = (cp << 6) | (in[i + k] & 0x3F);
    i += len;

    if (cp == '\r') continue;
    if (cp < 0x80) { out += (char)cp; continue; }
    switch (cp) {
      case 0x2018: case 0x2019: case 0x2032: out += '\''; break;
      case 0x201C: case 0x201D:              out += '"';  break;
      case 0x2013: case 0x2014:              out += '-';  break;
      case 0x2026:                           out += "..."; break;
      case 0x00A0:                           out += ' ';  break;
      case 0x2022:                           out += '*';  break;
      default: break;
    }
  }
  return out;
}

// Word-wrap so lines break between words, not mid-word.
void printWrapped(const String& text) {
  int start = 0;
  while (start <= (int)text.length()) {
    int nl = text.indexOf('\n', start);
    if (nl < 0) nl = text.length();
    String para = text.substring(start, nl);
    start = nl + 1;

    if (para.length() == 0) { printer.println(); continue; }

    String line = "";
    int p = 0;
    while (p < (int)para.length()) {
      int sp = para.indexOf(' ', p);
      if (sp < 0) sp = para.length();
      String word = para.substring(p, sp);
      p = sp + 1;
      if (word.length() == 0) continue;

      while ((int)word.length() > COLS) {          // very long word: hard break
        if (line.length()) { printer.println(line); line = ""; }
        printer.println(word.substring(0, COLS));
        word = word.substring(COLS);
      }
      if (line.length() == 0)                                  line = word;
      else if ((int)(line.length() + 1 + word.length()) <= COLS) line += " " + word;
      else { printer.println(line); line = word; }
    }
    if (line.length()) printer.println(line);
  }
}

void printThought(const char* title, const char* content) {
  Serial.printf("printing: %s\n", title);
  printer.feed(TOP_MARGIN_LINES);
  printer.boldOn();
  printer.println(toAscii(title));
  printer.boldOff();
  printer.println("--------------------------------");
  printWrapped(toAscii(content));
  printer.feed(4);
}

void connectWifi() {
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  for (int i = 0; i < 40 && WiFi.status() != WL_CONNECTED; i++) delay(500);
  Serial.println(WiFi.status() == WL_CONNECTED ? "wifi ok" : "wifi failed");
}

// ── main work ────────────────────────────────────────────────────────
void poll() {
  if (WiFi.status() != WL_CONNECTED) {
    connectWifi();
    if (WiFi.status() != WL_CONNECTED) return;
  }

  WiFiClientSecure client;
  client.setInsecure();                   // skips certificate check; fine for this use
  HTTPClient http;
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  http.begin(client, QUEUE_URL);
  http.addHeader("Authorization", String("Bearer ") + PRINTER_TOKEN);
  int code = http.GET();
  if (code != 200) {
    Serial.printf("HTTP %d\n", code);
    http.end();
    return;
  }
  String body = http.getString();
  http.end();

  JsonDocument doc;
  if (deserializeJson(doc, body)) { Serial.println("bad json"); return; }
  JsonArray rows = doc.as<JsonArray>();

  // First boot: decide what to do with rows already marked print = yes.
  if (!prefs.getBool("seeded", false)) {
    prefs.putBool("seeded", true);
    if (!PRINT_BACKLOG) {
      for (JsonObject r : rows) markPrinted(fnv(r["id"] | ""));
      Serial.printf("first boot: marked %d existing rows as printed\n", nPrinted);
      return;
    }
  }

  // Print a row only once it looks the same on two polls in a row,
  // so a half-finished edit doesn't get printed.
  Pending next[MAX_PENDING];
  int nNext = 0;
  for (JsonObject r : rows) {
    const char* id      = r["id"]      | "";
    const char* title   = r["title"]   | "";
    const char* content = r["content"] | "";
    uint32_t idh = fnv(id);
    if (isPrinted(idh)) continue;

    uint32_t ch = fnv(content) ^ (fnv(title) * 31u);
    bool stable = false;
    for (int i = 0; i < nPending; i++)
      if (pending[i].id == idh && pending[i].content == ch) stable = true;

    if (stable) {
      printThought(title, content);
      markPrinted(idh);
    } else if (nNext < MAX_PENDING) {
      next[nNext++] = { idh, ch };
      Serial.printf("waiting one more poll: %s\n", title);
    }
  }
  memcpy(pending, next, sizeof(Pending) * nNext);
  nPending = nNext;
}

void setup() {
  Serial.begin(115200);
  Serial2.begin(9600, SERIAL_8N1, RX_PIN, TX_PIN);
  printer.begin();
  loadPrinted();
  connectWifi();
  poll();
  lastPoll = millis();
}

void loop() {
  if (millis() - lastPoll >= POLL_MS) {
    lastPoll = millis();
    poll();
  }
  delay(1000);
}
