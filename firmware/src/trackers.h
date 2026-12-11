// The trackers heard so far: how long each has been with you, and following one through a
// change of address. Plain C++, with nothing from the board, so it can be tested on a computer.
//
// Many trackers change their Bluetooth address every 15 minutes or so, and each new address
// looks like a new tracker. Three things can give a change away, surest first:
//   1. The new address sends exactly what the old one did.
//   2. It pings when the old one was due. A tracker pings at a steady rate (2 s, say) plus a
//      random 0 to 10 ms, so the next ping can be predicted closely.
//   3. It pings a little early: some Tiles restart their timer 0.1 to 0.4 s before a ping is
//      due when they change what they send as well as their address.
// Trackers differ, so each one's rate is learned from its own pings, and 2 and 3 are left out
// for one without a steady rate. They also need a good signal and a tracker that has already
// been with you for a few minutes: in a crowd, faint trackers and passers-by come and go all
// the time, and one leaving as another arrives looks just like a change.
// A match that isn't clear-cut is left alone, and one that proves wrong, as the old address is
// heard again, is undone.
#pragma once
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <utility>

static const int WITH_YOU_MIN = 10;               // minutes heard over, before "with you"
static const float WITH_YOU_SHARE = 0.7f;         // share of those minutes it was heard in
static const int FORGET_MIN = 30;                 // not heard for 30 minutes: gone
static uint32_t minuteMs = 60000;                 // "fast": 5000

static const int LINK_MIN = 5;                    // minutes with you, to match on timing
static const int LINK_RSSI = -85;                 // dBm, to match on timing
static const uint32_t LINK_WAIT_MS = 8000;        // the old address must stay quiet this long
static const uint32_t LINK_GAP_MS = 20000;        // longest silence between the two

enum Kind : uint8_t { AIRTAG, FINDMY, AIRPODS, APPLE, SMARTTAG, TILE, GOOGLE, CHIPOLO };
enum Verdict : uint8_t { NEW, PASSING, WITH_YOU };

// shape: which parts the advert has; content: what is in it (both scrambled). ms: when heard.
struct Advert { uint32_t key, shape, content, ms; int8_t rssi; Kind kind; bool away; };

struct Tracker {
  uint32_t key, id, first, last;                  // first, last: ms
  uint64_t minutes;                               // bit 0: heard this minute, bit 1: the one before...
  int8_t rssi;                                    // smoothed
  Kind kind;
  bool away, mine;
  Verdict verdict;
  // For following it through a change of address:
  uint32_t began;                                 // when this address was first heard, ms
  uint32_t shape, content, firstContent;
  uint32_t oldKey;                                // the address before this one, if any
  uint16_t gaps[8];                               // between its last pings, ms
  uint8_t nGaps, pings, changes;                  // pings: of this address, up to 255
  bool settled;                                   // done deciding if it was another tracker before
};
enum { MAXTRK = 600 };
static Tracker trk[MAXTRK];
static int nTrk;
static uint32_t nextId = 1;

static bool isMine(uint32_t key);

static int minutesOver(const Tracker &t, uint32_t now) {
  int m = (now - t.first) / minuteMs + 1;
  return m > 64 ? 64 : m;
}

static int minutesHeard(const Tracker &t, uint32_t now) {
  int m = minutesOver(t, now);
  uint64_t mask = m >= 64 ? ~0ull : (1ull << m) - 1;
  return __builtin_popcountll(t.minutes & mask);
}

// Its time with you starts again, from when this address was first heard.
static void startAgain(Tracker &t, uint32_t now) {
  t.first = t.began;
  int m = minutesOver(t, now);
  if (m < 64) t.minutes &= (1ull << m) - 1;
  t.id = nextId++;
  t.mine = isMine(t.key);
  t.verdict = NEW;
  t.oldKey = 0;
  t.changes = 0;
}

static void add(const Advert &x, uint32_t now) {
  Tracker *t = nullptr, *was = nullptr;
  for (int i = 0; i < nTrk; i++) {
    if (trk[i].key == x.key) { t = &trk[i]; break; }
    if (trk[i].oldKey == x.key) was = &trk[i];
  }
  if (!t) {
    int i = nTrk;
    if (nTrk == MAXTRK) {                         // full: the one heard longest ago goes
      i = 0;
      for (int j = 1; j < nTrk; j++) if (trk[j].last < trk[i].last) i = j;
      if (was == &trk[i]) was = nullptr;
    } else nTrk++;
    t = &trk[i];
    *t = {};
    t->key = x.key;
    t->first = t->began = t->last = x.ms;
    t->firstContent = x.content;
    t->rssi = x.rssi;
    if (was) {                                    // not a change of address after all
      t->id = was->id;
      t->first = was->first;
      t->minutes = was->minutes;
      t->mine = was->mine;
      t->verdict = was->verdict;
      t->settled = true;
      startAgain(*was, now);
    } else {
      t->id = nextId++;
      t->mine = isMine(x.key);
    }
  }
  uint32_t gap = x.ms - t->last;
  if (gap >= 300 && gap < 65536) {                // closer ones are the same ping, or a burst
    t->gaps[t->nGaps % 8] = gap;
    if (++t->nGaps == 16) t->nGaps = 8;
  }
  if (t->pings < 255) t->pings++;
  t->kind = x.kind;
  t->away = x.away;
  t->shape = x.shape;
  t->content = x.content;
  t->last = x.ms;
  t->minutes |= 1;
  t->rssi = (3 * t->rssi + x.rssi) / 4;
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

// ---- changes of address ------------------------------------------------------------------
// The time between a tracker's pings, ms, or 0 if it isn't steady or isn't known yet. Missed
// pings leave gaps of two or more pings' length.
static float pingMs(const Tracker &t) {
  int n = t.nGaps < 8 ? t.nGaps : 8;
  if (n < 5) return 0;
  uint16_t least = 65535;
  for (int i = 0; i < n; i++) if (t.gaps[i] < least) least = t.gaps[i];
  float sum = 0;
  int near = 0, fit = 0;
  for (int i = 0; i < n; i++) if (t.gaps[i] < least + 25) { sum += t.gaps[i]; near++; }
  if (near < 3) return 0;
  float p = sum / near;
  for (int i = 0; i < n; i++) {
    float k = roundf(t.gaps[i] / p);
    if (fabsf(t.gaps[i] - k * p) <= 10 + 5 * k) fit++;
  }
  return fit >= n - 1 ? p : 0;                    // one odd gap is allowed: a change of content
}

// How surely n is o under a new address: 1 (surest) to 3, or 0 if it doesn't look like it.
static int sameTracker(const Tracker &o, const Tracker &n) {
  if (o.kind != n.kind || o.pings < 5 || (int32_t)(n.began - o.last) <= 0) return 0;
  uint32_t gap = n.began - o.last;
  if (gap > LINK_GAP_MS) return 0;
  int diff = abs(o.rssi - n.rssi);
  if (o.content == n.firstContent && diff <= 20) {
    bool only = true;                             // some trackers all send the same thing
    for (int i = 0; i < nTrk; i++)
      if (&trk[i] != &o && &trk[i] != &n && trk[i].content == o.content) only = false;
    if (only) return 1;
  }
  if (o.shape != n.shape || o.rssi < LINK_RSSI || n.rssi < LINK_RSSI) return 0;
  if (n.began - o.first < LINK_MIN * minuteMs) return 0;
  if (minutesHeard(o, n.began) < WITH_YOU_SHARE * minutesOver(o, n.began)) return 0;
  float p = pingMs(o);
  if (!p) return 0;
  for (int i = 0; i < n.nGaps && i < 8; i++) {    // the new one must ping at the same rate
    float k = roundf(n.gaps[i] / p);
    if (k < 1 || fabsf(n.gaps[i] - k * p) > 10 + 5 * k) return 0;
  }
  float k = roundf(gap / p);
  if (k < 1) k = 1;
  float late = gap - k * p;
  if (k <= 4 && fabsf(late) <= 6 + 6 * sqrtf(k) && diff <= 15) return 2;
  if (k <= 3 && late >= -400 && late <= -100 && diff <= 10) return 3;
  return 0;
}

// Looks for a tracker that has changed address. Call it a couple of times a second.
static bool followChanges(uint32_t now) {
  for (int i = 0; i < nTrk; i++) {
    Tracker &n = trk[i];
    if (n.settled) continue;
    uint32_t age = now - n.began;
    if (age > LINK_GAP_MS) n.settled = true;      // the last try
    if (age < LINK_WAIT_MS || n.pings < 3) continue;
    int best = 0, from = -1;
    bool clear = true;
    for (int j = 0; j < nTrk; j++) {
      int how = j == i ? 0 : sameTracker(trk[j], n);
      if (!how) continue;
      if (!best || how < best) { best = how; from = j; clear = true; }
      else if (how == best) clear = false;        // two it could have been
    }
    if (!best || !clear) continue;
    Tracker &o = trk[from];
    for (int j = 0; j < nTrk; j++) {              // two that it could have become
      if (j == i || j == from) continue;
      int how = sameTracker(o, trk[j]);
      if (how && how <= best) clear = false;
    }
    if (!clear) continue;
    n.id = o.id;
    n.first = o.first;
    n.minutes |= o.minutes;
    n.mine |= o.mine;
    n.verdict = o.verdict;
    n.oldKey = o.key;
    n.changes = o.changes < 255 ? o.changes + 1 : 255;
    n.settled = true;
    o = trk[--nTrk];
    return true;
  }
  return false;
}
