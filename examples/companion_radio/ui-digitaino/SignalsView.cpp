#include "SignalsView.h"

#include <stdio.h>

using namespace uikit;

static const int ID_X = 8;
static const int RX_X = 22;
static const int TX_X = 38;
static const int COUNT_X = 55;
static const int AGE_END = 126;     // right-aligned, as in every list
static const int BARS_H = 7;        // as tall as a letter
static const int LINE_Y = LIST_Y + SIGNAL_ROWS * LIST_ROW_H + 1;
static const int RULE_Y = LINE_Y - 2;   // touches neither the row above nor the line

static bool sameId(const SignalId& a, const SignalId& b) {
  return a.len > 0 && a.len == b.len && memcmp(a.bytes, b.bytes, a.len) == 0;
}

int signalsFind(const SignalsModel& m, const SignalId& id) {
  if (id.len == 0) return -1;
  for (uint8_t i = 0; i < m.count; i++) {
    if (sameId(m.rows[i].id, id)) return i;
  }
  // More (or fewer) bytes are known by now: the common ones decide, if only one row fits
  int found = -1;
  for (uint8_t i = 0; i < m.count; i++) {
    const SignalId& r = m.rows[i].id;
    uint8_t n = r.len < id.len ? r.len : id.len;
    if (n == 0 || memcmp(r.bytes, id.bytes, n) != 0) continue;
    if (found >= 0) return -1;
    found = i;
  }
  return found;
}

static void rememberSelected(SignalsState& s, const SignalsModel& m) {
  if (m.count > 0) s.sel = m.rows[s.list.sel].id;
  else s.sel.len = 0;
}

bool signalsSync(SignalsState& s, const SignalsModel& m) {
  int i = signalsFind(m, s.sel);
  bool same = i >= 0 || (s.sel.len == 0 && m.count == 0);
  if (i >= 0) s.list.sel = i;
  listClamp(s.list, m.count, SIGNAL_ROWS);
  rememberSelected(s, m);
  return same;
}

void formatPacketCount(char* buf, size_t n, uint16_t count) {
  if (count < 1000) snprintf(buf, n, "%u", (unsigned)count);
  else snprintf(buf, n, "%uk", count / 1000u);
}

static void formatRtt(char* buf, size_t n, uint32_t ms) {
  if (ms < 1000) snprintf(buf, n, "%lums", (unsigned long)ms);
  else if (ms < 10000) snprintf(buf, n, "%lu.%lus", (unsigned long)(ms / 1000), (unsigned long)(ms % 1000 / 100));
  else snprintf(buf, n, "%lus", (unsigned long)(ms < 1000000 ? ms / 1000 : 999));
}

void formatSignalLine(char* buf, size_t n, const SignalRow& r) {
  char rx[8] = " ?", tx[8] = " ?", rtt[8] = "";
  if (r.has_rx) snprintf(rx, sizeof(rx), "%s%.1f", r.rx_snr_x4 < 0 ? "" : " ", r.rx_snr_x4 / 4.0f);
  if (r.tx == SIG_TX_FAILED) {
    snprintf(tx, sizeof(tx), " fail");
  } else if (r.tx == SIG_TX_KNOWN) {
    snprintf(tx, sizeof(tx), "%s%.1f", r.tx_snr_x4 < 0 ? "" : " ", r.tx_snr_x4 / 4.0f);
    if (r.rtt_ms > 0) formatRtt(rtt, sizeof(rtt), r.rtt_ms);
  }
  snprintf(buf, n, "RX%s TX%s%s%s", rx, tx, rtt[0] ? " " : "", rtt);
}

static void drawRow(DisplayDriver& d, int row, bool selected, const SignalRow& r, bool blink_on) {
  char buf[16], rx[6], tx[6];
  int y = LIST_Y + row * LIST_ROW_H;
  drawListRow(d, row, selected, NULL, NULL);
  if (r.watched && selected) d.fillRect(5, y + 5, 2, 2);   // beside the ">", so both can be seen
  else if (r.watched) d.fillRect(2, y + 3, 2, 2);

  snprintf(buf, sizeof(buf), "%02X", (unsigned)r.id.bytes[0]);
  d.setCursor(ID_X, y);
  d.print(buf);

  if (r.has_rx) drawSignalBars(d, RX_X, y, snrToBars(r.rx_snr_x4), false, BARS_H);
  else drawTextClipped(d, RX_X + 3, y, 1, "?");

  if (r.tx == SIG_TX_KNOWN) drawSignalBars(d, TX_X, y, snrToBars(r.tx_snr_x4), true, BARS_H);
  else if (r.tx == SIG_TX_FAILED) drawTextClipped(d, TX_X + 3, y, 1, "X");
  else if (r.tx != SIG_TX_PENDING || blink_on) drawTextClipped(d, TX_X + 3, y, 1, "?");

  formatPacketCount(rx, sizeof(rx), r.rx_count);
  formatPacketCount(tx, sizeof(tx), r.tx_count);
  snprintf(buf, sizeof(buf), "%s/%s", rx, tx);
  d.setCursor(COUNT_X, y);
  d.print(buf);

  formatAge(buf, sizeof(buf), r.age_s);
  d.drawTextRightAlign(AGE_END, y, buf);
}

void renderSignals(DisplayDriver& d, const SignalsState& state, const SignalsModel& m) {
  SignalsState s = state;
  signalsSync(s, m);

  char buf[24] = "";
  if (m.count > 0) snprintf(buf, sizeof(buf), "%u/%u", s.list.sel + 1u, (unsigned)m.count);
  drawHeader(d, "Signals", buf);
  if (m.count == 0) {
    d.drawTextCentered(SCREEN_W / 2, LIST_Y + 9, "Nothing heard yet");
    d.drawTextCentered(SCREEN_W / 2, LIST_Y + 21, m.probing ? "Probing..." : "Press to probe");
    return;
  }

  for (uint8_t row = 0; row < SIGNAL_ROWS && s.list.top + row < m.count; row++) {
    uint8_t i = s.list.top + row;
    drawRow(d, row, i == s.list.sel, m.rows[i], m.blink_on);
  }
  d.fillRect(0, RULE_Y, SCREEN_W, 1);
  formatSignalLine(buf, sizeof(buf), m.rows[s.list.sel]);
  d.setCursor(2, LINE_Y);
  d.print(buf);
}

SignalsResult signalsKey(SignalsState& s, const SignalsModel& m, char key) {
  bool same = signalsSync(s, m);
  if (listKey(s.list, key, SIGNAL_ROWS)) {
    rememberSelected(s, m);
    return SIGNALS_NONE;
  }
  uint8_t k = (uint8_t)key;
  if (k == KEY_CANCEL) return SIGNALS_EXIT;
  // Not if the repeater vanished just before the press: it was not meant for its successor
  if (k == KEY_ENTER && same) return m.count > 0 ? SIGNALS_OPEN : SIGNALS_PROBE;
  return SIGNALS_NONE;
}
