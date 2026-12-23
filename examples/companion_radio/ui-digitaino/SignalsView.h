#pragma once

// The repeaters we hear and how well: three rows, and the exact values of the
// selected one below them. Pure: the caller fills a SignalsModel, already sorted.

#include "UIKit.h"

static const uint8_t SIGNAL_ROWS = 3;
static const uint8_t SIGNAL_ID_MAX = 4;

// As many bytes of the repeater's public key as were captured. Can grow from 1 byte
// while the repeater is shown.
struct SignalId {
  uint8_t len;                    // 0: none
  uint8_t bytes[SIGNAL_ID_MAX];
};

enum SignalTx : uint8_t {
  SIG_TX_UNKNOWN,   // "?"
  SIG_TX_PENDING,   // no value yet and a ping is on its way: blinking "?"
  SIG_TX_FAILED,    // "X"
  SIG_TX_KNOWN,
};

struct SignalRow {
  SignalId id;            // only the first byte is shown, never a name
  bool watched;
  bool has_rx;
  int8_t rx_snr_x4;       // quarter dB
  SignalTx tx;
  int8_t tx_snr_x4;       // only used with SIG_TX_KNOWN
  uint16_t rx_count, tx_count;
  uint32_t rtt_ms;        // 0: unknown
  uint32_t age_s;
};

struct SignalsModel {
  uint8_t count;
  const SignalRow* rows;  // best first
  bool blink_on;          // phase of the blinking "?"
  bool probing;           // a probe is running, only shown while the list is empty
};

struct SignalsState {     // zero it to open the page
  uikit::ListState list;
  SignalId sel;           // the selected repeater: rows change places as packets arrive
};

enum SignalsResult : uint8_t {
  SIGNALS_NONE,
  SIGNALS_OPEN,           // actions for rows[list.sel]
  SIGNALS_PROBE,          // the list is empty
  SIGNALS_EXIT,
};

// Row of this repeater, or -1 if it is gone (or if more than one could be it).
int signalsFind(const SignalsModel& m, const SignalId& id);
// Moves the selection to where the selected repeater is now; if it is gone, the
// selection stays at the same position. Call it before drawing; signalsKey() does it
// itself. False if something else is selected than before.
bool signalsSync(SignalsState& s, const SignalsModel& m);
// Draws only y >= 14; the caller draws the status bar.
void renderSignals(DisplayDriver& d, const SignalsState& s, const SignalsModel& m);
SignalsResult signalsKey(SignalsState& s, const SignalsModel& m, char key);

// "RX 8.5 TX 6.2 312ms", at most 21 characters. A minus sign takes the place of the space.
void formatSignalLine(char* buf, size_t n, const SignalRow& r);
// Packet count: "999", "1k", "65k".
void formatPacketCount(char* buf, size_t n, uint16_t count);
