#include "RadioView.h"

#include <stdio.h>
#include "../RxPath.h"

using namespace uikit;

static const int TEXT_X = 2;

// ---- Texts ----

// Two decimals at most, and only those that are needed
static void formatDecimal(char* buf, size_t n, float v) {
  snprintf(buf, n, "%.2f", v);
  size_t len = strlen(buf);
  while (len > 0 && buf[len - 1] == '0') buf[--len] = 0;
  if (len > 0 && buf[len - 1] == '.') buf[--len] = 0;
}

void formatBandwidth(char* buf, size_t n, float khz) {
  char v[12];
  formatDecimal(v, sizeof(v), khz);
  snprintf(buf, n, "%s kHz", v);
}

void formatAirTime(char* buf, size_t n, uint32_t s) {
  if (s < 60) snprintf(buf, n, "%us", (unsigned)s);
  else if (s < 3600) snprintf(buf, n, "%um %us", (unsigned)(s / 60), (unsigned)(s % 60));
  else snprintf(buf, n, "%luh %um", (unsigned long)(s / 3600), (unsigned)(s / 60 % 60));
}

static const struct { const char* brief; const char* full; } TYPES[] = {   // by PAYLOAD_TYPE_*
  { "REQ", "Request" },      { "RSP", "Response" },      { "TXT", "Text message" }, { "ACK", "Ack" },
  { "ADV", "Advert" },       { "GRP", "Group text" },    { "GRP", "Group data" },   { "ANO", "Anon. request" },
  { "PTH", "Path" },         { "TRC", "Trace" },         { "MPT", "Multipart" },    { "CTL", "Control" },
  { "???", "Unknown" },      { "???", "Unknown" },       { "???", "Unknown" },      { "RAW", "Raw" },
};

// Bytes that are not hashes: a trace collects the SNR of each hop there
static bool pathIsSnr(const PacketLogEntry& p) { return p.payload_type == PAYLOAD_TYPE_TRACE; }

enum HeardFrom : uint8_t { FROM_SENDER, FROM_HOP, FROM_UNKNOWN };

static HeardFrom heardFrom(const PacketLogEntry& p) {
  if (pathEndsWithTransmitter(p.route_type, p.payload_type)) return p.hops > 0 ? FROM_HOP : FROM_SENDER;
  if (p.hops > 0) return FROM_UNKNOWN;
  // A direct route with no hops ahead: from its sender, or from the last hop, which took itself
  // off. These are not relayed that way, and each hop of a trace leaves its SNR.
  if (pathIsSnr(p) || p.payload_type == PAYLOAD_TYPE_CONTROL) return FROM_SENDER;
  // With transport codes it is the advert of a contact that somebody else shares,
  // see BaseChatMesh::shareContactZeroHop()
  return p.payload_type == PAYLOAD_TYPE_ADVERT && p.route_type == ROUTE_TYPE_DIRECT ? FROM_SENDER : FROM_UNKNOWN;
}

void formatPacketRow(const PacketLogEntry& p, uint32_t now_ms, char* text, size_t text_n, char* right, size_t right_n) {
  char from[3] = "--";
  HeardFrom heard = heardFrom(p);
  if (heard == FROM_HOP) snprintf(from, sizeof(from), "%02X", (unsigned)p.first_hop);
  else if (heard == FROM_SENDER) strcpy(from, "D ");
  int snr = (p.snr_x4 + (p.snr_x4 < 0 ? -2 : 2)) / 4;
  snprintf(text, text_n, "%s %s %4d/%d", TYPES[p.payload_type & 0x0F].brief, from, p.rssi, snr);
  formatAge(right, right_n, (now_ms - p.timestamp) / 1000);
}

// ---- Cards ----

static const uint8_t LINES_MAX = 11;   // a packet with the longest path

namespace {   // NodeCards.cpp has another Lines
struct Lines {
  char text[LINES_MAX][24];
  const char* rows[LINES_MAX];
  uint8_t n;
  Lines() : n(0) { }
  char* next() {
    if (n < LINES_MAX) rows[n] = text[n];
    return n < LINES_MAX ? text[n++] : text[LINES_MAX - 1];
  }
};
}
#define ADD(l, ...) snprintf((l).next(), sizeof((l).text[0]), __VA_ARGS__)

static CardModel cardOf(const Lines& l, const char* title, uint8_t actions) { return { title, l.n, actions, l.rows, NULL }; }

static void addPath(Lines& l, const PacketLogEntry& p) {
  uint8_t size = p.path_hash_size, stored = p.path_len;
  if (p.hops == 0) {
    if (heardFrom(p) == FROM_SENDER) ADD(l, "Path: direct");
    else ADD(l, p.payload_type == PAYLOAD_TYPE_ADVERT ? "Path: none" : "Path: none left");
    return;
  }
  if (pathIsSnr(p) || size == 0) {
    ADD(l, "Path: %u hops", (unsigned)p.hops);
    return;
  }
  if (stored > sizeof(p.path) / size) stored = sizeof(p.path) / size;

  static const uint8_t LINE_CHARS = 21;
  char line[24] = "Path:";
  uint8_t len = 5, hop_len = 1 + 2 * size;
  for (uint8_t i = 0; i < stored; i++) {
    if (len + hop_len > LINE_CHARS) {
      ADD(l, "%s", line);
      strcpy(line, "     ");
      len = 5;
    }
    line[len++] = ' ';
    for (uint8_t b = 0; b < size; b++, len += 2) snprintf(line + len, 3, "%02X", (unsigned)p.path[i * size + b]);
  }
  ADD(l, "%s", line);
  if (p.hops > stored) ADD(l, "      and %u more", (unsigned)(p.hops - stored));
}

static void buildPacket(Lines& l, const PacketLogEntry& p, uint32_t now_ms) {
  static const char* const ROUTES[] = { "Scoped flood", "Flood", "Direct", "Scoped direct" };   // by ROUTE_TYPE_*
  char v[12];
  ADD(l, "Type: %s", TYPES[p.payload_type & 0x0F].full);
  ADD(l, "Route: %s", ROUTES[p.route_type & 3]);
  ADD(l, "RSSI: %d dBm", p.rssi);
  formatDecimal(v, sizeof(v), p.snr_x4 / 4.0f);
  ADD(l, "SNR: %s dB", v);
  HeardFrom heard = heardFrom(p);
  if (heard == FROM_HOP) ADD(l, "Heard from: %02X", (unsigned)p.first_hop);
  else ADD(l, "Heard from: %s", heard == FROM_SENDER ? "sender" : "unknown");
  addPath(l, p);
  ADD(l, "Payload: %u bytes", (unsigned)p.payload_len);
  formatAge(v, sizeof(v), (now_ms - p.timestamp) / 1000);
  ADD(l, "Age: %s", v);
}

static const uint8_t SHEET_ACTIONS = 2;

// Always the same number of lines, so nothing moves while it is open
static void buildSheet(Lines& l, const RadioModel& m) {
  char v[16];
  ADD(l, "Radio settings");
  ADD(l, "Packet log");
  const PacketLogEntry* last = m.log.count > 0 ? m.log.at(m.log.ctx, 0) : NULL;
  if (last) {
    ADD(l, "Last RSSI: %d dBm", last->rssi);
    formatDecimal(v, sizeof(v), last->snr_x4 / 4.0f);
    ADD(l, "Last SNR: %s dB", v);
  } else {
    ADD(l, "Last RSSI: --");
    ADD(l, "Last SNR: --");
  }
  ADD(l, "Received: %lu", (unsigned long)m.received);
  ADD(l, "Errors: %lu", (unsigned long)m.receive_errors);
  ADD(l, "Sent: %lu", (unsigned long)m.sent);
  formatAirTime(v, sizeof(v), m.rx_air_s);
  ADD(l, "RX time: %s", v);
  formatAirTime(v, sizeof(v), m.tx_air_s);
  ADD(l, "TX time: %s", v);
}

// ---- Drawing ----

static void renderStatus(DisplayDriver& d, const RadioModel& m) {
  char left[16], right[12];
  int y = LIST_Y;
  drawHeader(d, "Radio status", NULL);

  // Five lines only fit closer together. The last one must do without descenders.
  snprintf(left, sizeof(left), "%.3f MHz", m.freq_mhz);
  snprintf(right, sizeof(right), "SF%u", (unsigned)m.sf);
  drawSplitText(d, TEXT_X, y, 126, left, right);
  y += CHAR_H;
  strcpy(left, "BW ");
  formatBandwidth(left + 3, sizeof(left) - 3, m.bw_khz);
  snprintf(right, sizeof(right), "CR 4/%u", (unsigned)m.cr);
  drawSplitText(d, TEXT_X, y, 126, left, right);
  y += CHAR_H;
  snprintf(right, sizeof(right), "%d dBm", m.tx_dbm);
  drawSplitText(d, TEXT_X, y, 126, "TX power", right);
  y += CHAR_H;
  if (m.noise_floor < 0) snprintf(right, sizeof(right), "%d dBm", m.noise_floor);
  else strcpy(right, "--");
  drawSplitText(d, TEXT_X, y, 126, "Noise floor", right);
  y += CHAR_H;
  d.drawTextCentered(SCREEN_W / 2, y, "Press for actions");
}

static void packetRow(void* ctx, uint8_t i, char* text, size_t text_n, char* right, size_t right_n) {
  const RadioModel& m = *(const RadioModel*)ctx;
  formatPacketRow(*m.log.at(m.log.ctx, i), m.now_ms, text, text_n, right, right_n);
}

void renderRadio(DisplayDriver& d, const RadioState& s, const RadioModel& m) {
  if (s.detail) {
    Lines l;
    buildPacket(l, s.packet, m.now_ms);
    renderCard(d, s.card, cardOf(l, "Packet", 0));
  } else if (s.page == RADIO_PACKETS) {
    drawListScreen(d, "Packet log", NULL, { m.log.count, packetRow, (void*)&m }, s.list, "No packets yet");
  } else if (s.sheet) {
    Lines l;
    buildSheet(l, m);
    renderCard(d, s.card, cardOf(l, "Radio status", SHEET_ACTIONS));
  } else {
    renderStatus(d, m);
  }
}

// ---- Keys ----

void radioOpen(RadioState& s, RadioPage page) {
  memset(&s, 0, sizeof(s));
  s.first = s.page = page;
}

static void rememberSelected(RadioState& s, const RadioModel& m) { s.serial = m.log.count > 0 ? m.log.newest - s.list.sel : 0; }

// Selects the packet that was marked last. False if the log has dropped it, or if none was: then
// the oldest is selected, or the newest if the selection was never moved.
static bool followSerial(RadioState& s, const RadioModel& m) {
  uint32_t pos = m.log.newest - s.serial;
  bool found = s.serial != 0 && pos < m.log.count;
  s.list.sel = found ? pos : s.pinned ? UINT8_MAX : 0;   // UINT8_MAX: cut to the last row
  listClamp(s.list, m.log.count, LIST_ROWS);
  return found;
}

bool radioSync(RadioState& s, const RadioModel& m) {
  bool same = true;
  if (s.pinned) {
    same = followSerial(s, m);
  } else {
    s.list.sel = 0;
    listClamp(s.list, m.log.count, LIST_ROWS);
  }
  rememberSelected(s, m);
  return same;
}

static RadioResult packetsKey(RadioState& s, const RadioModel& m, char key) {
  uint8_t k = (uint8_t)key;
  if (k == KEY_CANCEL) {
    if (s.page == s.first) return RADIO_EXIT;
    s.page = s.first;
    return RADIO_NONE;
  }
  if (m.log.count == 0) return RADIO_NONE;
  // From the packet that the user sees marked, also if newer ones have arrived since
  bool found = followSerial(s, m);
  if (k == KEY_UP && !s.pinned) {   // on the first row already
    radioSync(s, m);
  } else if (listKey(s.list, key, LIST_ROWS)) {
    s.pinned = s.list.sel > 0;
    rememberSelected(s, m);
  } else if (k == KEY_ENTER) {
    if (!found) {
      radioSync(s, m);
      return RADIO_CHANGED;
    }
    s.packet = *m.log.at(m.log.ctx, s.list.sel);
    s.detail = true;
    s.card = {};
  }
  return RADIO_NONE;
}

RadioResult radioKey(RadioState& s, const RadioModel& m, char key) {
  if (s.detail) {
    Lines l;
    buildPacket(l, s.packet, m.now_ms);
    if (cardKey(s.card, cardOf(l, "", 0), key) == CARD_EXIT) s.detail = false;
    return RADIO_NONE;
  }
  if (s.page == RADIO_PACKETS) return packetsKey(s, m, key);

  if (s.sheet) {
    Lines l;
    buildSheet(l, m);
    CardResult r = cardKey(s.card, cardOf(l, "", SHEET_ACTIONS), key);
    if (r != CARD_NONE) s.sheet = false;
    if (r != CARD_ACTION) return RADIO_NONE;
    if (s.card.sel == 0) return RADIO_SETTINGS;
    s.page = RADIO_PACKETS;
    s.list = {};
    s.pinned = false;
    s.serial = 0;
    return RADIO_NONE;
  }
  switch ((uint8_t)key) {
    case KEY_ENTER:
    case KEY_UP:
    case KEY_DOWN:
    case KEY_LEFT:
    case KEY_RIGHT:
      s.sheet = true;
      s.card = {};
      break;
    case KEY_CANCEL:
      return RADIO_EXIT;
  }
  return RADIO_NONE;
}
