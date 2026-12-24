// The Mesh nodes section: signals, cards, requests and node lists. main() is in
// test_ui_snapshots.cpp.

#include <algorithm>
#include <vector>
#include "Card.h"
#include "NodeCards.h"
#include "NodeList.h"
#include "RequestView.h"
#include "SignalsView.h"
#include "Snapshot.h"

using namespace uikit;

static void belowStatusBar(const FramebufferDisplay& d, const std::string& name) {
  snapshot(d, name.c_str());
  for (int y = 0; y < 14; y++)
    for (int x = 0; x < 128; x++) ASSERT_FALSE(d.lit(x, y)) << name << ": the status bar belongs to the caller";
}

// ---- Signals ----

static SignalId sid(std::initializer_list<uint8_t> b) {
  SignalId id = {};
  for (uint8_t v : b) id.bytes[id.len++] = v;
  return id;
}

static SignalRow sig(SignalId id, float rx, SignalTx tx, float tx_snr, uint16_t rxc, uint16_t txc, uint32_t rtt, uint32_t age,
                     bool watched = false) {
  return { id, watched, true, (int8_t)(rx * 4), tx, (int8_t)(tx_snr * 4), rxc, txc, rtt, age };
}

static std::vector<SignalRow> sevenSignals() {
  std::vector<SignalRow> v = {
    sig(sid({ 0xA1, 0xB2, 0x03 }), 11.5, SIG_TX_KNOWN, 10.25, 128, 14, 312, 5, true),
    sig(sid({ 0x3F, 0x10, 0x20 }), 8.5, SIG_TX_KNOWN, 6.25, 42, 6, 1240, 48),
    sig(sid({ 0xC4 }), 6, SIG_TX_PENDING, 0, 7, 0, 0, 125),
    sig(sid({ 0x5E, 0x01 }), 2, SIG_TX_FAILED, 0, 999, 999, 800, 59 * 60, true),
    sig(sid({ 0x77 }), -3, SIG_TX_UNKNOWN, 0, 1, 0, 0, 200),
    sig(sid({ 0x90, 0x91, 0x92 }), -12.5, SIG_TX_KNOWN, -12.5, 65535, 65535, 99999, 23 * 3600, true),
    sig(sid({ 0x08, 0x91, 0x92 }), 0, SIG_TX_KNOWN, 4, 1500, 20, 950, 280),
  };
  v[4].has_rx = false;
  return v;
}

static SignalsModel sigModel(const std::vector<SignalRow>& v, bool blink_on = true, bool probing = false) {
  return { (uint8_t)v.size(), v.data(), blink_on, probing };
}

static SignalsState sigOpen(const SignalsModel& m, int downs = 0) {
  SignalsState s = {};
  signalsSync(s, m);
  while (downs-- > 0) EXPECT_EQ(SIGNALS_NONE, signalsKey(s, m, K_DOWN));
  return s;
}

static void sigScene(const char* name, const SignalsState& s, const SignalsModel& m) {
  FramebufferDisplay d;
  renderSignals(d, s, m);
  belowStatusBar(d, name);
}

TEST(Signals, Snapshots) {
  std::vector<SignalRow> v = sevenSignals();
  SignalsModel m = sigModel(v);
  sigScene("signals-first", sigOpen(m), m);
  sigScene("signals-pending-blink-on", sigOpen(m, 2), m);
  sigScene("signals-pending-blink-off", sigOpen(m, 2), sigModel(v, false));
  sigScene("signals-failed", sigOpen(m, 3), m);
  sigScene("signals-worst-line", sigOpen(m, 5), m);
  sigScene("signals-last", sigOpen(m, 6), m);
  std::vector<SignalRow> one = { v[4] };
  sigScene("signals-one-nothing-known", sigOpen(sigModel(one)), sigModel(one));
  SignalsModel none = sigModel({}), probing = sigModel({}, true, true);
  sigScene("signals-empty", sigOpen(none), none);
  sigScene("signals-empty-probing", sigOpen(probing), probing);
}

TEST(Signals, OnlyThePendingMarkBlinks) {
  std::vector<SignalRow> v = sevenSignals();
  for (int first : { 0, 2, 3, 4 }) {   // known, pending, failed, unknown
    std::vector<SignalRow> one = { v[first] };
    FramebufferDisplay on, off;
    SignalsState s = sigOpen(sigModel(one));
    renderSignals(on, s, sigModel(one, true));
    renderSignals(off, s, sigModel(one, false));
    EXPECT_EQ(v[first].tx != SIG_TX_PENDING, on.same(off)) << first;
  }
}

TEST(Signals, LineOfExactValues) {
  const struct { bool has_rx; float rx; SignalTx tx; float txs; uint32_t rtt; const char* out; } cases[] = {
    { true, 8.5, SIG_TX_KNOWN, 6.25, 312, "RX 8.5 TX 6.2 312ms" },
    { true, 8.5, SIG_TX_KNOWN, 6.25, 0, "RX 8.5 TX 6.2" },
    { true, 0, SIG_TX_KNOWN, 0, 999, "RX 0.0 TX 0.0 999ms" },
    { true, -12.5, SIG_TX_KNOWN, -12.5, 312, "RX-12.5 TX-12.5 312ms" },
    { true, -32, SIG_TX_KNOWN, 31.75, 1000, "RX-32.0 TX 31.8 1.0s" },
    { true, 8.5, SIG_TX_KNOWN, 6, 9999, "RX 8.5 TX 6.0 9.9s" },
    { true, 8.5, SIG_TX_KNOWN, 6, 12345, "RX 8.5 TX 6.0 12s" },
    { true, 8.5, SIG_TX_KNOWN, 6, UINT32_MAX, "RX 8.5 TX 6.0 999s" },
    { true, 8.5, SIG_TX_UNKNOWN, 0, 0, "RX 8.5 TX ?" },
    { true, 8.5, SIG_TX_PENDING, 0, 312, "RX 8.5 TX ?" },       // the time of an earlier ping
    { true, 8.5, SIG_TX_FAILED, 0, 312, "RX 8.5 TX fail" },
    { false, 0, SIG_TX_KNOWN, 6, 312, "RX ? TX 6.0 312ms" },
  };
  for (auto& c : cases) {
    SignalRow r = sig(sid({ 1 }), c.rx, c.tx, c.txs, 0, 0, c.rtt, 0);
    r.has_rx = c.has_rx;
    char buf[32];
    formatSignalLine(buf, sizeof(buf), r);
    EXPECT_STREQ(c.out, buf);
  }
  for (int rx = -128; rx < 128; rx++)
    for (int tx = -128; tx < 128; tx++)
      for (uint32_t rtt : { 0u, 7u, 999u, 1000u, 9999u, 10000u, 99999u, 999999u, 1000000u, 4000000000u }) {
        SignalRow r = sig(sid({ 1 }), 0, SIG_TX_KNOWN, 0, 0, 0, rtt, 0);
        r.rx_snr_x4 = rx;
        r.tx_snr_x4 = tx;
        char buf[32];
        formatSignalLine(buf, sizeof(buf), r);
        ASSERT_LE(strlen(buf), 21u) << buf;
      }
}

TEST(Signals, PacketCounts) {
  const struct { uint16_t n; const char* out; } cases[] = {
    { 0, "0" }, { 999, "999" }, { 1000, "1k" }, { 1999, "1k" }, { 65535, "65k" } };
  for (auto& c : cases) {
    char buf[6];
    formatPacketCount(buf, sizeof(buf), c.n);
    EXPECT_STREQ(c.out, buf);
  }
}

TEST(UIKit, SnrToBars) {
  const struct { int8_t x4; int bars; } cases[] = { { 127, 4 }, { 41, 4 }, { 40, 3 }, { 21, 3 }, { 20, 2 }, { 1, 2 },
                                                    { 0, 1 }, { -39, 1 }, { -40, 0 }, { -128, 0 } };
  for (auto& c : cases) EXPECT_EQ(c.bars, snrToBars(c.x4)) << (int)c.x4;
}

TEST(Signals, Keys) {
  std::vector<SignalRow> v = sevenSignals();
  SignalsModel m = sigModel(v);
  SignalsState s = sigOpen(m);
  signalsKey(s, m, K_UP);
  EXPECT_EQ(0, s.list.sel);
  for (char k : { K_LEFT, K_RIGHT, 'x' }) {
    EXPECT_EQ(SIGNALS_NONE, signalsKey(s, m, k));
    EXPECT_EQ(0, s.list.sel);
  }
  s = sigOpen(m, 20);
  EXPECT_EQ(6, s.list.sel);
  EXPECT_EQ(4, s.list.top);
  EXPECT_EQ(SIGNALS_OPEN, signalsKey(s, m, K_ENTER));
  EXPECT_EQ(6, s.list.sel);
  EXPECT_EQ(SIGNALS_EXIT, signalsKey(s, m, K_BACK));

  SignalsModel none = sigModel({});
  s = sigOpen(none, 2);
  signalsKey(s, none, K_UP);
  EXPECT_EQ(SIGNALS_PROBE, signalsKey(s, none, K_ENTER));
  EXPECT_EQ(SIGNALS_EXIT, signalsKey(s, none, K_BACK));
}

TEST(Signals, SelectionFollowsTheRepeater) {
  std::vector<SignalRow> v = sevenSignals();
  SignalsState s = sigOpen(sigModel(v), 1);
  EXPECT_EQ(0x3F, s.sel.bytes[0]);

  std::swap(v[1], v[5]);                         // sorted again
  EXPECT_TRUE(signalsSync(s, sigModel(v)));
  EXPECT_EQ(5, s.list.sel);
  EXPECT_EQ(3, s.list.top);                      // and it is in view
  std::swap(v[5], v[0]);                         // also when a key comes before the next drawing
  EXPECT_EQ(SIGNALS_OPEN, signalsKey(s, sigModel(v), K_ENTER));
  EXPECT_EQ(0, s.list.sel);

  s = sigOpen(sigModel(v), 6);
  v.pop_back();                                  // gone: same position, clamped
  EXPECT_FALSE(signalsSync(s, sigModel(v)));
  EXPECT_EQ(5, s.list.sel);
  EXPECT_TRUE(signalsSync(s, sigModel(v)));      // and that one is followed from now on
  v.erase(v.begin() + 5);
  EXPECT_EQ(SIGNALS_NONE, signalsKey(s, sigModel(v), K_ENTER));   // was meant for the one that is gone
  EXPECT_EQ(SIGNALS_OPEN, signalsKey(s, sigModel(v), K_ENTER));

  EXPECT_EQ(SIGNALS_NONE, signalsKey(s, sigModel({}), K_ENTER));
  EXPECT_EQ(SIGNALS_PROBE, signalsKey(s, sigModel({}), K_ENTER));
  EXPECT_EQ(SIGNALS_NONE, signalsKey(s, sigModel(v), K_ENTER));   // was meant as "probe"
}

TEST(Signals, FindWhileMoreBytesBecomeKnown) {
  std::vector<SignalRow> v = { sig(sid({ 0xAB, 0x01, 0x02 }), 0, SIG_TX_UNKNOWN, 0, 0, 0, 0, 0),
                               sig(sid({ 0xAB, 0x09 }), 0, SIG_TX_UNKNOWN, 0, 0, 0, 0, 0),
                               sig(sid({ 0xCD, 0x01, 0x02 }), 0, SIG_TX_UNKNOWN, 0, 0, 0, 0, 0) };
  SignalsModel m = sigModel(v);
  EXPECT_EQ(2, signalsFind(m, sid({ 0xCD })));
  EXPECT_EQ(2, signalsFind(m, sid({ 0xCD, 0x01, 0x02, 0x03 })));
  EXPECT_EQ(1, signalsFind(m, sid({ 0xAB, 0x09 })));
  EXPECT_EQ(-1, signalsFind(m, sid({ 0xAB })));         // could be either: do not guess
  EXPECT_EQ(-1, signalsFind(m, sid({ 0xCD, 0x02 })));   // another repeater
  EXPECT_EQ(-1, signalsFind(m, sid({})));
  v[2].id = sid({ 0xAB });
  EXPECT_EQ(2, signalsFind(sigModel(v), sid({ 0xAB }))); // the same bytes win
}

// ---- Cards ----

struct TestCard {
  std::string title;
  std::vector<std::string> text;
  std::vector<const char*> rows;
  uint8_t actions = 0;

  void setActions(const NodeAction* a, uint8_t n) {
    actions = n;
    for (uint8_t i = 0; i < n; i++) text.push_back(nodeActionLabel(a[i]));
  }
  void add(const NodeLine* l, uint8_t n) { text.insert(text.end(), l, l + n); }
  CardModel model() {
    rows.clear();
    for (auto& t : text) rows.push_back(t.c_str());
    return { title.c_str(), (uint8_t)rows.size(), actions, rows.data(), NULL };
  }
};

static std::string cardTitle(std::initializer_list<uint8_t> id, const char* name) {
  char buf[48];
  formatCardTitle(buf, sizeof(buf), id.begin(), (uint8_t)id.size(), name);
  return buf;
}

static const uint8_t PATH[63] = { 0xAB, 0x3F, 0x12, 0x44, 0x5C, 0x6D, 0x7E, 0x80, 0x91, 0xA2, 0xB3, 0xC4, 0xD5, 0xE6 };

static NodeInfo fullInfo(uint8_t hops) {
  NodeInfo i = {};
  i.has_heard = i.has_path = i.has_telemetry = i.has_status = true;
  i.heard_s = 300;
  i.hops = hops;
  i.hash_size = 1;
  i.path = PATH;
  i.rssi = -120;
  i.snr_x4 = -50;
  i.voltage = 3.98f;
  i.temperature = 21.5f;
  i.uptime_s = 12 * 86400 + 3 * 3600 + 45 * 60;
  i.batt_mv = 4012;
  return i;
}

static void cardScenes(const std::string& name, TestCard& c) {
  CardModel m = c.model();
  for (const char* r : c.rows) EXPECT_LE(strlen(r), 21u) << r;
  const char* suffix[] = { "-top", "-middle", "-bottom" };
  int steps = (m.actions ? m.actions - 1 : 0) + (m.count - LIST_ROWS - (m.actions > LIST_ROWS ? m.actions - LIST_ROWS : 0));
  for (int i = 0; i < 3; i++) {
    CardState s = {};
    for (int k = 0; k < steps * i / 2; k++) cardKey(s, m, K_DOWN);
    if (i == 2) EXPECT_EQ(m.count - LIST_ROWS, s.top) << name;
    FramebufferDisplay d;
    renderCard(d, s, m);
    belowStatusBar(d, name + suffix[i]);
  }
}

static TestCard signalCard(const SignalRow& r, const char* name) {
  TestCard c;
  NodeAction a[NODE_ACTIONS_MAX];
  NodeLine l[NODE_LINES_MAX];
  char buf[48];
  formatCardTitle(buf, sizeof(buf), r.id.bytes, r.id.len, name);
  c.title = buf;
  c.setActions(a, signalActions(r.watched, a));
  c.add(l, signalInfo(r, l, NODE_LINES_MAX));
  return c;
}

static TestCard contactCard(NodeType type, const char* title, const NodeInfo& info, bool position) {
  TestCard c;
  NodeAction a[NODE_ACTIONS_MAX];
  NodeLine l[NODE_LINES_MAX];
  c.title = title;
  c.setActions(a, contactActions(type, true, position, a));
  c.add(l, nodeInfo(info, l, NODE_LINES_MAX));
  return c;
}

static TestCard nearbyCard(NodeType type, const char* title, bool in_contacts) {
  TestCard c;
  NodeAction a[NODE_ACTIONS_MAX];
  NodeLine l[NODE_LINES_MAX];
  c.title = title;
  c.setActions(a, nearbyActions(type, in_contacts, true, true, a));
  uint8_t n = nearbyInfo(type, 34, 25, -92, 0, l, NODE_LINES_MAX);
  if (in_contacts) {
    NodeInfo i = fullInfo(0);
    i.has_heard = false;
    n += nodeInfo(i, l + n, NODE_LINES_MAX - n);
  }
  c.add(l, n);
  return c;
}

TEST(NodeCards, Snapshots) {
  std::vector<SignalRow> v = sevenSignals();
  TestCard c = signalCard(v[0], "Hilltop");
  cardScenes("card-signal", c);
  c = signalCard(v[5], NULL);
  cardScenes("card-signal-worst", c);
  c = contactCard(NODE_PERSON, "<5A> Ana", fullInfo(2), true);
  cardScenes("card-contact-person", c);
  c = contactCard(NODE_REPEATER, "<AB> Expedition Base Camp 01", fullInfo(14), true);
  cardScenes("card-contact-repeater", c);
  c = nearbyCard(NODE_REPEATER, "<AB> Hilltop", true);
  cardScenes("card-nearby", c);

  NodeInfo never = {};
  never.has_heard = true;
  never.heard_s = NODE_AGE_UNKNOWN;
  c = contactCard(NODE_ROOM, "<C0> Town square", never, false);
  FramebufferDisplay room, unknown;
  renderCard(room, {}, c.model());
  belowStatusBar(room, "card-contact-room-short");
  c = nearbyCard(NODE_SENSOR, "<77>", false);
  renderCard(unknown, {}, c.model());
  belowStatusBar(unknown, "card-nearby-not-a-contact");
}

TEST(NodeCards, ActionOrder) {
  typedef std::vector<std::string> V;
  auto labels = [](uint8_t n, const NodeAction* a) {
    V v;
    EXPECT_LE(n, NODE_ACTIONS_MAX);
    for (uint8_t i = 0; i < n; i++) v.push_back(nodeActionLabel(a[i]));
    return v;
  };
  NodeAction a[NODE_ACTIONS_MAX];
  auto contact = [&](NodeType t, bool gps, bool pos) { return labels(contactActions(t, gps, pos, a), a); };
  EXPECT_EQ(V({ "Message", "Find path", "Telemetry", "Send location", "Ask location" }), contact(NODE_PERSON, true, false));
  EXPECT_EQ(V({ "Message", "Find path", "Telemetry", "Send location", "Ask location", "Navigate" }), contact(NODE_PERSON, true, true));
  EXPECT_EQ(V({ "Message", "Find path", "Telemetry" }), contact(NODE_PERSON, false, true));
  EXPECT_EQ(V({ "Ping", "Find path", "Telemetry", "Status" }), contact(NODE_REPEATER, true, false));
  EXPECT_EQ(V({ "Ping", "Find path", "Telemetry", "Status", "Navigate" }), contact(NODE_REPEATER, true, true));
  for (NodeType t : { NODE_ROOM, NODE_SENSOR, NODE_UNKNOWN }) {
    EXPECT_EQ(V({ "Find path", "Telemetry" }), contact(t, true, false));
    EXPECT_EQ(V({ "Find path", "Telemetry", "Navigate" }), contact(t, true, true));
  }
  auto nearby = [&](NodeType t, bool known, bool pos) { return labels(nearbyActions(t, known, true, pos, a), a); };
  EXPECT_EQ(V({ "Ping", "Find path", "Telemetry", "Status", "Navigate" }), nearby(NODE_REPEATER, true, true));
  EXPECT_EQ(V({ "Find path", "Telemetry" }), nearby(NODE_SENSOR, true, false));
  EXPECT_EQ(V(), nearby(NODE_REPEATER, false, true));
  EXPECT_EQ(V({ "Ping", "Watch", "Probe all", "Delete" }), labels(signalActions(false, a), a));
  EXPECT_EQ(V({ "Ping", "Unwatch", "Probe all", "Delete" }), labels(signalActions(true, a), a));
}

TEST(NodeCards, Titles) {
  EXPECT_EQ("<A1B2>", cardTitle({ 0xA1, 0xB2 }, NULL));
  EXPECT_EQ("<0A>", cardTitle({ 0x0A }, ""));
  EXPECT_EQ("<01020304> Hilltop", cardTitle({ 1, 2, 3, 4, 5, 6 }, "Hilltop"));
  char small[8];
  const uint8_t id[] = { 0xAB };
  formatCardTitle(small, sizeof(small), id, 1, "Hilltop");
  EXPECT_STREQ("<AB> Hi", small);
}

static std::vector<std::string> lines(const NodeLine* l, uint8_t n) { return std::vector<std::string>(l, l + n); }

TEST(NodeCards, InfoLines) {
  typedef std::vector<std::string> V;
  NodeLine l[NODE_LINES_MAX];
  SignalRow r = sevenSignals()[5];
  EXPECT_EQ(V({ "RX: -12.5 dB", "TX: -12.5 dB", "Pkts: 65535rx/65535tx", "RTT: 99999ms", "Heard: 23h ago" }),
            lines(l, signalInfo(r, l, NODE_LINES_MAX)));
  r.has_rx = false;
  r.tx = SIG_TX_FAILED;
  r.rtt_ms = 0;
  EXPECT_EQ(V({ "RX: ?", "TX: FAILED", "Pkts: 65535rx/65535tx", "RTT: ?" }), lines(l, signalInfo(r, l, 4)));

  EXPECT_EQ(V({ "Heard: 5m ago", "Path: AB 3F 12 44 5C", "Path -120dBm -12.5dB", "Battery: 3.98V", "Temp: 21.5C",
                "Up: 12d 3h 45m", "Battery: 4.01V" }), lines(l, nodeInfo(fullInfo(5), l, NODE_LINES_MAX)));
  NodeInfo i = fullInfo(0);
  i.has_heard = i.has_status = false;
  i.temperature = -274;
  EXPECT_EQ(V({ "Path: Direct", "Path -120dBm -12.5dB", "Battery: 3.98V" }), lines(l, nodeInfo(i, l, NODE_LINES_MAX)));
  i.has_telemetry = false;
  i.hash_size = 2;
  i.hops = 3;
  EXPECT_EQ(V({ "Path: AB 12 5C", "Path -120dBm -12.5dB" }), lines(l, nodeInfo(i, l, NODE_LINES_MAX)));
  i.hash_size = 0;   // counts as 1
  i.hops = 14;
  EXPECT_EQ(V({ "Path: 14 hops", "AB 3F 12 44 5C 6D 7E", "80 91 A2 B3 C4 D5 E6", "Path -120dBm -12.5dB" }),
            lines(l, nodeInfo(i, l, REQUEST_LINES)));
  i.hops = 15;       // cut, so that the signal still fits
  EXPECT_EQ(V({ "Path: 15 hops", "AB 3F 12 44 5C 6D 7E", "80 91 A2 B3 C4 D5 ..", "Path -120dBm -12.5dB" }),
            lines(l, nodeInfo(i, l, REQUEST_LINES)));
  i.hops = 63;
  EXPECT_EQ(5, nodeInfo(i, l, NODE_LINES_MAX));
  EXPECT_STREQ("00 00 00 00 00 00 ..", l[3]);
  EXPECT_EQ(0, nodeInfo(i, l, 0));

  EXPECT_EQ(V({ "RX: -12.5 dB", "TX: 6.2 dB", "RSSI: -120 dBm", "Hops: 2", "Type: Sensor" }),
            lines(l, nearbyInfo(NODE_SENSOR, -50, 25, -120, 2, l, NODE_LINES_MAX)));
  EXPECT_EQ(V({ "RTT: 312ms", "SNR there: 6.2dB", "SNR back: -12.5dB" }), lines(l, pingInfo(312, 6.25f, -12.5f, l, 4)));
  // Everything at once stays within NODE_LINES_MAX
  uint8_t n = nearbyInfo(NODE_REPEATER, 0, 0, 0, 0, l, NODE_LINES_MAX);
  EXPECT_LT(n + nodeInfo(fullInfo(63), l + n, NODE_LINES_MAX - n), NODE_LINES_MAX + 1);
  EXPECT_STREQ("Battery: 4.01V", l[n + 9]);
}

static CardModel plainCard(uint8_t count, uint8_t actions) {
  static const char* rows[20];
  for (auto& r : rows) r = "Row";
  return { "Card", count, actions, rows, NULL };
}

TEST(Card, DownGoesThroughActionsThenInformationAndUpTheSameWayBack) {
  const struct { uint8_t count, actions; } cases[] = { { 9, 4 }, { 13, 6 }, { 8, 2 }, { 6, 1 }, { 5, 0 }, { 5, 5 }, { 3, 2 }, { 0, 0 } };
  for (auto& c : cases) {
    CardModel m = plainCard(c.count, c.actions);
    CardState s = {};
    std::vector<std::pair<int, int>> way = { { 0, 0 } };
    for (int i = 0; i < 30; i++) {
      EXPECT_EQ(CARD_NONE, cardKey(s, m, K_DOWN));
      if (way.back() != std::make_pair((int)s.sel, (int)s.top)) way.push_back({ s.sel, s.top });
    }
    EXPECT_EQ(c.actions ? c.actions - 1 : 0, s.sel);
    EXPECT_EQ(c.count > LIST_ROWS ? c.count - LIST_ROWS : 0, s.top);
    while (way.size() > 1) {
      way.pop_back();
      cardKey(s, m, K_UP);
      // Going up, the view may stay lower than it was on the way down
      EXPECT_EQ(way.back().first, s.sel);
      if (s.sel + 1 == c.actions) EXPECT_EQ(way.back().second, s.top);
    }
    EXPECT_EQ(0, s.sel);
    EXPECT_EQ(0, s.top);
    cardKey(s, m, K_UP);
    EXPECT_EQ(0, s.sel);
  }
}

TEST(Card, EnterOnlyDoesWhatCanBeSeen) {
  CardModel m = plainCard(9, 2);
  CardState s = {};
  EXPECT_EQ(CARD_ACTION, cardKey(s, m, K_ENTER));
  EXPECT_EQ(0, s.sel);
  for (int i = 0; i < 9; i++) cardKey(s, m, K_DOWN);
  EXPECT_EQ(5, s.top);
  EXPECT_EQ(CARD_NONE, cardKey(s, m, K_ENTER));    // the action is off the screen: show it
  EXPECT_EQ(1, s.top);
  EXPECT_EQ(1, s.sel);
  EXPECT_EQ(CARD_ACTION, cardKey(s, m, K_ENTER));
  EXPECT_EQ(CARD_NONE, cardKey(s, m, K_LEFT));
  EXPECT_EQ(CARD_NONE, cardKey(s, m, K_RIGHT));
  EXPECT_EQ(CARD_EXIT, cardKey(s, m, K_BACK));

  s = {};
  EXPECT_EQ(CARD_NONE, cardKey(s, plainCard(4, 0), K_ENTER));
}

TEST(Card, RowsComeAndGo) {
  CardState s = { 5, 9 };
  CardModel m = plainCard(5, 2);
  EXPECT_EQ(CARD_ACTION, cardKey(s, m, K_ENTER));
  EXPECT_EQ(1, s.sel);
  EXPECT_EQ(1, s.top);
  s = { 200, 200 };
  FramebufferDisplay d;
  renderCard(d, s, plainCard(0, 0));
  renderCard(d, s, plainCard(1, 1));
  EXPECT_EQ(0, d.oob_writes);
}

// ---- Requests ----

static RequestModel waitingFor(const char* title, const char* text) { return { title, text, 0, {}, NULL }; }

static RequestModel answer(const char* title, const NodeLine* l, uint8_t n, const char* primary = NULL) {
  RequestModel m = { title, NULL, n, {}, primary };
  for (uint8_t i = 0; i < n && i < REQUEST_LINES; i++) m.lines[i] = l[i];
  return m;
}

static void requestScene(const char* name, const RequestModel& m) {
  FramebufferDisplay d;
  renderRequest(d, m);
  belowStatusBar(d, name);
}

TEST(Request, Snapshots) {
  requestScene("request-ping-waiting", waitingFor("Ping: Hilltop", "Pinging..."));
  requestScene("request-long-name-waiting", waitingFor("Telemetry: Expedition Base Camp 01", "Waiting..."));
  NodeLine l[NODE_LINES_MAX];
  requestScene("request-ping-result", answer("Ping: Hilltop", l, pingInfo(312, 6.25f, -12.5f, l, REQUEST_LINES)));
  NodeInfo i = fullInfo(15);
  i.has_heard = i.has_telemetry = i.has_status = false;
  requestScene("request-path-result", answer("Path: Hilltop", l, nodeInfo(i, l, REQUEST_LINES)));
  i = fullInfo(0);
  i.has_heard = i.has_path = i.has_telemetry = false;
  requestScene("request-status-result", answer("Status: Hilltop", l, nodeInfo(i, l, REQUEST_LINES)));
  snprintf(l[0], sizeof(l[0]), "%.5f,%.5f", -18.22083, -66.59015);
  requestScene("request-location-with-hint", answer("Location: Ana", l, 1, "Press to navigate"));
  snprintf(l[0], sizeof(l[0]), "No GPS fix");
  requestScene("request-location-no-fix", answer("Location: Ana", l, 1));
}

TEST(Request, TheHintTakesTheLastLine) {
  NodeLine l[4] = { "One", "Two", "Three", "Four" };
  FramebufferDisplay with4, with3, plain;
  renderRequest(with4, answer("T", l, 4, "Press"));
  renderRequest(with3, answer("T", l, 3, "Press"));
  renderRequest(plain, answer("T", l, 4));
  EXPECT_TRUE(with4.same(with3));
  EXPECT_FALSE(with4.same(plain));
}

TEST(Request, Keys) {
  NodeLine l[1] = { "18.2,-66.5" };
  RequestModel wait = waitingFor("T", "Waiting..."), done = answer("T", l, 1), loc = answer("T", l, 1, "Press to navigate");
  for (const RequestModel* m : { &wait, &done, &loc }) {
    EXPECT_EQ(REQUEST_EXIT, requestKey(*m, K_BACK));
    for (char k : { K_UP, K_DOWN, K_LEFT, K_RIGHT }) EXPECT_EQ(REQUEST_NONE, requestKey(*m, k));
  }
  EXPECT_EQ(REQUEST_NONE, requestKey(wait, K_ENTER));
  EXPECT_EQ(REQUEST_EXIT, requestKey(done, K_ENTER));
  EXPECT_EQ(REQUEST_PRIMARY, requestKey(loc, K_ENTER));
  loc.waiting = "Waiting...";
  EXPECT_EQ(REQUEST_NONE, requestKey(loc, K_ENTER));
}

// ---- Node lists ----

struct TestNode {
  uint8_t key;       // all bytes of its key
  NodeRow row;
};

static const uint8_t* nodeKeyAt(void* ctx, uint8_t i) {
  static uint8_t key[NODE_KEY_LEN];
  memset(key, (*(const std::vector<TestNode>*)ctx)[i].key, sizeof(key));
  return key;
}
static NodeKeys keysOf(const std::vector<TestNode>& v) { return { (uint8_t)v.size(), nodeKeyAt, (void*)&v }; }

static void nodeRowCb(void* ctx, uint8_t i, char* text, size_t text_n, char* right, size_t right_n) {
  formatNodeRow((*(const std::vector<TestNode>*)ctx)[i].row, text, text_n, right, right_n);
}
static ListSource sourceOf(const std::vector<TestNode>& v) { return { (uint8_t)v.size(), nodeRowCb, (void*)&v }; }

static TestNode node(NodeType t, uint8_t id, const char* name, int8_t hops, uint32_t age, bool fav = false) {
  return { id, { t, id, fav, name, hops, age } };
}

static std::vector<TestNode> contacts() {
  return { node(NODE_REPEATER, 0xAB, "Hilltop", 2, 300, true), node(NODE_PERSON, 0x5A, "Ana", 0, 720, true),
           node(NODE_PERSON, 0x11, "Expedition Base Camp 01", 3, 40), node(NODE_REPEATER, 0x3F, "Lighthouse North Tower", 12, 3600 * 23),
           node(NODE_ROOM, 0xC0, "Town square", -1, 7200), node(NODE_SENSOR, 0x77, "River level", 1, 86400 * 3),
           node(NODE_REPEATER, 0x08, "Old mill", -1, NODE_AGE_UNKNOWN), node(NODE_PERSON, 0x12, "Luis", -1, NODE_AGE_UNKNOWN),
           node(NODE_REPEATER, 0x09, "Dam", 0, 86400 * 200) };
}

static std::vector<TestNode> filtered(NodeFilter f) {
  std::vector<TestNode> v;
  for (auto& n : contacts())
    if (nodeMatches(n.row.type, f)) v.push_back(n);
  return v;
}

static void contactsScene(const char* name, const std::vector<TestNode>& v, NodeFilter f, int downs) {
  NodeSelection s = {};
  nodeSync(s, keysOf(v));
  while (downs-- > 0) nodeListKey(s, keysOf(v), K_DOWN);
  FramebufferDisplay d;
  renderContacts(d, s, f, sourceOf(v));
  belowStatusBar(d, name);
}

TEST(NodeLists, ContactsSnapshots) {
  contactsScene("contacts-all-top", filtered(NODES_ALL), NODES_ALL, 0);
  contactsScene("contacts-all-bottom", filtered(NODES_ALL), NODES_ALL, 8);
  contactsScene("contacts-people", filtered(NODES_PEOPLE), NODES_PEOPLE, 1);
  contactsScene("contacts-repeaters", filtered(NODES_REPEATERS), NODES_REPEATERS, 3);
  std::vector<TestNode> many(64, node(NODE_REPEATER, 0xAB, "Hilltop", 63, 59 * 60));
  for (int i = 0; i < 64; i++) many[i].key = i;
  contactsScene("contacts-repeaters-64", many, NODES_REPEATERS, 63);
  contactsScene("contacts-all-empty", {}, NODES_ALL, 0);
  contactsScene("contacts-people-empty", {}, NODES_PEOPLE, 0);
  contactsScene("contacts-repeaters-empty", {}, NODES_REPEATERS, 0);
}

TEST(NodeLists, RecentSnapshots) {
  static const struct { const char* name; uint32_t age; } heard[] = {
    { "Hilltop", 5 }, { "Ana", 300 }, { "Expedition Base Camp 01", 3600 * 5 }, { "Old mill", NODE_AGE_UNKNOWN }, { "Dam", 86400 } };
  ListSource src = { 5, [](void*, uint8_t i, char* text, size_t text_n, char* right, size_t right_n) {
    snprintf(text, text_n, "%s", heard[i].name);
    formatNodeAge(right, right_n, heard[i].age);
  }, NULL };
  FramebufferDisplay d, empty;
  drawListScreen(d, "Recently heard", NULL, src, { 5, 2, 0 }, NULL);
  belowStatusBar(d, "recent");
  src.count = 0;
  drawListScreen(empty, "Recently heard", NULL, src, {}, "Nothing heard yet");
  belowStatusBar(empty, "recent-empty");
}

TEST(NodeLists, Rows) {
  const struct { NodeRow r; const char *text, *right; } cases[] = {
    { { NODE_REPEATER, 0xAB, false, "Hilltop", 2, 300 }, "AB Hilltop", "R2  5m" },
    { { NODE_REPEATER, 0x0B, true, "Hilltop", 0, 720 }, "0B *Hilltop", "RD 12m" },
    { { NODE_REPEATER, 0xAB, false, "Hilltop", 63, UINT32_MAX - 1 }, "AB Hilltop", "R63 99d" },
    { { NODE_REPEATER, 0xAB, false, NULL, -1, NODE_AGE_UNKNOWN }, "AB ", "R?  --" },
    { { NODE_PERSON, 0xAB, false, "Ana", 0, 720 }, "Ana", "D 12m" },
    { { NODE_PERSON, 0xAB, true, "Ana", 4, 0 }, "*Ana", "4  0s" },
    { { NODE_PERSON, 0xAB, false, "Ana", -1, 10800 }, "Ana", "?  3h" },
    { { NODE_ROOM, 0xAB, false, "Town", 2, 300 }, "AB Town", "Rm  5m" },
    { { NODE_SENSOR, 0xAB, false, "River", 2, 300 }, "AB River", "S  5m" },
    { { NODE_UNKNOWN, 0xAB, false, "What", 0, 300 }, "AB What", "D  5m" },
  };
  for (auto& c : cases) {
    char text[32], right[8];
    formatNodeRow(c.r, text, sizeof(text), right, sizeof(right));
    EXPECT_STREQ(c.text, text);
    EXPECT_STREQ(c.right, right);
  }
}

TEST(NodeLists, BestAreFilteredFirstThenRanked) {
  auto get = [](void* ctx, int i, NodeRank& r) {
    r = (*(std::vector<NodeRank>*)ctx)[i];
    return r.type != NODE_UNKNOWN;
  };
  uint32_t x = 1;
  auto rnd = [&](uint32_t n) { return (x = x * 1103515245u + 12345u) / 65536 % n; };
  for (int run = 0; run < 300; run++) {
    std::vector<NodeRank> v(rnd(200));
    for (auto& r : v) r = { (NodeType)rnd(5), rnd(8) == 0, rnd(50) };   // with many equal times
    NodeFilter filter = (NodeFilter)rnd(NODE_FILTERS);
    size_t max = 1 + rnd(64);
    std::vector<uint16_t> want;
    for (size_t i = 0; i < v.size(); i++) if (v[i].type != NODE_UNKNOWN && nodeMatches(v[i].type, filter)) want.push_back(i);
    std::stable_sort(want.begin(), want.end(), [&](int a, int b) {
      return nodeRanksAbove(v[a].favourite, v[a].heard, v[b].favourite, v[b].heard);
    });
    if (want.size() > max) want.resize(max);
    std::vector<uint16_t> got(max + 1, 0xFFFF);
    int n = nodesBest(got.data(), max, v.size(), filter, get, &v);
    EXPECT_EQ(0xFFFF, got[max]);   // nothing written behind the end
    got.resize(n);
    ASSERT_EQ(want, got);
  }
}

TEST(NodeLists, FilterContents) {
  const struct { NodeType t; bool people, repeaters; } cases[] = {
    { NODE_PERSON, true, false }, { NODE_REPEATER, false, true }, { NODE_ROOM, false, false },
    { NODE_SENSOR, false, false }, { NODE_UNKNOWN, false, false } };
  for (auto& c : cases) {
    EXPECT_TRUE(nodeMatches(c.t, NODES_ALL));
    EXPECT_EQ(c.people, nodeMatches(c.t, NODES_PEOPLE));
    EXPECT_EQ(c.repeaters, nodeMatches(c.t, NODES_REPEATERS));
  }
}

TEST(NodeLists, Order) {
  EXPECT_TRUE(nodeRanksAbove(true, 0, false, 100));
  EXPECT_FALSE(nodeRanksAbove(false, 100, true, 0));
  EXPECT_TRUE(nodeRanksAbove(false, 100, false, 99));
  EXPECT_TRUE(nodeRanksAbove(true, 4000000000u, true, 1));
  EXPECT_FALSE(nodeRanksAbove(true, 5, true, 5));
  EXPECT_FALSE(nodeRanksAbove(false, 0, false, 0));
}

TEST(NodeLists, ContactsKeys) {
  std::vector<TestNode> v = contacts();
  NodeKeys keys = keysOf(v);
  NodeSelection s = {};
  NodeFilter f = NODES_ALL;
  nodeSync(s, keys);
  EXPECT_EQ(NODES_NONE, contactsKey(s, f, keys, K_UP));
  EXPECT_EQ(0, s.list.sel);
  for (int i = 0; i < 20; i++) EXPECT_EQ(NODES_NONE, contactsKey(s, f, keys, K_DOWN));
  EXPECT_EQ(8, s.list.sel);
  EXPECT_EQ(5, s.list.top);
  EXPECT_EQ(NODES_OPEN, contactsKey(s, f, keys, K_ENTER));
  EXPECT_EQ(NODES_EXIT, contactsKey(s, f, keys, K_BACK));
  EXPECT_EQ(NODES_NONE, contactsKey(s, f, keys, 'x'));

  for (NodeFilter want : { NODES_PEOPLE, NODES_REPEATERS, NODES_ALL }) {
    EXPECT_EQ(NODES_FILTER, contactsKey(s, f, keys, K_RIGHT));
    EXPECT_EQ(want, f);
    EXPECT_EQ(0, s.list.sel);
  }
  for (NodeFilter want : { NODES_REPEATERS, NODES_PEOPLE, NODES_ALL }) {
    EXPECT_EQ(NODES_FILTER, contactsKey(s, f, keys, K_LEFT));
    EXPECT_EQ(want, f);
  }

  std::vector<TestNode> none;
  s = {};
  EXPECT_EQ(NODES_NONE, contactsKey(s, f, keysOf(none), K_ENTER));
  EXPECT_EQ(NODES_NONE, contactsKey(s, f, keysOf(none), K_DOWN));
  EXPECT_EQ(NODES_FILTER, contactsKey(s, f, keysOf(none), K_RIGHT));   // an empty filter can be left
  EXPECT_EQ(NODES_EXIT, contactsKey(s, f, keysOf(none), K_BACK));
}

TEST(NodeLists, SelectionFollowsTheNode) {
  std::vector<TestNode> v = contacts();
  NodeSelection s = {};
  nodeSync(s, keysOf(v));
  nodeListKey(s, keysOf(v), K_DOWN);
  EXPECT_EQ(0x5A, s.key[0]);

  std::swap(v[1], v[7]);
  EXPECT_TRUE(nodeSync(s, keysOf(v)));
  EXPECT_EQ(7, s.list.sel);
  EXPECT_EQ(4, s.list.top);
  std::swap(v[7], v[2]);
  EXPECT_EQ(NODES_OPEN, nodeListKey(s, keysOf(v), K_ENTER));
  EXPECT_EQ(2, s.list.sel);

  v.erase(v.begin() + 2);
  EXPECT_EQ(NODES_NONE, nodeListKey(s, keysOf(v), K_ENTER));   // was meant for the one that is gone
  EXPECT_EQ(2, s.list.sel);
  EXPECT_EQ(NODES_OPEN, nodeListKey(s, keysOf(v), K_ENTER));

  s = {};
  nodeSync(s, keysOf(v));
  for (int i = 0; i < 9; i++) nodeListKey(s, keysOf(v), K_DOWN);
  EXPECT_EQ(7, s.list.sel);
  v.resize(3);
  EXPECT_FALSE(nodeSync(s, keysOf(v)));
  EXPECT_EQ(2, s.list.sel);
  v.clear();
  EXPECT_FALSE(nodeSync(s, keysOf(v)));
  EXPECT_FALSE(s.has_key);
  EXPECT_TRUE(nodeSync(s, keysOf(v)));
}

// ---- Nearby scan ----

static NearbyRow near(uint8_t id, const char* name, float snr) {
  NearbyRow r = {};
  memset(r.key, id, sizeof(r.key));
  r.name = name;
  r.snr_x4 = (int8_t)(snr * 4);
  return r;
}

static NearbyModel nearModel(ScanState state, const std::vector<NearbyRow>& v) { return { state, (uint8_t)v.size(), v.data() }; }

static void nearbyScene(const char* name, const NearbyModel& m, int downs = 0) {
  NodeSelection s = {};
  nearbySync(s, m);
  while (downs-- > 0) nearbyKey(s, m, K_DOWN);
  FramebufferDisplay d;
  renderNearby(d, s, m);
  belowStatusBar(d, name);
}

TEST(Nearby, Snapshots) {
  std::vector<NearbyRow> v = { near(0xAB, "Hilltop", 8.5), near(0x3F, "Lighthouse North Tower", -12.5), near(0x77, NULL, -3.25),
                               near(0x08, "Old mill", 0), near(0x09, "Dam", 11) };
  nearbyScene("nearby-never", nearModel(SCAN_NEVER, {}));
  nearbyScene("nearby-scanning-empty", nearModel(SCAN_RUNNING, {}));
  nearbyScene("nearby-no-results", nearModel(SCAN_DONE, {}));
  nearbyScene("nearby-scanning-results", nearModel(SCAN_RUNNING, v));
  nearbyScene("nearby-results", nearModel(SCAN_DONE, v), 2);
  nearbyScene("nearby-results-last", nearModel(SCAN_DONE, v), 5);
}

TEST(Nearby, Keys) {
  std::vector<NearbyRow> v;
  NodeSelection s = {};
  EXPECT_EQ(NODES_SCAN, nearbyKey(s, nearModel(SCAN_NEVER, v), K_ENTER));
  EXPECT_EQ(NODES_NONE, nearbyKey(s, nearModel(SCAN_RUNNING, v), K_ENTER));
  for (char k : { K_UP, K_DOWN, K_LEFT, K_RIGHT }) {
    EXPECT_EQ(NODES_NONE, nearbyKey(s, nearModel(SCAN_RUNNING, v), k));
    EXPECT_EQ(0, s.list.sel);
  }
  v = { near(1, "One", 0), near(2, "Two", 0) };                         // results do not move the cursor from "Scan"
  EXPECT_EQ(NODES_SCAN, nearbyKey(s, nearModel(SCAN_DONE, v), K_ENTER));
  EXPECT_EQ(0, s.list.sel);
  for (int i = 0; i < 5; i++) nearbyKey(s, nearModel(SCAN_RUNNING, v), K_DOWN);
  EXPECT_EQ(2, s.list.sel);
  EXPECT_EQ(NODES_OPEN, nearbyKey(s, nearModel(SCAN_RUNNING, v), K_ENTER));
  v.insert(v.begin(), near(3, "Three", 0));
  EXPECT_EQ(NODES_OPEN, nearbyKey(s, nearModel(SCAN_DONE, v), K_ENTER));
  EXPECT_EQ(3, s.list.sel);
  EXPECT_EQ(NODES_EXIT, nearbyKey(s, nearModel(SCAN_DONE, v), K_BACK));
  v.clear();                                                            // a new scan
  EXPECT_EQ(NODES_NONE, nearbyKey(s, nearModel(SCAN_DONE, v), K_ENTER));
  EXPECT_EQ(0, s.list.sel);
  EXPECT_EQ(NODES_SCAN, nearbyKey(s, nearModel(SCAN_DONE, v), K_ENTER));
}
