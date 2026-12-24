// Radio status and the packet log. main() is in test_ui_snapshots.cpp.

#include <Packet.h>
#include <deque>
#include <random>
#include <string>
#include "RadioView.h"
#include "Snapshot.h"

using namespace uikit;

static PacketLogEntry packet(uint8_t type, uint8_t route, uint8_t hops, int rssi, int snr_x4, uint32_t at, uint8_t hash_size = 1) {
  PacketLogEntry p = {};
  p.payload_type = type;
  p.route_type = route;
  p.payload_len = 45;
  p.rssi = rssi;
  p.snr_x4 = snr_x4;
  p.hops = hops;
  p.path_hash_size = hash_size;
  p.path_len = hops * hash_size > 12 ? 12 / hash_size : hops;
  for (int i = 0; i < 12; i++) p.path[i] = 0xA0 + i;
  p.first_hop = hops ? 0xA0 + ((hops - 1) * hash_size) % 12 : 0;
  p.timestamp = at;
  return p;
}

// The log of UITask: keeps the last 32
struct Log {
  std::deque<PacketLogEntry> entries;   // newest first
  uint32_t serial = 0;
  uint32_t now = 1000000;
  void add(const PacketLogEntry& p) {
    entries.push_front(p);
    if (entries.size() > 32) entries.pop_back();
    serial++;
  }
  // Told apart by their size
  void add(int n = 1) {
    while (n--) {
      add(packet(2, 1, 1, -92, 34, now));
      entries.front().payload_len = serial;
    }
  }
  static const PacketLogEntry* at(void* ctx, uint8_t pos) {
    Log* l = (Log*)ctx;
    EXPECT_LT(pos, l->entries.size());
    return &l->entries[pos];
  }
  RadioModel model() {
    RadioModel m = {};
    m.freq_mhz = 910.525f;
    m.bw_khz = 62.5f;
    m.sf = 7;
    m.cr = 5;
    m.tx_dbm = 22;
    m.noise_floor = -118;
    m.received = 1234;
    m.receive_errors = 5;
    m.sent = 321;
    m.rx_air_s = 754;
    m.tx_air_s = 59;
    m.log = { (uint8_t)entries.size(), serial, at, this };
    m.now_ms = now;
    return m;
  }
  void mixed() {
    static const uint8_t types[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 15 };
    for (int i = 0; i < 32; i++) {
      add(packet(types[i % 13], i % 4, i % 5, -60 - i * 2, 40 - i * 4, now - (32 - i) * (32 - i) * 1000 * 5));
    }
  }
};

static RadioState opened(RadioPage page) {
  RadioState s;
  radioOpen(s, page);
  return s;
}

static RadioState press(RadioPage page, const RadioModel& m, const std::string& keys) {
  RadioState s = opened(page);
  if (page == RADIO_PACKETS) radioSync(s, m);
  for (char k : keys) EXPECT_EQ(RADIO_NONE, radioKey(s, m, k));
  return s;
}

static void scene(const std::string& name, const RadioState& s, const RadioModel& m) {
  FramebufferDisplay d;
  renderRadio(d, s, m);
  snapshot(d, name.c_str());
  for (int y = 0; y < 14; y++)
    for (int x = 0; x < 128; x++) ASSERT_FALSE(d.lit(x, y)) << name << ": the status bar belongs to the caller";
}

static const std::string ENTER(1, K_ENTER), DOWN(1, K_DOWN), UP(1, K_UP), BACK(1, K_BACK);
static std::string times(int n, const std::string& k) { return n ? k + times(n - 1, k) : ""; }

TEST(Radio, StatusSnapshots) {
  Log l;
  scene("radio-status", opened(RADIO_STATUS), l.model());
  scene("radio-actions-no-packet", press(RADIO_STATUS, l.model(), ENTER), l.model());
  RadioModel m = l.model();
  m.noise_floor = 0;
  m.freq_mhz = 2499.999f;
  m.bw_khz = 31.25f;
  m.sf = 12;
  m.cr = 8;
  m.tx_dbm = -9;
  scene("radio-status-widest", opened(RADIO_STATUS), m);
  l.add(packet(2, 1, 0, -128, -81, l.now));
  m = l.model();
  scene("radio-actions", press(RADIO_STATUS, m, ENTER), m);
  scene("radio-actions-bottom", press(RADIO_STATUS, m, ENTER + times(8, DOWN)), m);
  m.received = m.sent = UINT32_MAX;
  m.receive_errors = UINT32_MAX;
  m.rx_air_s = m.tx_air_s = UINT32_MAX / 1000;
  scene("radio-actions-widest", press(RADIO_STATUS, m, ENTER + times(8, DOWN)), m);
}

TEST(Radio, PacketSnapshots) {
  Log l;
  scene("packets-empty", opened(RADIO_PACKETS), l.model());
  l.mixed();
  scene("packets", press(RADIO_PACKETS, l.model(), ""), l.model());
  scene("packets-last", press(RADIO_PACKETS, l.model(), times(40, DOWN)), l.model());

  Log direct;
  direct.add(packet(2, 2, 0, -90, 34, direct.now));
  scene("packet-none-left", press(RADIO_PACKETS, direct.model(), ENTER + times(6, DOWN)), direct.model());

  Log w;
  w.add(packet(2, 1, 12, -128, -128, w.now - 59 * 60000));
  w.add(packet(8, 1, 63, -118, -50, w.now - 59000, 3));
  w.add(packet(9, 2, 4, -9, 0, w.now));
  w.add(packet(4, 2, 0, -120, 127, w.now - 86400000));
  scene("packets-widest", press(RADIO_PACKETS, w.model(), ""), w.model());
  scene("packet-direct", press(RADIO_PACKETS, w.model(), ENTER), w.model());
  scene("packet-trace-bottom", press(RADIO_PACKETS, w.model(), DOWN + ENTER + times(10, DOWN)), w.model());
  scene("packet-3-bytes-bottom", press(RADIO_PACKETS, w.model(), DOWN + DOWN + ENTER + times(5, DOWN)), w.model());
  scene("packet", press(RADIO_PACKETS, w.model(), times(3, DOWN) + ENTER), w.model());
  scene("packet-scrolled", press(RADIO_PACKETS, w.model(), times(3, DOWN) + ENTER + times(4, DOWN)), w.model());
  scene("packet-bottom", press(RADIO_PACKETS, w.model(), times(3, DOWN) + ENTER + times(12, DOWN)), w.model());
}

TEST(Radio, RowTexts) {
  const uint32_t now = 100000;
  const struct { PacketLogEntry p; const char* text; } cases[] = {
    { packet(2, 1, 1, -92, 34, now), "TXT A0  -92/9" },
    { packet(4, 1, 0, -118, -50, now), "ADV D  -118/-13" },
    { packet(4, 2, 0, -50, 2, now), "ADV D   -50/1" },
    { packet(2, 2, 0, -50, -1, now), "TXT --  -50/0" },    // the last one of a direct route is not known
    { packet(2, 2, 3, -50, -2, now), "TXT --  -50/-1" },   // and these are still ahead of it
    { packet(4, 3, 0, -50, 0, now), "ADV --  -50/0" },     // of a contact that somebody else shares
    { packet(11, 2, 0, -50, 0, now), "CTL D   -50/0" },
    { packet(9, 2, 3, -50, 0, now), "TRC --  -50/0" },
    { packet(9, 2, 0, -50, 0, now), "TRC D   -50/0" },
    { packet(0x0E, 1, 1, -50, 0, now), "??? A0  -50/0" } };
  for (auto& c : cases) {
    char text[32], right[12];
    formatPacketRow(c.p, now + 5999, text, sizeof(text), right, sizeof(right));
    EXPECT_STREQ(c.text, text);
    EXPECT_STREQ("5s", right);
  }
}

// What a packet's card says about its way
static std::string way(const PacketLogEntry& p) {
  struct Text : FramebufferDisplay {
    std::string found;
    void print(const char* s) override {
      if (strncmp(s, "Heard from: ", 12) == 0) found += s + 12;
      if (strncmp(s, "Path: ", 6) == 0) found += std::string(" / ") + (s + 6);
    }
  } d;
  Log l;
  l.add(p);
  RadioState s = press(RADIO_PACKETS, l.model(), ENTER + times(4, DOWN));
  renderRadio(d, s, l.model());
  return d.found;
}

TEST(Radio, TheWayOfAPacket) {
  const struct { uint8_t type, route, hops; const char* text; } cases[] = {
    { PAYLOAD_TYPE_TXT_MSG, ROUTE_TYPE_FLOOD, 0, "sender / direct" },
    { PAYLOAD_TYPE_TXT_MSG, ROUTE_TYPE_TRANSPORT_FLOOD, 2, "A1 / A0 A1" },
    { PAYLOAD_TYPE_TXT_MSG, ROUTE_TYPE_DIRECT, 2, "unknown / A0 A1" },
    { PAYLOAD_TYPE_TXT_MSG, ROUTE_TYPE_DIRECT, 0, "unknown / none left" },
    { PAYLOAD_TYPE_ACK, ROUTE_TYPE_TRANSPORT_DIRECT, 0, "unknown / none left" },
    { PAYLOAD_TYPE_ADVERT, ROUTE_TYPE_DIRECT, 0, "sender / direct" },
    { PAYLOAD_TYPE_ADVERT, ROUTE_TYPE_TRANSPORT_DIRECT, 0, "unknown / none" },
    { PAYLOAD_TYPE_CONTROL, ROUTE_TYPE_DIRECT, 0, "sender / direct" },
    { PAYLOAD_TYPE_TRACE, ROUTE_TYPE_DIRECT, 0, "sender / direct" },
    { PAYLOAD_TYPE_TRACE, ROUTE_TYPE_DIRECT, 2, "unknown / 2 hops" } };
  for (auto& c : cases) EXPECT_EQ(c.text, way(packet(c.type, c.route, c.hops, -90, 0, 0))) << (int)c.type << " " << (int)c.route;
}

// Nothing is cut: with an ellipsis it could not be read at all
TEST(Radio, EverythingFits) {
  struct Text : FramebufferDisplay {
    void print(const char* s) override {
      EXPECT_EQ(nullptr, strstr(s, "...")) << s;
      EXPECT_LE(strlen(s), 21u) << s;
      FramebufferDisplay::print(s);
    }
  };
  for (uint8_t type = 0; type < 16; type++)
    for (uint8_t route = 0; route < 4; route++)
      for (uint8_t hops : { 0, 1, 4, 5, 6, 12, 13, 63 })
        for (uint8_t size = 1; size <= 4; size++) {
          Log l;
          l.add(packet(type, route, hops, -128, -127, l.now - 59000, size));
          l.entries[0].payload_len = 255;
          RadioModel m = l.model();
          RadioState s = press(RADIO_PACKETS, m, "");
          Text d;
          renderRadio(d, s, m);
          radioKey(s, m, K_ENTER);
          for (int i = 0; i < 12; i++) {
            renderRadio(d, s, m);
            radioKey(s, m, K_DOWN);
          }
        }
}

TEST(Radio, StatusKeys) {
  Log l;
  RadioModel m = l.model();
  for (char k : { K_ENTER, K_UP, K_DOWN, K_LEFT, K_RIGHT }) {
    RadioState s = opened(RADIO_STATUS);
    EXPECT_EQ(RADIO_NONE, radioKey(s, m, k));
    EXPECT_TRUE(s.sheet);
    EXPECT_EQ(RADIO_NONE, radioKey(s, m, K_BACK));
    EXPECT_FALSE(s.sheet);
    EXPECT_EQ(RADIO_EXIT, radioKey(s, m, K_BACK));
  }
  RadioState s = press(RADIO_STATUS, m, ENTER);
  EXPECT_EQ(RADIO_SETTINGS, radioKey(s, m, K_ENTER));
  EXPECT_FALSE(s.sheet);   // Back from the settings shows the page
  s = press(RADIO_STATUS, m, ENTER + DOWN + ENTER);
  EXPECT_EQ(RADIO_PACKETS, s.page);
  EXPECT_EQ(RADIO_NONE, radioKey(s, m, K_BACK));
  EXPECT_EQ(RADIO_STATUS, s.page);
}

TEST(Radio, PacketsKeys) {
  Log l;
  RadioState s = press(RADIO_PACKETS, l.model(), ENTER);   // empty
  EXPECT_FALSE(s.detail);
  EXPECT_EQ(RADIO_EXIT, radioKey(s, l.model(), K_BACK));
  l.add(3);
  s = press(RADIO_PACKETS, l.model(), DOWN + ENTER);
  EXPECT_TRUE(s.detail);
  EXPECT_EQ(2, s.packet.payload_len);
  for (char k : ENTER + BACK) EXPECT_EQ(RADIO_NONE, radioKey(s, l.model(), k));
  EXPECT_FALSE(s.detail);
  EXPECT_EQ(1, s.list.sel);
}

// The packet that is marked, by its number
static int marked(const RadioState& s, const Log& l) { return l.entries[s.list.sel].payload_len; }

TEST(Radio, TheListIsLiveUntilTheSelectionIsMoved) {
  Log l;
  RadioState s = press(RADIO_PACKETS, l.model(), "");
  for (int i = 1; i <= 100; i++) {
    l.add();
    EXPECT_TRUE(radioSync(s, l.model()));   // Enter is not held back
    EXPECT_EQ(i, marked(s, l));
    EXPECT_EQ(0, s.list.top);
  }
  radioKey(s, l.model(), K_UP);             // does not move it
  l.add();
  EXPECT_TRUE(radioSync(s, l.model()));
  EXPECT_EQ(101, marked(s, l));
  for (char k : ENTER + BACK) radioKey(s, l.model(), k);   // and neither does looking at one
  l.add();
  EXPECT_TRUE(radioSync(s, l.model()));
  EXPECT_EQ(102, marked(s, l));
}

TEST(Radio, MovedDownItStaysOnItsPacket) {
  Log l;
  l.add(10);
  RadioState s = press(RADIO_PACKETS, l.model(), DOWN + DOWN);
  while (l.serial < 39) {                   // until it is the oldest of 32
    l.add();
    EXPECT_TRUE(radioSync(s, l.model()));
    EXPECT_EQ(8, marked(s, l));
    EXPECT_TRUE(s.list.sel >= s.list.top && s.list.sel < s.list.top + LIST_ROWS);
  }
  EXPECT_EQ(31, s.list.sel);
  l.add();                                  // drops it: the oldest that is left is selected
  RadioState key = s;
  EXPECT_EQ(RADIO_CHANGED, radioKey(key, l.model(), K_ENTER));
  EXPECT_FALSE(key.detail);
  EXPECT_FALSE(radioSync(s, l.model()));
  EXPECT_EQ(31, s.list.sel);
  EXPECT_EQ(9, marked(s, l));
  EXPECT_TRUE(radioSync(s, l.model()));
  l.add(200);
  EXPECT_FALSE(radioSync(s, l.model()));
  EXPECT_EQ(31, s.list.sel);
}

TEST(Radio, BackOnTheFirstRowItIsLiveAgain) {
  Log l;
  l.add(10);
  RadioState s = press(RADIO_PACKETS, l.model(), DOWN + DOWN + UP);
  l.add();
  radioSync(s, l.model());
  EXPECT_EQ(9, marked(s, l));               // still on the second row: not live
  for (char k : UP + UP) radioKey(s, l.model(), k);
  EXPECT_EQ(11, marked(s, l));
  l.add(5);
  EXPECT_TRUE(radioSync(s, l.model()));
  EXPECT_EQ(16, marked(s, l));
}

TEST(Radio, KeysActOnWhatWasDrawn) {
  Log l;
  l.add(5);
  RadioState drawn = press(RADIO_PACKETS, l.model(), "");
  l.add(3);                                 // not on screen yet
  RadioState s = drawn;
  EXPECT_EQ(RADIO_NONE, radioKey(s, l.model(), K_ENTER));
  EXPECT_EQ(5, s.packet.payload_len);
  s = drawn;
  radioKey(s, l.model(), K_DOWN);
  EXPECT_EQ(4, marked(s, l));               // the row below the one that was marked
  l.add();
  radioSync(s, l.model());
  EXPECT_EQ(4, marked(s, l));
  s = drawn;
  radioKey(s, l.model(), K_UP);
  EXPECT_EQ(9, marked(s, l));
  s = drawn;
  l.add(40);                                // the one on screen is gone
  EXPECT_EQ(RADIO_CHANGED, radioKey(s, l.model(), K_ENTER));
  EXPECT_FALSE(s.detail);
  EXPECT_EQ(49, marked(s, l));
  EXPECT_EQ(RADIO_NONE, radioKey(s, l.model(), K_ENTER));
  EXPECT_EQ(49, s.packet.payload_len);

  Log first;                                // the first one arrives on the empty page
  s = press(RADIO_PACKETS, first.model(), "");
  first.add();
  EXPECT_EQ(RADIO_CHANGED, radioKey(s, first.model(), K_ENTER));
}

TEST(Radio, AnOpenPacketOutlivesTheLog) {
  Log l;
  l.add(1);
  RadioState s = press(RADIO_PACKETS, l.model(), ENTER);
  FramebufferDisplay before, after;
  renderRadio(before, s, l.model());
  l.add(100);
  renderRadio(after, s, l.model());
  EXPECT_TRUE(before.same(after));
}

TEST(Radio, Formatters) {
  const struct { float khz; const char* text; } bw[] = {
    { 7.8f, "7.8 kHz" }, { 10.42f, "10.42 kHz" }, { 31.25f, "31.25 kHz" }, { 62.5f, "62.5 kHz" }, { 125, "125 kHz" }, { 500, "500 kHz" } };
  char buf[16];
  for (auto& c : bw) {
    formatBandwidth(buf, sizeof(buf), c.khz);
    EXPECT_STREQ(c.text, buf);
  }
  const struct { uint32_t s; const char* text; } air[] = {
    { 0, "0s" }, { 59, "59s" }, { 60, "1m 0s" }, { 3599, "59m 59s" }, { 3600, "1h 0m" }, { 4294967, "1193h 2m" } };
  for (auto& c : air) {
    formatAirTime(buf, sizeof(buf), c.s);
    EXPECT_STREQ(c.text, buf);
  }
}

TEST(Radio, RandomKeys) {
  std::mt19937 rng(3);
  Log l;
  RadioState s = opened(RADIO_STATUS);
  const char keys[] = { K_UP, K_DOWN, K_DOWN, K_LEFT, K_RIGHT, K_ENTER, K_ENTER, K_BACK };
  for (int i = 0; i < 100000; i++) {
    if (rng() % 4 == 0) {
      l.now += rng() % 100000;
      l.add(packet(rng() % 16, rng() % 4, rng() % 64, -(int)(rng() % 140), (int)(rng() % 256) - 128, l.now, 1 + rng() % 4));
    }
    if (rng() % 5000 == 0) l.entries.clear(), l.serial = 0, s = opened((RadioPage)(rng() % 2));
    if (radioKey(s, l.model(), keys[rng() % sizeof(keys)]) == RADIO_EXIT) s = opened((RadioPage)(rng() % 2));
    if (s.page == RADIO_PACKETS && !s.detail) radioSync(s, l.model());
    FramebufferDisplay d;
    renderRadio(d, s, l.model());
    ASSERT_EQ(0, d.oob_writes);
  }
}
