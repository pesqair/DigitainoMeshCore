// The repeater table of DigitainoUI: order, removal, and what a signal probe does to it.
#include <gtest/gtest.h>
#include <initializer_list>
#include <vector>

#include <Arduino.h>
#include "../../examples/companion_radio/DigitainoUI.h"

class TestUI : public DigitainoUI {
public:
  TestUI() : DigitainoUI(NULL) {
    memset(_signals, 0, sizeof(_signals));
    memset(_known_rpts, 0, sizeof(_known_rpts));
  }
  void onMessageRecv(mesh::Packet*, const ContactInfo&, uint8_t, uint32_t, const char*) override { }
  void onChannelMessageRecv(mesh::Packet*, ChannelDetails&, const char*) override { }
  void onQueueSizeChanged(int) override { }
  void notify(UIEventType) override { }
  void loop() override { }

  SignalEntry& add(uint8_t id, bool has_rx, int rx, bool has_tx, int tx) {
    SignalEntry& e = _signals[_signal_count++];
    e.id = id;
    e.has_rx = has_rx;
    e.rx_snr_x4 = rx;
    e.has_tx = has_tx;
    e.tx_snr_x4 = tx;
    return e;
  }
  std::vector<int> ids() const {
    std::vector<int> v;
    for (int i = 0; i < _signal_count; i++) v.push_back(_signals[i].id);
    return v;
  }
  std::vector<int> queue() const { return std::vector<int>(_auto_ping_queue, _auto_ping_queue + _auto_ping_queue_count); }
  std::vector<int> sorted() const {
    uint8_t order[SIGNAL_MAX];
    std::vector<int> v;
    uint8_t n = sortSignals(order);
    for (int i = 0; i < n; i++) v.push_back(_signals[order[i]].id);
    return v;
  }
  void answer(uint8_t id, int rx_x4, int tx_x4) {
    const uint8_t key[32] = { id, 0x11, 0x22, 0x33 };
    onProbeAnswer(key, sizeof(key), rx_x4, tx_x4);
  }
  void answerFrom(uint8_t k0, uint8_t k1, uint8_t k2, int rx_x4, int tx_x4) {
    const uint8_t key[32] = { k0, k1, k2, 0x33 };
    onProbeAnswer(key, sizeof(key), rx_x4, tx_x4);
  }
};

typedef std::vector<int> V;

TEST(SignalTable, SortsBothWaysFirstAndLeavesTheTableAlone) {
  TestUI ui;
  EXPECT_EQ(V(), ui.sorted());
  ui.add(1, true, 40, false, 0);
  ui.add(2, true, 0, true, 0);
  ui.add(3, true, 40, true, -60);   // as good as its weak leg
  ui.add(4, true, 20, true, 20);
  ui.add(5, true, 40, false, 0);    // equal ones keep their order
  EXPECT_EQ(V({ 4, 2, 3, 1, 5 }), ui.sorted());
  EXPECT_EQ(V({ 1, 2, 3, 4, 5 }), ui.ids());
}

TEST(SignalTable, RemoveChecksThePosition) {
  TestUI ui;
  ui.removeSignal(0);
  EXPECT_EQ(0, ui._signal_count);
  for (int id = 1; id <= SIGNAL_MAX; id++) ui.add(id, true, 0, false, 0);
  ui.removeSignal(-1);
  ui.removeSignal(SIGNAL_MAX);
  EXPECT_EQ(SIGNAL_MAX, ui._signal_count);
  ui.removeSignal(SIGNAL_MAX - 1);
  ui.removeSignal(2);
  ui.removeSignal(0);
  EXPECT_EQ(V({ 2, 4, 5, 6, 7 }), ui.ids());
  while (ui._signal_count > 0) ui.removeSignal(0);
  ui.removeSignal(0);
  EXPECT_EQ(0, ui._signal_count);
}

TEST(SignalTable, AProbeAnswerMeasuresBothDirectionsWithoutAPing) {
  g_mock_millis = 5000;
  TestUI ui;
  ui.answer(1, 20, -30);             // new
  const TestUI::SignalEntry& a = ui._signals[0];
  EXPECT_EQ(3, a.id_len);
  EXPECT_EQ(0x11, a.id_hash[1]);
  EXPECT_TRUE(a.has_rx && a.has_tx && !a.tx_failed);
  EXPECT_EQ(20, a.rx_snr_x4);
  EXPECT_EQ(-30, a.tx_snr_x4);
  EXPECT_EQ(1, a.rx_count);
  EXPECT_EQ(1, a.tx_count);
  EXPECT_EQ(0u, a.last_rtt_ms);
  EXPECT_EQ(5000u, a.last_heard);
  EXPECT_EQ(5000u, a.last_tx_time);
  EXPECT_EQ(5000u, a.last_ping_time);   // checked: the sweep doesn't have to
  EXPECT_EQ(5000u, ui._signal_time);

  TestUI::SignalEntry& b = ui.add(2, true, 0, false, 0);   // known by one byte, and its pings failed
  b.tx_failed = true;
  b.fail_count = 5;
  b.last_rtt_ms = 312;
  b.rx_count = b.tx_count = 7;
  g_mock_millis = 6000;
  ui.answer(2, 40, 16);
  EXPECT_EQ(2, ui._signal_count);
  EXPECT_EQ(3, b.id_len);
  EXPECT_EQ(10, b.rx_snr_x4);        // averaged
  EXPECT_EQ(16, b.tx_snr_x4);
  EXPECT_TRUE(b.has_tx && !b.tx_failed);
  EXPECT_EQ(0, b.fail_count);
  EXPECT_EQ(312u, b.last_rtt_ms);    // a probe measures no round trip
  EXPECT_EQ(8, b.rx_count);
  EXPECT_EQ(8, b.tx_count);
  EXPECT_EQ(6000u, b.last_heard);
  EXPECT_EQ(V(), ui.queue());
}

TEST(SignalTable, AProbeFillsTheTableAndNoMore) {
  TestUI ui;
  for (int id = 1; id <= SIGNAL_MAX + 2; id++) ui.answer(id, id, id);
  EXPECT_EQ(V({ 1, 2, 3, 4, 5, 6, 7, 8 }), ui.ids());
  ui.answer(8, 8, 33);               // the known ones are still refreshed
  EXPECT_EQ(33, ui._signals[7].tx_snr_x4);
  EXPECT_EQ(V(), ui.queue());
}

// The table is keyed by the first byte, so two repeaters can meet in one entry
TEST(SignalTable, AnAnswerFromAnotherRepeaterWithTheSameFirstByteIsNotCredited) {
  g_mock_millis = 5000;
  TestUI ui;
  ui.answerFrom(0xAB, 0x11, 0x22, -20, -48);
  TestUI::SignalEntry& a = ui._signals[0];
  a.has_tx = false;
  a.tx_failed = true;                // then its pings failed
  g_mock_millis = 9000;
  ui.answerFrom(0xAB, 0x33, 0x44, -5, 36);
  EXPECT_EQ(1, ui._signal_count);
  EXPECT_EQ(0x11, a.id_hash[1]);
  EXPECT_EQ(0x22, a.id_hash[2]);
  EXPECT_EQ(-20, a.rx_snr_x4);
  EXPECT_TRUE(!a.has_tx && a.tx_failed);
  EXPECT_EQ(1, a.rx_count);
  EXPECT_EQ(5000u, a.last_heard);

  // known by two bytes: the third may be added, but only by the same repeater
  TestUI two;
  const uint8_t h[2] = { 0xAB, 0x11 };
  two.setSignalHash(two._signals[two._signal_count++], h, 2);
  two.answerFrom(0xAB, 0x33, 0x44, 8, 8);
  EXPECT_EQ(2, two._signals[0].id_len);
  EXPECT_FALSE(two._signals[0].has_tx);
  two.answerFrom(0xAB, 0x11, 0x22, 8, 12);
  EXPECT_EQ(3, two._signals[0].id_len);
  EXPECT_EQ(0x22, two._signals[0].id_hash[2]);
  EXPECT_EQ(12, two._signals[0].tx_snr_x4);

  // known by one byte only: nothing to tell them apart by, the answer is taken
  TestUI one;
  one.add(0xAB, true, 0, false, 0);
  one.answerFrom(0xAB, 0x33, 0x44, 8, 8);
  EXPECT_EQ(3, one._signals[0].id_len);
  EXPECT_TRUE(one._signals[0].has_tx);
}

// Only the path of a flood ends with the node we heard. Every packet counts for the bar.
TEST(SignalTable, OnlyARepeaterThatWeHeardIsCredited) {
  const uint8_t path[] = { 0xA1, 0xA2, 0xB1, 0xB2, 0xC1, 0xC2 };
  const struct { uint8_t route, type, path_len; int credited; uint8_t id_len; } cases[] = {
    { ROUTE_TYPE_FLOOD, PAYLOAD_TYPE_TXT_MSG, 3, 0xB1, 1 },
    { ROUTE_TYPE_FLOOD, PAYLOAD_TYPE_ADVERT, 0x40 | 3, 0xC1, 2 },   // three hops of two bytes
    { ROUTE_TYPE_TRANSPORT_FLOOD, PAYLOAD_TYPE_GRP_TXT, 1, 0xA1, 1 },
    { ROUTE_TYPE_FLOOD, PAYLOAD_TYPE_ADVERT, 0, -1, 0 },
    { ROUTE_TYPE_FLOOD, PAYLOAD_TYPE_ADVERT, 0x40, -1, 0 },
    { ROUTE_TYPE_DIRECT, PAYLOAD_TYPE_TXT_MSG, 3, -1, 0 },          // still ahead of it
    { ROUTE_TYPE_DIRECT, PAYLOAD_TYPE_ACK, 0, -1, 0 },
    { ROUTE_TYPE_TRANSPORT_DIRECT, PAYLOAD_TYPE_RESPONSE, 2, -1, 0 },
    { ROUTE_TYPE_TRANSPORT_DIRECT, PAYLOAD_TYPE_ADVERT, 0, -1, 0 },
    { ROUTE_TYPE_DIRECT, PAYLOAD_TYPE_TRACE, 2, -1, 0 },            // SNR values
    { ROUTE_TYPE_FLOOD, PAYLOAD_TYPE_TRACE, 2, -1, 0 } };
  for (auto& c : cases) {
    g_mock_millis = 7000;
    TestUI ui;
    ui._probe_done = true;
    ui.onRxPath(c.route, c.type, c.path_len, path, -91, -20);
    EXPECT_EQ(c.credited < 0 ? V() : V({ c.credited }), ui.ids()) << (int)c.route << " " << (int)c.type;
    EXPECT_EQ(c.credited < 0 ? V() : V({ c.credited }), ui.queue());   // pinged only if heard
    EXPECT_EQ(c.credited < 0 ? 0 : c.credited, ui._last_rx_id);
    EXPECT_EQ(7000u, ui._last_rx_time);
    EXPECT_EQ(-91, ui._last_rx_rssi);
    EXPECT_EQ(-20, ui._last_rx_snr_x4);
    EXPECT_FALSE(ui._probe_done);
    if (c.credited >= 0) {
      EXPECT_EQ(c.id_len, ui._signals[0].id_len);
      EXPECT_EQ(-20, ui._signals[0].rx_snr_x4);
    }
  }
}

// A watched repeater that is only named in direct routes is silent
TEST(SignalTable, ADirectRouteDoesNotKeepARepeaterAlive) {
  const uint8_t path[] = { 0xA1, 0xB1 };
  g_mock_millis = 1000;
  TestUI ui;
  ui.onRxPath(ROUTE_TYPE_FLOOD, PAYLOAD_TYPE_ADVERT, 2, path, -90, 20);
  g_mock_millis = 9000;
  ui.onRxPath(ROUTE_TYPE_DIRECT, PAYLOAD_TYPE_TXT_MSG, 2, path, -60, 40);
  EXPECT_EQ(1000u, ui._signals[0].last_heard);
  EXPECT_EQ(1, ui._signals[0].rx_count);
  EXPECT_EQ(20, ui._signals[0].rx_snr_x4);
  EXPECT_EQ(1000u, ui._signal_time);
  EXPECT_EQ(40, ui._last_rx_snr_x4);
  ui.onRxPath(ROUTE_TYPE_FLOOD, PAYLOAD_TYPE_ADVERT, 2, path, -90, 20);
  EXPECT_EQ(9000u, ui._signals[0].last_heard);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
