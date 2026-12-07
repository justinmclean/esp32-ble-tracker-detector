// BLE tracker detector on the M5Stack CoreS3 / CoreS3 SE: finds item trackers (AirTags,
// SmartTags, Tiles, Google Find My Device tags, Chipolos) that stay with you, then helps you
// walk to one. It only listens: it scans passively and sends nothing.
//
// Trackers advertise over Bluetooth Low Energy several times a second so that phones nearby
// can report where they are. Each maker's adverts have a fixed shape:
//   - Apple Find My: maker data 0x004C, type 0x12. A long advert (0x19 bytes) means the
//     tracker is away from its owner; a short one means the owner's phone is close by.
//     Bits 4-5 of the status byte say what it is: AirTag, other Find My tag, AirPods, or
//     an Apple device.
//   - Samsung SmartTag: service data 0xFD5A.
//   - Tile: service 0xFEED or 0xFEEC.
//   - Google Find My Device: service data 0xFEAA, frame 0x40, or 0x41 when it is away from
//     its owner (unwanted tracking mode).
//   - Chipolo: service 0xFE33.
// A tracker someone slipped into your bag goes where you go. The detector notes, minute by
// minute, which trackers it hears. One heard in most minutes for 10 minutes or more is
// "with you". Carry the CoreS3 with you (on a battery base or a power bank): a tracker in
// a cafe drops away when you leave; one in your bag doesn't.
// Tap a tracker to follow it: its signal strength, with Warmer and Colder.
//
// What it can't do: tell your own tracker from someone else's (an Apple tracker near its
// owner sends the short advert and is ignored, others can't be told apart), or follow a
// SmartTag for long, as it changes its address every 15 minutes.
//
// Yours: tap a tracker, then Mine. It is left out of "with you" and shown in blue, and kept
// across restarts (up to 32). Tiles keep their address, so this holds; trackers that change
// address come back as new ones.
//
// Privacy: addresses are scrambled with a random number picked on first start and kept in
// flash, so trackers marked as yours are known again after a restart. Only the scrambled
// values of those are stored.
//
// Serial: "log" prints the trackers every 5 s; "forget" clears the ones marked as yours;
// "fast" makes a minute 5 s, for demos; "shot" saves the screen; "tap X Y" touches it.
#include <M5Unified.h>
#include <NimBLEDevice.h>
#include "esp_random.h"
#include <Preferences.h>
#include <utility>

static const int WITH_YOU_MIN = 10;               // minutes heard over, before "with you"
static const float WITH_YOU_SHARE = 0.7f;         // share of those minutes it was heard in
static const int FORGET_MIN = 30;                 // not heard for 30 minutes: gone
static uint32_t minuteMs = 60000;                 // "fast": 5000

// ---- listening ---------------------------------------------------------------------------
enum Kind : uint8_t { AIRTAG, FINDMY, AIRPODS, APPLE, SMARTTAG, TILE, GOOGLE, CHIPOLO };
static const char *KIND[] = {"AirTag", "Find My tag", "AirPods", "Apple device",
                             "SmartTag", "Tile", "Google tag", "Chipolo"};

struct Advert { uint32_t key; int8_t rssi; Kind kind; bool away; };
static QueueHandle_t adverts;
static uint32_t salt;
static volatile uint32_t heard, dropped;

static uint32_t fnv(uint32_t h, const uint8_t *p, int n) {
  for (int i = 0; i < n; i++) { h ^= p[i]; h *= 16777619u; }
  return h;
}

static bool has16(const uint8_t *d, int n, uint16_t uuid) {
  for (int i = 0; i + 1 < n; i += 2)
    if ((d[i] | d[i + 1] << 8) == uuid) return true;
  return false;
}

// Reads the advert's parts (length, type, data) and works out if it is a tracker.
static bool classify(const uint8_t *p, int len, Kind &kind, bool &away) {
  for (int i = 0; i + 1 < len;) {
    int n = p[i];
    if (n == 0 || i + 1 + n > len) break;
    uint8_t type = p[i + 1];
    const uint8_t *d = p + i + 2;
    int dn = n - 1;
    if (type == 0xFF && dn >= 5 && d[0] == 0x4C && d[1] == 0x00 && d[2] == 0x12) {
      if (d[3] != 0x19) return false;             // short: its owner is close by
      static const Kind sub[] = {APPLE, AIRTAG, FINDMY, AIRPODS};
      kind = sub[(d[4] >> 4) & 3];
      away = true;
      return true;
    }
    if (type == 0x16 && dn >= 2) {                // service data: 16-bit UUID first
      uint16_t u = d[0] | d[1] << 8;
      if (u == 0xFD5A) { kind = SMARTTAG; away = false; return true; }
      if (u == 0xFEED || u == 0xFEEC) { kind = TILE; away = false; return true; }
      if (u == 0xFE33) { kind = CHIPOLO; away = false; return true; }
      if (u == 0xFEAA && dn >= 3 && (d[2] == 0x40 || d[2] == 0x41)) {
        kind = GOOGLE; away = d[2] == 0x41; return true;
      }
    }
    if ((type == 0x02 || type == 0x03) && (has16(d, dn, 0xFEED) || has16(d, dn, 0xFEEC))) {
      kind = TILE; away = false; return true;
    }
    if ((type == 0x02 || type == 0x03) && has16(d, dn, 0xFE33)) {
      kind = CHIPOLO; away = false; return true;
    }
    i += 1 + n;
  }
  return false;
}

class Scanned : public NimBLEScanCallbacks {
  void onResult(const NimBLEAdvertisedDevice *a) override {
    heard = heard + 1;
    const std::vector<uint8_t> &p = a->getPayload();
    Advert x;
    if (!classify(p.data(), p.size(), x.kind, x.away)) return;
    x.key = fnv(2166136261u ^ salt, a->getAddress().getVal(), 6);
    x.rssi = a->getRSSI();
    if (xQueueSend(adverts, &x, 0) != pdTRUE) dropped = dropped + 1;
  }
  void onScanEnd(const NimBLEScanResults &, int) override {
    NimBLEDevice::getScan()->start(0, false, true);   // keep going
  }
} scanned;

// ---- trackers ----------------------------------------------------------------------------
enum Verdict { NEW, PASSING, WITH_YOU };
static const char *VERDICT[] = {"new", "passing", "with you"};

struct Tracker {
  uint32_t key, id, first, last;                  // first, last: ms
  uint64_t minutes;                               // bit 0: heard this minute, bit 1: the one before...
  int8_t rssi;                                    // smoothed
  Kind kind;
  bool away, mine;
  Verdict verdict;
};
enum { MAXTRK = 120 };
static Tracker trk[MAXTRK];
static int nTrk;
static uint32_t nextId = 1;

// Trackers marked as yours: their scrambled addresses, kept in flash.
enum { MAXMINE = 32 };
static Preferences prefs;
static uint32_t mine[MAXMINE];
static int nMine;

static bool isMine(uint32_t key) {
  for (int i = 0; i < nMine; i++) if (mine[i] == key) return true;
  return false;
}

static void setMine(Tracker &t, bool on) {
  int j = 0;
  for (int i = 0; i < nMine; i++) if (mine[i] != t.key) mine[j++] = mine[i];
  nMine = j;
  if (on) {
    if (nMine == MAXMINE) memmove(mine, mine + 1, --nMine * sizeof mine[0]);   // oldest goes
    mine[nMine++] = t.key;
  }
  t.mine = on;
  prefs.putBytes("mine", mine, nMine * sizeof mine[0]);
}

static void add(const Advert &x, uint32_t now) {
  Tracker *t = nullptr;
  for (int i = 0; i < nTrk; i++)
    if (trk[i].key == x.key) { t = &trk[i]; break; }
  if (!t) {
    int i = nTrk;
    if (nTrk == MAXTRK) {                         // full: the one heard longest ago goes
      i = 0;
      for (int j = 1; j < nTrk; j++) if (trk[j].last < trk[i].last) i = j;
    } else nTrk++;
    t = &trk[i];
    *t = {};
    t->key = x.key;
    t->id = nextId++;
    t->first = now;
    t->rssi = x.rssi;
    t->mine = isMine(x.key);
  }
  t->kind = x.kind;
  t->away = x.away;
  t->last = now;
  t->minutes |= 1;
  t->rssi = (3 * t->rssi + x.rssi) / 4;
}

static int minutesOver(const Tracker &t, uint32_t now) {
  int m = (now - t.first) / minuteMs + 1;
  return m > 64 ? 64 : m;
}

static int minutesHeard(const Tracker &t, uint32_t now) {
  int m = minutesOver(t, now);
  uint64_t mask = m >= 64 ? ~0ull : (1ull << m) - 1;
  return __builtin_popcountll(t.minutes & mask);
}

// Once a minute: shift the record along, judge, and forget the ones long gone.
static void newMinute(uint32_t now) {
  int j = 0;
  for (int i = 0; i < nTrk; i++) {
    Tracker &t = trk[i];
    if (now - t.last > FORGET_MIN * minuteMs) continue;
    int over = minutesOver(t, now), got = minutesHeard(t, now);
    t.verdict = over < WITH_YOU_MIN ? NEW : got >= WITH_YOU_SHARE * over ? WITH_YOU : PASSING;
    t.minutes <<= 1;
    trk[j++] = t;
  }
  nTrk = j;
}

static void name(const Tracker &t, char *out, int size) {
  snprintf(out, size, "%s %lu%s", KIND[t.kind], (unsigned long)t.id, t.mine ? ", yours" : "");
}

// The trackers worth showing: with you, then new, then passing, then yours; within each,
// first heard first, so rows stay put while you page through them.
static int shown[MAXTRK], nShown;
static int rank(const Tracker &t) { return t.mine ? -1 : t.verdict == WITH_YOU ? 2 : t.verdict == NEW ? 1 : 0; }
static void pickShown(uint32_t now) {
  nShown = 0;
  for (int i = 0; i < nTrk; i++)
    if (now - trk[i].last < 3 * minuteMs || trk[i].verdict == WITH_YOU) shown[nShown++] = i;
  for (int a = 1; a < nShown; a++)
    for (int b = a; b > 0; b--) {
      const Tracker &x = trk[shown[b]], &y = trk[shown[b - 1]];
      if (rank(x) < rank(y) || (rank(x) == rank(y) && x.id >= y.id)) break;
      std::swap(shown[b], shown[b - 1]);
    }
}

// ---- screen ------------------------------------------------------------------------------
static int W, H;
static const int TOP_H = 44, AREA_Y = 48, AREA_H = 218, BTN_Y = 272, BTN_H = 42;
static const int LIST_Y = 50, ROW_H = 26, ROWS = 6;  // list rows: y in the area
static M5Canvas canvas(&M5.Display);
static uint32_t following;                         // tracker id followed, 0: none
static int top;                                    // first row shown, for paging

static void drawTop(const char *l1, const char *l2) {
  M5.Display.fillRect(0, 0, W, TOP_H, TFT_NAVY);
  M5.Display.setTextColor(TFT_WHITE, TFT_NAVY);
  M5.Display.setTextDatum(top_left);
  M5.Display.setFont(&fonts::FreeSansBold9pt7b);
  M5.Display.drawString(l1, 8, 4);
  M5.Display.setFont(&fonts::Font2);
  M5.Display.drawString(l2, 8, 25);
}

static void drawButton(int x, int w, const char *label, uint16_t bg) {
  M5.Display.fillRoundRect(x, BTN_Y, w, BTN_H, 8, bg);
  M5.Display.setTextColor(TFT_WHITE, bg);
  M5.Display.setTextDatum(middle_center);
  M5.Display.setFont(&fonts::FreeSansBold9pt7b);
  M5.Display.drawString(label, x + w / 2, BTN_Y + BTN_H / 2);
}

static uint16_t colourOf(const Tracker &t) {
  if (t.mine) return 0x64BF;                      // light blue
  return t.verdict == WITH_YOU ? TFT_RED : t.verdict == NEW ? (t.away ? TFT_ORANGE : TFT_YELLOW) : TFT_DARKGREY;
}

static void drawList(uint32_t now) {
  char s[64];
  canvas.fillSprite(TFT_BLACK);
  int withYou = 0;
  for (int i = 0; i < nTrk; i++) withYou += trk[i].verdict == WITH_YOU && !trk[i].mine;
  pickShown(now);
  canvas.setTextDatum(middle_center);
  canvas.setFont(&fonts::FreeSansBold12pt7b);
  if (withYou) {
    canvas.setTextColor(TFT_RED);
    snprintf(s, sizeof s, withYou == 1 ? "1 tracker with you" : "%d trackers with you", withYou);
  } else if (now < WITH_YOU_MIN * minuteMs) {
    canvas.setTextColor(TFT_LIGHTGREY);
    snprintf(s, sizeof s, "Listening, %lu of %d min", (unsigned long)(now / minuteMs), WITH_YOU_MIN);
  } else {
    canvas.setTextColor(TFT_GREEN);
    strcpy(s, "No tracker with you");
  }
  canvas.drawString(s, W / 2, 16);
  canvas.setFont(&fonts::Font2);
  canvas.setTextColor(TFT_DARKGREY);
  if (top > (nShown - 1) / ROWS * ROWS) top = (nShown - 1) / ROWS * ROWS;
  if (top < 0) top = 0;
  if (nShown > ROWS)
    snprintf(s, sizeof s, "%d-%d of %d nearby. Tap to follow.", top + 1, min(top + ROWS, nShown), nShown);
  else snprintf(s, sizeof s, "%d trackers nearby. Tap to follow.", nShown);
  canvas.drawString(s, W / 2, 38);
  for (int k = 0; k < ROWS && top + k < nShown; k++) {
    const Tracker &t = trk[shown[top + k]];
    int y = LIST_Y + k * ROW_H, my = y + (ROW_H - 3) / 2;
    canvas.fillRoundRect(2, y, W - 4, ROW_H - 3, 5, 0x18E3);
    canvas.fillCircle(12, my, 5, colourOf(t));
    canvas.setTextDatum(middle_left);
    canvas.setTextColor(TFT_WHITE);
    name(t, s, sizeof s);
    canvas.drawString(s, 22, my);
    int over = minutesOver(t, now);
    if (minuteMs != 60000) snprintf(s, sizeof s, "%d/%d", minutesHeard(t, now), over);
    else snprintf(s, sizeof s, "%d of %d min", minutesHeard(t, now), over);
    canvas.setTextDatum(middle_right);
    canvas.setTextColor(TFT_LIGHTGREY);
    canvas.drawString(s, W - 8, my);
  }
  if (!nShown && now >= 5000) {
    canvas.setTextDatum(middle_center);
    canvas.setTextColor(TFT_DARKGREY);
    canvas.drawString("No trackers heard.", W / 2, 110);
    canvas.drawString("Keep it with you as you move.", W / 2, 128);
  }
  canvas.pushSprite(0, AREA_Y);
}

// Following one tracker: its signal strength, big, and whether it is getting stronger.
static void drawFollow(const Tracker &t, uint32_t now) {
  static int8_t before[30];                         // a reading a second, for "warmer"
  static int nBefore;
  static uint32_t lastSample, lastId;
  if (lastId != t.id) { nBefore = 0; lastId = t.id; }
  if (now - lastSample >= 1000) {
    lastSample = now;
    if (nBefore == 30) memmove(before, before + 1, 29), nBefore--;
    before[nBefore++] = t.rssi;
  }
  char s[64];
  canvas.fillSprite(TFT_BLACK);
  canvas.setTextDatum(middle_center);
  canvas.setFont(&fonts::FreeSans9pt7b);
  canvas.setTextColor(colourOf(t));
  name(t, s, sizeof s);
  canvas.drawString(s, W / 2, 12);
  canvas.setFont(&fonts::Font2);
  canvas.setTextColor(TFT_LIGHTGREY);
  snprintf(s, sizeof s, "%s%s, heard %d of %d min", VERDICT[t.verdict], t.away ? ", away from owner" : "",
           minutesHeard(t, now), minutesOver(t, now));
  canvas.drawString(s, W / 2, 32);
  bool heardNow = now - t.last < 5000;
  canvas.setFont(&fonts::FreeSansBold24pt7b);
  canvas.setTextColor(heardNow ? TFT_WHITE : TFT_DARKGREY);
  snprintf(s, sizeof s, "%d", t.rssi);
  canvas.drawString(s, W / 2, 76);
  canvas.setFont(&fonts::Font2);
  canvas.drawString(heardNow ? "dBm: higher is closer" : "not heard in the last few seconds", W / 2, 106);
  // Strength bar: -100 dBm empty, -40 full.
  int fill = constrain((t.rssi + 100) * (W - 24) / 60, 0, W - 24);
  canvas.drawRoundRect(12, 120, W - 24, 22, 5, TFT_DARKGREY);
  canvas.fillRoundRect(12, 120, fill, 22, 5, t.rssi > -60 ? TFT_RED : t.rssi > -75 ? TFT_ORANGE : TFT_CYAN);
  // Warmer or colder: the last 3 s against the 3 s before.
  if (nBefore >= 6) {
    float a = 0, b = 0;
    for (int i = 0; i < 3; i++) a += before[nBefore - 1 - i], b += before[nBefore - 4 - i];
    float diff = (a - b) / 3;
    canvas.setFont(&fonts::FreeSansBold12pt7b);
    canvas.setTextColor(diff > 3 ? TFT_RED : diff < -3 ? TFT_CYAN : TFT_LIGHTGREY);
    canvas.drawString(diff > 3 ? "Warmer" : diff < -3 ? "Colder" : "Same", W / 2, 162);
  }
  // The last 30 s of signal strength.
  int gy = 180, gh = 36;
  canvas.drawRect(0, gy, W, gh, 0x2104);
  for (int i = 1; i < nBefore; i++) {
    int x0 = (i - 1) * (W - 1) / 29, x1 = i * (W - 1) / 29;
    int y0 = gy + gh - 2 - constrain((before[i - 1] + 100) * (gh - 4) / 60, 0, gh - 4);
    int y1 = gy + gh - 2 - constrain((before[i] + 100) * (gh - 4) / 60, 0, gh - 4);
    canvas.drawLine(x0, y0, x1, y1, TFT_CYAN);
  }
  canvas.pushSprite(0, AREA_Y);
}

static void screenshot() {
  static uint16_t row[320];
  Serial.printf("SHOT %d %d\n", W, H);
  for (int y = 0; y < H; y++) {
    M5.Display.readRect(0, y, W, 1, row);
    Serial.write((const uint8_t *)row, W * 2);
  }
  Serial.flush();
}

// ---- input -------------------------------------------------------------------------------
static int fakeX = -1, fakeY = -1;                // "tap X Y" over serial: a touch there
static bool logging;
static bool clicked(int &x, int &y) {
  static char line[24];
  static int len;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') {
      line[len] = 0;
      if (!strcmp(line, "shot")) screenshot();
      if (!strcmp(line, "log")) logging = !logging;
      if (!strcmp(line, "forget")) {
        nMine = 0;
        prefs.remove("mine");
        for (int i = 0; i < nTrk; i++) trk[i].mine = false;
        Serial.println("no trackers marked as yours");
      }
      if (!strcmp(line, "fast")) {
        minuteMs = minuteMs == 60000 ? 5000 : 60000;
        Serial.printf("a minute is now %lu s\n", (unsigned long)minuteMs / 1000);
      }
      if (!strncmp(line, "tap ", 4)) sscanf(line + 4, "%d %d", &fakeX, &fakeY);
      len = 0;
    } else if (len < 23) line[len++] = c;
  }
  M5.update();
  if (fakeX >= 0) { x = fakeX; y = fakeY; fakeX = -1; return true; }
  auto t = M5.Touch.getDetail();
  if (!t.wasClicked()) return false;
  x = t.x;
  y = t.y;
  return true;
}

static void printTrackers(uint32_t now) {
  Serial.printf("--- %d trackers, %u adverts heard, %u dropped\n", nTrk, (unsigned)heard, (unsigned)dropped);
  pickShown(now);
  for (int k = 0; k < nShown; k++) {
    const Tracker &t = trk[shown[k]];
    char s[40];
    name(t, s, sizeof s);
    Serial.printf("  %-18s %-8s %-5s %-5s %4d dBm  heard %2d of %2d min  %lu s ago\n", s, VERDICT[t.verdict],
                  t.away ? "away" : "", t.mine ? "mine" : "", t.rssi, minutesHeard(t, now), minutesOver(t, now),
                  (unsigned long)(now - t.last) / 1000);
  }
}

static Tracker *findId(uint32_t id) {
  for (int i = 0; i < nTrk; i++)
    if (trk[i].id == id) return &trk[i];
  return nullptr;
}

static void drawMineButton() {
  Tracker *f = findId(following);
  bool on = f && f->mine;
  drawButton(W / 2 + 3, W / 2 - 9, on ? "Not mine" : "Mine", on ? TFT_BLUE : TFT_DARKGREY);
}

static void showList() {
  following = 0;
  M5.Display.fillRect(0, BTN_Y, W, H - BTN_Y, TFT_BLACK);
  drawButton(6, W / 2 - 9, "Up", TFT_DARKGREY);
  drawButton(W / 2 + 3, W / 2 - 9, "Down", TFT_DARKGREY);
  drawTop("BLE tracker detector", "Listening only. Carry it with you.");
}

// ---- main ----------------------------------------------------------------------------------
void setup() {
  M5.begin();
  Serial.begin(115200);
  M5.Display.setRotation(1);
  W = M5.Display.width();
  H = M5.Display.height();
  M5.Display.fillScreen(TFT_BLACK);
  canvas.setPsram(true);
  canvas.createSprite(W, AREA_H);
  prefs.begin("trackers");
  salt = prefs.getUInt("salt", 0);
  if (!salt) { salt = esp_random() | 1; prefs.putUInt("salt", salt); }
  nMine = prefs.getBytes("mine", mine, sizeof mine) / sizeof mine[0];
  adverts = xQueueCreate(256, sizeof(Advert));
  NimBLEDevice::init("");
  NimBLEScan *scan = NimBLEDevice::getScan();
  scan->setScanCallbacks(&scanned, true);         // every advert, not just the first
  scan->setActiveScan(false);                     // passive: never asks anything back
  scan->setInterval(100);
  scan->setWindow(100);
  scan->start(0, false, true);
  showList();
}

void loop() {
  uint32_t now = millis();
  static uint32_t lastDraw, lastLog, lastMinute;
  Advert x;
  while (xQueueReceive(adverts, &x, 0)) add(x, now);
  if (now - lastMinute >= minuteMs) {
    lastMinute = now;
    newMinute(now);
  }
  Tracker *t = following ? findId(following) : nullptr;
  if (following && !t) showList();                // forgotten: back to the list
  int cx, cy;
  if (clicked(cx, cy)) {
    if (following && cy >= BTN_Y && cx < W / 2) showList();
    else if (following && cy >= BTN_Y) {
      if (Tracker *f = findId(following)) setMine(*f, !f->mine);
      drawMineButton();
    }
    else if (!following && cy >= BTN_Y) top += cx < W / 2 ? -ROWS : ROWS;   // clamped when drawn
    else if (!following) {
      int k = (cy - AREA_Y - LIST_Y) / ROW_H;
      if (cy >= AREA_Y + LIST_Y && k < ROWS && top + k < nShown) {
        following = trk[shown[top + k]].id;
        drawTop("Following", "Walk around: higher is closer.");
        drawButton(6, W / 2 - 9, "Back", TFT_DARKGREY);
        drawMineButton();
      }
    }
    lastDraw = 0;
  }
  if (now - lastDraw >= 500) {
    lastDraw = now;
    t = following ? findId(following) : nullptr;
    if (t) drawFollow(*t, now); else drawList(now);
  }
  if (logging && now - lastLog >= 5000) { lastLog = now; printTrackers(now); }
  delay(2);
}
