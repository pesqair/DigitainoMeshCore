#pragma once

// What the cards of the Mesh nodes section say: which actions in which order, and the
// information lines. Drawn with Card.h; the lines also serve as answers in RequestView.h.
// Pure.

#include "Card.h"
#include "NodeList.h"
#include "SignalsView.h"

enum NodeAction : uint8_t {
  NODE_ACT_MESSAGE,
  NODE_ACT_PING,
  NODE_ACT_FIND_PATH,
  NODE_ACT_TELEMETRY,
  NODE_ACT_STATUS,
  NODE_ACT_SEND_LOCATION,
  NODE_ACT_ASK_LOCATION,
  NODE_ACT_NAVIGATE,
  NODE_ACT_WATCH,
  NODE_ACT_UNWATCH,
  NODE_ACT_PROBE_ALL,
  NODE_ACT_DELETE,
};
static const uint8_t NODE_ACTIONS_MAX = 6;   // on one card

// These fill `out` (room for NODE_ACTIONS_MAX) in the order of the card's rows and return
// how many there are. has_gps: this firmware can send positions and navigate.
uint8_t signalActions(bool watched, NodeAction* out);
uint8_t contactActions(NodeType type, bool has_gps, bool has_position, NodeAction* out);
// None if the node is not in the contacts
uint8_t nearbyActions(NodeType type, bool in_contacts, bool has_gps, bool has_position, NodeAction* out);
const char* nodeActionLabel(NodeAction a);

// "<A1B2> Name", or "<A1B2>" without a name. id: at most 4 bytes.
void formatCardTitle(char* buf, size_t n, const uint8_t* id, uint8_t len, const char* name);

typedef char NodeLine[22];   // a full row
static const uint8_t NODE_LINES_MAX = 15;

// What is known about a contact. Only the parts that are set get lines.
struct NodeInfo {
  bool has_heard;
  uint32_t heard_s;          // seconds ago, or NODE_AGE_UNKNOWN: "Heard: never"

  bool has_path;             // as last found
  uint8_t hops;              // 0: direct
  uint8_t hash_size;         // bytes per hop in path, 0 counts as 1
  const uint8_t* path;
  int16_t rssi;
  int8_t snr_x4;

  bool has_telemetry;
  float voltage;
  float temperature;         // Celsius, -274: not available

  bool has_status;
  uint32_t uptime_s;
  uint16_t batt_mv;
};

// These write at most `max` lines and return how many. With few lines the list of hops
// is cut ("..") rather than what comes after it.
uint8_t signalInfo(const SignalRow& r, NodeLine* out, uint8_t max);
uint8_t nodeInfo(const NodeInfo& i, NodeLine* out, uint8_t max);
uint8_t nearbyInfo(NodeType type, int8_t rx_snr_x4, int8_t tx_snr_x4, int16_t rssi, uint8_t hops, NodeLine* out, uint8_t max);
uint8_t pingInfo(uint32_t rtt_ms, float snr_there, float snr_back, NodeLine* out, uint8_t max);
