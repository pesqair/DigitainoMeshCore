#pragma once

// The two Radio pages, Radio status and Packet log, with the actions of the first and the
// details of a packet. Pure: the caller fills a RadioModel for each call, only RadioState
// lives between calls.

#include "Card.h"

// A packet as it was received
struct PacketLogEntry {
  uint8_t payload_type;     // PAYLOAD_TYPE_*
  uint8_t route_type;       // ROUTE_TYPE_*
  uint8_t payload_len;
  uint8_t first_hop;        // first byte of the last hash in the path: who we heard a flood from
  int16_t rssi;
  int8_t snr_x4;
  uint8_t hops;             // in the path, of which
  uint8_t path_len;         // the first so many are in path[],
  uint8_t path_hash_size;   // with this many bytes each
  uint8_t path[12];
  uint32_t timestamp;       // millis()
};

struct PacketLog {
  uint8_t count;
  uint32_t newest;          // serial number of the newest packet; each one is one higher
  const PacketLogEntry* (*at)(void* ctx, uint8_t pos);   // newest first
  void* ctx;
};

struct RadioModel {
  float freq_mhz, bw_khz;
  uint8_t sf, cr;
  int8_t tx_dbm;
  int noise_floor;          // dBm, 0: not measured yet
  // Since the start
  uint32_t received, receive_errors, sent;
  uint32_t rx_air_s, tx_air_s;
  PacketLog log;
  uint32_t now_ms;
};

enum RadioPage : uint8_t { RADIO_STATUS, RADIO_PACKETS };

struct RadioState {
  RadioPage first;          // Back from this one leaves the section
  RadioPage page;
  bool sheet;               // the actions of Radio status are open
  CardState card;           // of the actions, or of the open packet
  uikit::ListState list;    // the packet log
  bool pinned;              // the selection was moved off the first row: it stays on its packet.
                            // Else it is on the newest one, whatever arrives.
  uint32_t serial;          // of the packet that is marked on screen, 0: none yet
  bool detail;
  PacketLogEntry packet;    // the open one. A copy: the log may drop it
};

enum RadioResult : uint8_t {
  RADIO_NONE,
  RADIO_CHANGED,            // Nothing was done: the packet that was marked on screen is gone.
                            // Ignore Enter for a moment, as after radioSync().
  RADIO_EXIT,
  RADIO_SETTINGS,           // open the radio settings
};

void radioOpen(RadioState& s, RadioPage page);
// Call before drawing, and only then: keys act on what was marked at the last call. Keeps the
// selection on the newest packet or, once it was moved, on its own. False if the log has
// dropped that one: now the oldest is selected.
bool radioSync(RadioState& s, const RadioModel& m);
// Draws only y >= 14; the caller draws the status bar.
void renderRadio(DisplayDriver& d, const RadioState& s, const RadioModel& m);
RadioResult radioKey(RadioState& s, const RadioModel& m, char key);

// "TXT AB  -92/9" and "5s": type, who we heard it from, RSSI and rounded SNR. "D": from the
// sender itself, "--": not known.
void formatPacketRow(const PacketLogEntry& p, uint32_t now_ms, char* text, size_t text_n, char* right, size_t right_n);
void formatBandwidth(char* buf, size_t n, float khz);          // "62.5 kHz", at most 9 characters
void formatAirTime(char* buf, size_t n, uint32_t seconds);     // "45s", "12m 34s", "3h 12m"
