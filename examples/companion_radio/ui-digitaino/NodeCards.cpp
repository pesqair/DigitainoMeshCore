#include "NodeCards.h"

#include <stdio.h>

using namespace uikit;

// ---- Actions ----

uint8_t signalActions(bool watched, NodeAction* out) {
  out[0] = NODE_ACT_PING;
  out[1] = watched ? NODE_ACT_UNWATCH : NODE_ACT_WATCH;
  out[2] = NODE_ACT_PROBE_ALL;
  out[3] = NODE_ACT_DELETE;
  return 4;
}

uint8_t contactActions(NodeType type, bool has_gps, bool has_position, NodeAction* out) {
  uint8_t n = 0;
  if (type == NODE_PERSON) out[n++] = NODE_ACT_MESSAGE;
  if (type == NODE_REPEATER) out[n++] = NODE_ACT_PING;
  out[n++] = NODE_ACT_FIND_PATH;
  out[n++] = NODE_ACT_TELEMETRY;
  if (type == NODE_REPEATER) out[n++] = NODE_ACT_STATUS;
  if (type == NODE_PERSON && has_gps) {
    out[n++] = NODE_ACT_SEND_LOCATION;
    out[n++] = NODE_ACT_ASK_LOCATION;
  }
  if (has_gps && has_position) out[n++] = NODE_ACT_NAVIGATE;   // last: it can appear while the card is open
  return n;
}

uint8_t nearbyActions(NodeType type, bool in_contacts, bool has_gps, bool has_position, NodeAction* out) {
  if (!in_contacts) return 0;
  return contactActions(type == NODE_REPEATER ? NODE_REPEATER : NODE_SENSOR, has_gps, has_position, out);
}

const char* nodeActionLabel(NodeAction a) {
  switch (a) {
    case NODE_ACT_MESSAGE:       return "Message";
    case NODE_ACT_PING:          return "Ping";
    case NODE_ACT_FIND_PATH:     return "Find path";
    case NODE_ACT_TELEMETRY:     return "Telemetry";
    case NODE_ACT_STATUS:        return "Status";
    case NODE_ACT_SEND_LOCATION: return "Send location";
    case NODE_ACT_ASK_LOCATION:  return "Ask location";
    case NODE_ACT_NAVIGATE:      return "Navigate";
    case NODE_ACT_WATCH:         return "Watch";
    case NODE_ACT_UNWATCH:       return "Unwatch";
    case NODE_ACT_PROBE_ALL:     return "Probe all";
    case NODE_ACT_DELETE:        return "Delete";
  }
  return "";
}

// ---- Texts ----

void formatCardTitle(char* buf, size_t n, const uint8_t* id, uint8_t len, const char* name) {
  char hex[2 * SIGNAL_ID_MAX + 1] = "";
  if (len > SIGNAL_ID_MAX) len = SIGNAL_ID_MAX;
  for (uint8_t i = 0; i < len; i++) snprintf(hex + 2 * i, 3, "%02X", (unsigned)id[i]);
  snprintf(buf, n, "<%s>%s%s", hex, name && name[0] ? " " : "", name ? name : "");
}

// Adds lines while there is room
struct Lines {
  NodeLine* out;
  uint8_t max, n;
  Lines(NodeLine* o, uint8_t m) : out(o), max(m), n(0) { }
  char* next() { return n < max ? out[n++] : NULL; }
};
#define ADD(l, ...) do { char* p_ = (l).next(); if (p_) snprintf(p_, sizeof(NodeLine), __VA_ARGS__); } while (0)

static void addHeard(Lines& l, uint32_t age_s) {
  char age[4];
  if (age_s == NODE_AGE_UNKNOWN) {
    ADD(l, "Heard: never");
  } else {
    formatAge(age, sizeof(age), age_s);
    ADD(l, "Heard: %s ago", age);
  }
}

uint8_t signalInfo(const SignalRow& r, NodeLine* out, uint8_t max) {
  Lines l(out, max);
  if (r.has_rx) ADD(l, "RX: %.1f dB", r.rx_snr_x4 / 4.0f);
  else ADD(l, "RX: ?");
  if (r.tx == SIG_TX_KNOWN) ADD(l, "TX: %.1f dB", r.tx_snr_x4 / 4.0f);
  else ADD(l, r.tx == SIG_TX_FAILED ? "TX: FAILED" : "TX: ?");
  ADD(l, "Pkts: %urx/%utx", (unsigned)r.rx_count, (unsigned)r.tx_count);
  if (r.rtt_ms > 0) ADD(l, "RTT: %lums", (unsigned long)r.rtt_ms);
  else ADD(l, "RTT: ?");
  addHeard(l, r.age_s);
  return l.n;
}

static const uint8_t HOPS_AFTER_LABEL = 5;   // "Path: AB CD EF 01 23"
static const uint8_t HOPS_PER_LINE = 7;
static const uint8_t HOP_LINES = 3;

// The first byte of each hop from `from` on, at most `count`
static void hopChain(char* buf, size_t n, const NodeInfo& i, uint8_t from, uint8_t count) {
  uint8_t size = i.hash_size ? i.hash_size : 1;
  size_t pos = 0;
  buf[0] = 0;
  for (uint8_t h = from; h < i.hops && h - from < count && pos + 4 <= n; h++) {
    pos += snprintf(buf + pos, n - pos, "%s%02X", h > from ? " " : "", (unsigned)i.path[h * size]);
  }
}

static void addPath(Lines& l, const NodeInfo& i) {
  NodeLine hops;
  if (i.hops == 0) {
    ADD(l, "Path: Direct");
  } else if (i.hops <= HOPS_AFTER_LABEL) {
    hopChain(hops, sizeof(hops), i, 0, HOPS_AFTER_LABEL);
    ADD(l, "Path: %s", hops);
  } else {
    ADD(l, "Path: %u hops", (unsigned)i.hops);
    int room = l.max - l.n - 1;   // one is for the signal
    for (uint8_t row = 0, from = 0; row < HOP_LINES && row < room && from < i.hops; row++, from += HOPS_PER_LINE) {
      bool cut = (row + 1 == HOP_LINES || row + 1 == room) && i.hops - from > HOPS_PER_LINE;
      hopChain(hops, sizeof(hops), i, from, cut ? HOPS_PER_LINE - 1 : HOPS_PER_LINE);
      ADD(l, "%s%s", hops, cut ? " .." : "");
    }
  }
  ADD(l, "Path %ddBm %.1fdB", (int)i.rssi, i.snr_x4 / 4.0f);
}

uint8_t nodeInfo(const NodeInfo& i, NodeLine* out, uint8_t max) {
  Lines l(out, max);
  if (i.has_heard) addHeard(l, i.heard_s);
  if (i.has_path) addPath(l, i);
  if (i.has_telemetry) {
    ADD(l, "Battery: %.2fV", i.voltage);
    if (i.temperature > -274) ADD(l, "Temp: %.1fC", i.temperature);
  }
  if (i.has_status) {
    unsigned long d = i.uptime_s / 86400, h = i.uptime_s % 86400 / 3600, m = i.uptime_s % 3600 / 60;
    if (d > 0) ADD(l, "Up: %lud %luh %lum", d, h, m);
    else ADD(l, "Up: %luh %lum", h, m);
    ADD(l, "Battery: %.2fV", i.batt_mv / 1000.0f);
  }
  return l.n;
}

uint8_t nearbyInfo(NodeType type, int8_t rx_snr_x4, int8_t tx_snr_x4, int16_t rssi, uint8_t hops, NodeLine* out, uint8_t max) {
  Lines l(out, max);
  ADD(l, "RX: %.1f dB", rx_snr_x4 / 4.0f);
  ADD(l, "TX: %.1f dB", tx_snr_x4 / 4.0f);
  ADD(l, "RSSI: %d dBm", (int)rssi);
  ADD(l, "Hops: %u", (unsigned)hops);
  ADD(l, "Type: %s", type == NODE_REPEATER ? "Repeater" : "Sensor");
  return l.n;
}

uint8_t pingInfo(uint32_t rtt_ms, float snr_there, float snr_back, NodeLine* out, uint8_t max) {
  Lines l(out, max);
  ADD(l, "RTT: %lums", (unsigned long)rtt_ms);
  ADD(l, "SNR there: %.1fdB", snr_there);
  ADD(l, "SNR back: %.1fdB", snr_back);
  return l.n;
}
