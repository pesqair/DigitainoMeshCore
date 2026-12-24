#include "NodesUI.h"

#include <helpers/AdvertDataHelpers.h>
#include "target.h"
#include "UITask.h"

using namespace uikit;

static_assert(NODE_UNKNOWN == ADV_TYPE_NONE && NODE_PERSON == ADV_TYPE_CHAT && NODE_REPEATER == ADV_TYPE_REPEATER &&
              NODE_ROOM == ADV_TYPE_ROOM && NODE_SENSOR == ADV_TYPE_SENSOR, "NodeType must mirror ADV_TYPE_*");
static_assert(sizeof(AdvertPath::pubkey_prefix) >= NODE_KEY_LEN, "rows of Recently heard are found by key");

#if ENV_INCLUDE_GPS == 1
static const bool GPS_BUILT_IN = true;
#else
static const bool GPS_BUILT_IN = false;
#endif

static const int ALERT_MS = 800;
static const unsigned long SCAN_MS = 8000;
static const unsigned long REQUEST_EXTRA_MS = 2000;   // on top of the mesh's estimate

static const struct { const char *title, *waiting, *timeout; } REQUESTS[] = {   // by RequestKind
  { "Ping",      "Pinging...",    "Ping timeout" },
  { "Status",    "Waiting...",    "Status timeout" },
  { "Telemetry", "Waiting...",    "Telem timeout" },
  { "Location",  "Requesting...", "Location timeout" },
  { "Path",      "Searching...",  "No path found" },
};

static bool isPast(unsigned long t) { return (long)(millis() - t) > 0; }

// Hop count and bytes per hop of a contact's out_path_len, which is an encoded byte.
// -1 while no path is known.
static int decodeOutPathHops(uint8_t out_path_len, uint8_t& hash_size) {
  hash_size = 1;
  if (out_path_len == OUT_PATH_UNKNOWN) return -1;
  hash_size = (out_path_len >> 6) + 1;
  return out_path_len & 0x3F;
}

NodesScreen::NodesScreen(UITask* task) : _task(task), _display(NULL), _filter(NODES_ALL), _cache_next(0), _result_count(0),
    _scan_active(false), _scan_timeout(0), _scan_tag(0) {
  memset(_cache, 0, sizeof(_cache));
  memset(_results, 0, sizeof(_results));
  memset(&_req, 0, sizeof(_req));
  reset();
}

// ---- Views ----

// Keeps the filter, the cache and the scan results
void NodesScreen::reset() {
  _depth = 0;
  _stack[0] = V_CONTACTS;
  _from_messages = false;
  _signals = {};
  _sig_id = {};
  _sel = {};
  _row_count = 0;
  _heard_name[0] = 0;
  _heard_at = 0;
  _seconds = false;
  memset(_key, 0, sizeof(_key));
  _key_len = 0;
  _is_contact = false;
  _card = {};
  _shown_count = 0;
  _confirm = {};
  _confirming = false;
  _question[0] = 0;
  endRequest();
  memset(&_req, 0, sizeof(_req));
  if (_scan_active && _result_count == 0) _scan_tag = 0;   // cut short: not "No results"
  _scan_active = false;   // it would keep signal probes waiting
}

void NodesScreen::open(View list) {
  reset();
  _stack[0] = list;
}

void NodesScreen::openPathSearch(const ContactInfo& contact, uint32_t est_timeout) {
  open(V_CONTACT_CARD);
  _from_messages = true;
  memcpy(_key, contact.id.pub_key, PUB_KEY_SIZE);
  _key_len = PUB_KEY_SIZE;
  _is_contact = true;
  openRequest(REQ_PATH, contact, est_timeout);
}

void NodesScreen::push(View v) {
  if (_depth + 1 >= MAX_DEPTH) return;
  _stack[++_depth] = v;
  _confirming = false;
  if (v != V_REQUEST) _card = {};
  _shown_count = 0;
  _task->guardEnter();
}

void NodesScreen::pop() {
  _confirming = false;
  endRequest();
  _shown_count = 0;
  if (_depth == 0) {
    leave();
    return;
  }
  _depth--;
  _task->guardEnter();
}

// Back at the first view
void NodesScreen::leave() {
  bool to_messages = _from_messages;
  reset();
  if (to_messages) _task->backToMessages();
  else _task->closePage();
}

void NodesScreen::poll() {
  if (_scan_active && isPast(_scan_timeout)) {
    _scan_active = false;
    // "Scanning..." became "Scan again" under the cursor
    if (view() == V_NEARBY && _sel.list.sel == 0) _task->guardEnter();
    _task->refresh();
  }
  if (view() == V_REQUEST && _req.waiting && isPast(_req.timeout)) {
    _task->showAlert(REQUESTS[_req.kind].timeout, 1200);
    pop();
    _task->refresh();
  }
}

// ---- Signals ----

// Best first. order[]: the position in the signal table of each row
uint8_t NodesScreen::fillSignals(SignalRow* rows, uint8_t* order) const {
  uint8_t count = _task->sortSignals(order);
  for (uint8_t i = 0; i < count; i++) {
    const DigitainoUI::SignalEntry& e = _task->_signals[order[i]];
    SignalRow& r = rows[i];
    memset(&r, 0, sizeof(r));
    if (e.id_len == 0) {
      r.id.len = 1;
      r.id.bytes[0] = e.id;
    } else {
      r.id.len = e.id_len < SIGNAL_ID_MAX ? e.id_len : SIGNAL_ID_MAX;
      memcpy(r.id.bytes, e.id_hash, r.id.len);
    }
    r.watched = _task->isWatchedSignal(e);
    r.has_rx = e.has_rx;
    r.rx_snr_x4 = e.rx_snr_x4;
    r.tx = e.has_tx ? SIG_TX_KNOWN
         : e.tx_failed ? SIG_TX_FAILED
         : _task->_auto_ping_pending && _task->_auto_ping_current_id == e.id ? SIG_TX_PENDING : SIG_TX_UNKNOWN;
    r.tx_snr_x4 = e.tx_snr_x4;
    r.rx_count = e.rx_count;
    r.tx_count = e.tx_count;
    r.rtt_ms = e.last_rtt_ms;
    r.age_s = (millis() - e.last_heard) / 1000;
  }
  return count;
}

SignalsModel NodesScreen::signalsModel(const SignalRow* rows, uint8_t count) const {
  return { count, rows, (millis() / 300) % 2 != 0, _task->_probe_active };
}

// Where the repeater of the card is in the signal table right now, or -1. The table changes
// with every packet, so nothing but its ID may be kept.
int NodesScreen::cardSignal(SignalRow& row) {
  SignalRow rows[SIGNAL_MAX];
  uint8_t order[SIGNAL_MAX];
  int i = signalsFind(signalsModel(rows, fillSignals(rows, order)), _sig_id);
  if (i < 0) return -1;
  row = rows[i];
  if (row.id.len > _sig_id.len) _sig_id = row.id;
  return order[i];
}

// ---- Lists ----

int NodesScreen::bestContacts(uint16_t* out, int max, NodeFilter filter) {
  auto get = [](void*, int i, NodeRank& r) {
    ContactInfo ci;
    if (!the_mesh.getSavedContact(i, ci)) return false;
    r = { (NodeType)ci.type, ci.isFav(), ci.lastmod };
    return true;
  };
  return nodesBest(out, max, the_mesh.getNumContacts(), filter, get, NULL);
}

void NodesScreen::loadContacts() {
  ContactInfo ci;
  int n = bestContacts(_contacts.idx, MAX_LISTED, _filter);
  _row_count = 0;
  for (int i = 0; i < n; i++) {
    if (!the_mesh.getSavedContact(_contacts.idx[i], ci)) continue;
    _contacts.idx[_row_count] = _contacts.idx[i];
    memcpy(_contacts.key[_row_count++], ci.id.pub_key, NODE_KEY_LEN);
  }
}

void NodesScreen::loadRecent() {
  int n = the_mesh.getRecentlyHeard(_recent, ADVERT_PATH_TABLE_SIZE);
  _row_count = 0;
  for (int i = 0; i < n; i++) {
    if (_recent[i].name[0] == 0) continue;   // empty slot
    if (i != _row_count) _recent[_row_count] = _recent[i];
    _row_count++;
  }
}

const uint8_t* NodesScreen::keyAt(void* ctx, uint8_t row) {
  NodesScreen* s = (NodesScreen*)ctx;
  return s->view() == V_RECENT ? s->_recent[row].pubkey_prefix : s->_contacts.key[row];
}

// Of Contacts or Recently heard as they are now
NodeKeys NodesScreen::nodeKeys() {
  if (view() == V_RECENT) loadRecent();
  else loadContacts();
  return { _row_count, keyAt, this };
}

// Seconds since then, or NODE_AGE_UNKNOWN
uint32_t NodesScreen::ageOf(uint32_t timestamp) const {
  uint32_t now = the_mesh.getRTCClock()->getCurrentTime();
  if (now <= CLOCK_SET_AFTER || timestamp == 0) return NODE_AGE_UNKNOWN;
  return now > timestamp ? now - timestamp : 0;
}

// The same for a node in Recently heard. Those times are not saved, so one from before the
// clock was set can only be wrong.
uint32_t NodesScreen::heardAge(uint32_t timestamp) const {
  return timestamp > CLOCK_SET_AFTER ? ageOf(timestamp) : NODE_AGE_UNKNOWN;
}

void NodesScreen::translate(char* dest, const char* src, size_t n) {
  if (_display) _display->translateUTF8ToBlocks(dest, src, n);
  else StrHelper::strncpy(dest, src, n);
}

void NodesScreen::rowCallback(void* ctx, uint8_t i, char* text, size_t text_n, char* right, size_t right_n) {
  ((NodesScreen*)ctx)->row(i, text, text_n, right, right_n);
}

void NodesScreen::row(uint8_t i, char* text, size_t text_n, char* right, size_t right_n) {
  uint32_t age;
  if (i >= _row_count) return;
  if (view() == V_RECENT) {
    age = heardAge(_recent[i].recv_timestamp);
    translate(text, _recent[i].name, text_n);
    formatNodeAge(right, right_n, age);
  } else {
    ContactInfo ci;
    if (!the_mesh.getSavedContact(_contacts.idx[i], ci)) return;
    char name[sizeof(ci.name)];
    uint8_t hash_size;
    translate(name, ci.name, sizeof(name));
    age = ageOf(ci.lastmod);
    NodeRow r = { (NodeType)ci.type, ci.id.pub_key[0], ci.isFav(), name,
                  (int8_t)decodeOutPathHops(ci.out_path_len, hash_size), age };
    formatNodeRow(r, text, text_n, right, right_n);
  }
  if (age < 60) _seconds = true;
}

// ---- Nearby scan ----

void NodesScreen::startScan() {
  if (_task->_probe_active) {   // the mesh only knows one discovery at a time
    _task->showAlert("Busy, try again", 1200);
    return;
  }
  _scan_tag = random(1, 0x7FFFFFFF);
  the_mesh.startDiscoveryScan(_scan_tag);
  _scan_active = true;
  _scan_timeout = millis() + SCAN_MS;
  _result_count = 0;
}

void NodesScreen::onDiscovered(uint8_t type, int8_t rx_snr_x4, int8_t tx_snr_x4, int16_t rssi, uint8_t hops, const uint8_t* pub_key, uint8_t key_len) {
  if (!_scan_active || key_len < NODE_KEY_LEN || _result_count >= MAX_SCAN_RESULTS) return;
  if (findResult(pub_key) >= 0) return;

  ScanResult& r = _results[_result_count++];
  memset(&r, 0, sizeof(r));
  r.key_len = key_len < PUB_KEY_SIZE ? key_len : PUB_KEY_SIZE;
  memcpy(r.key, pub_key, r.key_len);
  r.type = (NodeType)type;
  r.rx_snr_x4 = rx_snr_x4;
  r.tx_snr_x4 = tx_snr_x4;
  r.rssi = rssi;
  r.hops = hops;
  if (view() == V_NEARBY) _task->refresh();
}

int NodesScreen::findResult(const uint8_t* key) const {
  for (uint8_t i = 0; i < _result_count; i++) {
    if (memcmp(_results[i].key, key, NODE_KEY_LEN) == 0) return i;
  }
  return -1;
}

// Contacts can be added and removed at any time, so names are looked up for each drawing
void NodesScreen::nameResults() {
  for (uint8_t i = 0; i < _result_count; i++) _results[i].name[0] = 0;
  if (_result_count == 0) return;
  ContactInfo ci;
  int n = the_mesh.getNumContacts();
  for (int c = 0; c < n; c++) {
    if (!the_mesh.getSavedContact(c, ci)) continue;
    int i = findResult(ci.id.pub_key);
    if (i >= 0 && memcmp(_results[i].key, ci.id.pub_key, _results[i].key_len) == 0) {
      translate(_results[i].name, ci.name, sizeof(_results[i].name));
    }
  }
}

// rows: room for MAX_SCAN_RESULTS, used by the returned model
NearbyModel NodesScreen::nearbyModel(NearbyRow* rows) const {
  for (uint8_t i = 0; i < _result_count; i++) {
    memcpy(rows[i].key, _results[i].key, NODE_KEY_LEN);
    rows[i].name = _results[i].name;
    rows[i].snr_x4 = _results[i].rx_snr_x4;
  }
  return { _scan_active ? SCAN_RUNNING : _scan_tag != 0 ? SCAN_DONE : SCAN_NEVER, _result_count, rows };
}

// ---- What contacts told us ----

NodesScreen::ContactCache* NodesScreen::findCache(const uint8_t* pub_key) {
  for (ContactCache& c : _cache) {
    if (c.valid && memcmp(c.pub_key_prefix, pub_key, sizeof(c.pub_key_prefix)) == 0) return &c;
  }
  return NULL;
}

NodesScreen::ContactCache* NodesScreen::findOrCreateCache(const uint8_t* pub_key) {
  ContactCache* c = findCache(pub_key);
  if (c) return c;
  c = &_cache[_cache_next];   // unused ones first, then the oldest
  _cache_next = (_cache_next + 1) % MAX_CACHED;
  memset(c, 0, sizeof(*c));
  memcpy(c->pub_key_prefix, pub_key, sizeof(c->pub_key_prefix));
  c->valid = true;
  return c;
}

// cc may be NULL. The result points into it.
NodeInfo NodesScreen::cachedInfo(const ContactCache* cc) {
  NodeInfo i = {};
  if (!cc) return i;
  i.has_path = cc->has_path_info;
  i.hops = cc->path_hops;
  i.hash_size = cc->path_hash_size;
  i.path = cc->path;
  i.rssi = cc->rssi;
  i.snr_x4 = cc->snr_x4;
  i.has_telemetry = cc->has_telem;
  i.voltage = cc->voltage;
  i.temperature = cc->temperature;
  i.has_status = cc->has_status;
  i.uptime_s = cc->uptime_secs;
  i.batt_mv = cc->batt_mv;
  return i;
}

// Where a contact is. What it answered when asked comes before what it advertises.
bool NodesScreen::positionOf(const ContactInfo& ci, float& lat, float& lon) {
  const ContactCache* cc = findCache(ci.id.pub_key);
  if (cc && cc->has_gps) {
    lat = cc->gps_lat;
    lon = cc->gps_lon;
    return true;
  }
  lat = ci.gps_lat / 1000000.0f;
  lon = ci.gps_lon / 1000000.0f;
  return ci.gps_lat != 0 || ci.gps_lon != 0;
}

// ---- Requests ----

void NodesScreen::send(RequestKind kind, ContactInfo& ci) {
  uint32_t est_timeout = 0;
  int result = MSG_SEND_FAILED;
  switch (kind) {
    case REQ_PING:      result = the_mesh.sendPing(ci, est_timeout); break;
    case REQ_STATUS:    result = the_mesh.sendStatusReq(ci, est_timeout); break;
    case REQ_TELEMETRY:
    case REQ_LOCATION:  result = the_mesh.sendTelemetryReq(ci, est_timeout); break;
    case REQ_PATH:      result = the_mesh.sendPathFind(ci, est_timeout); break;
  }
  if (result == MSG_SEND_FAILED) {
    _task->showAlert("Send failed", ALERT_MS);
    return;
  }
  if (kind == REQ_PING) _task->postponeAutoPing();
  openRequest(kind, ci, est_timeout);
}

void NodesScreen::openRequest(RequestKind kind, const ContactInfo& ci, uint32_t est_timeout) {
  memset(&_req, 0, sizeof(_req));
  _req.kind = kind;
  _req.waiting = true;
  _req.timeout = millis() + est_timeout + REQUEST_EXTRA_MS;
  memcpy(_req.key, ci.id.pub_key, PUB_KEY_SIZE);
  StrHelper::strncpy(_req.name, ci.name, sizeof(_req.name));
  push(V_REQUEST);
}

bool NodesScreen::isWaitingFor(RequestKind kind, const uint8_t* pub_key) const {
  return view() == V_REQUEST && _req.waiting && _req.kind == kind && memcmp(_req.key, pub_key, PUB_KEY_SIZE) == 0;
}

// Nobody waits any more: an answer that comes later has nothing to complete
void NodesScreen::endRequest() {
  if (_req.waiting) the_mesh.endUIRequest();
  _req.waiting = false;
}

// The answer is in _req.lines
void NodesScreen::finish() {
  _req.waiting = false;
  _task->guardEnter();   // the page changes: Enter may do something now
  _task->refresh();
}

void NodesScreen::onPath(const ContactInfo& contact, int16_t rssi, int8_t snr_x4) {
  ContactCache* cc = findOrCreateCache(contact.id.pub_key);
  uint8_t hash_size;
  int hops = decodeOutPathHops(contact.out_path_len, hash_size);
  if (hops < 0) hops = 0;
  if (hops * hash_size > MAX_PATH_SIZE) hops = MAX_PATH_SIZE / hash_size;
  cc->has_path_info = true;
  cc->path_hops = hops;
  cc->path_hash_size = hash_size;
  memcpy(cc->path, contact.out_path, hops * hash_size);
  cc->rssi = rssi;
  cc->snr_x4 = snr_x4;

  if (!isWaitingFor(REQ_PATH, contact.id.pub_key)) return;
  NodeInfo info = cachedInfo(cc);
  info.has_telemetry = info.has_status = false;
  _req.count = nodeInfo(info, _req.lines, REQUEST_LINES);
  finish();
}

void NodesScreen::onTelemetry(const ContactInfo& contact, float voltage, float temperature, float lat, float lon) {
  bool has_position = lat != 0 || lon != 0;
  ContactCache* cc = findOrCreateCache(contact.id.pub_key);
  cc->has_telem = true;
  cc->voltage = voltage;
  cc->temperature = temperature;
  if (has_position) {
    cc->has_gps = true;
    cc->gps_lat = lat;
    cc->gps_lon = lon;
  }

  if (isWaitingFor(REQ_TELEMETRY, contact.id.pub_key)) {
    NodeInfo info = cachedInfo(cc);
    info.has_path = info.has_status = false;
    _req.count = nodeInfo(info, _req.lines, REQUEST_LINES);
    finish();
  } else if (isWaitingFor(REQ_LOCATION, contact.id.pub_key)) {
    if (has_position) snprintf(_req.lines[0], sizeof(NodeLine), "%.5f,%.5f", lat, lon);
    else snprintf(_req.lines[0], sizeof(NodeLine), "No GPS fix");
    _req.count = 1;
    _req.has_position = has_position;
    _req.lat = lat;
    _req.lon = lon;
    finish();
  }
}

void NodesScreen::onStatus(const ContactInfo& contact, uint32_t uptime_secs, uint16_t batt_mv) {
  ContactCache* cc = findOrCreateCache(contact.id.pub_key);
  cc->has_status = true;
  cc->uptime_secs = uptime_secs;
  cc->batt_mv = batt_mv;

  if (!isWaitingFor(REQ_STATUS, contact.id.pub_key)) return;
  NodeInfo info = cachedInfo(cc);
  info.has_path = info.has_telemetry = false;
  _req.count = nodeInfo(info, _req.lines, REQUEST_LINES);
  finish();
}

// The answer does not say who sent it, but the mesh only passes on the one to the last ping
const uint8_t* NodesScreen::onPing(uint32_t latency_ms, float snr_there, float snr_back) {
  if (!isPinging()) return NULL;
  _req.count = pingInfo(latency_ms, snr_there, snr_back, _req.lines, REQUEST_LINES);
  finish();
  return _req.key;
}

RequestModel NodesScreen::requestModel(char* title, size_t n) const {
  snprintf(title, n, "%s: %s", REQUESTS[_req.kind].title, _req.name);
  RequestModel m = {};
  m.title = title;
  if (_req.waiting) m.waiting = REQUESTS[_req.kind].waiting;
  m.count = _req.count;
  for (uint8_t i = 0; i < _req.count && i < REQUEST_LINES; i++) m.lines[i] = _req.lines[i];
  if (GPS_BUILT_IN && _req.has_position) m.primary = "Press to navigate";
  return m;
}

// ---- Cards ----

// What the card says at this moment, or false if its node is gone. `ci` is filled if the
// node is a contact (_is_contact).
bool NodesScreen::buildCard(Card& c, ContactInfo& ci) {
  char name[sizeof(ci.name)] = "";
  uint8_t actions = 0, lines = 0;

  if (view() == V_SIGNAL_CARD) {
    SignalRow r;
    if (cardSignal(r) < 0) return false;
    // A short ID can be more than one contact: no name is better than a wrong one
    if (the_mesh.lookupUniqueContact(r.id.bytes, r.id.len, ci) == 1) translate(name, ci.name, sizeof(name));
    formatCardTitle(c.title, sizeof(c.title), r.id.bytes, r.id.len, name);
    actions = signalActions(r.watched, c.actions);
    lines = signalInfo(r, c.lines, NODE_LINES_MAX);
  } else {
    bool found = the_mesh.lookupUniqueContact(_key, _key_len, ci) == 1;
    if (_is_contact && !found) return false;
    if (found && !_is_contact) {   // it was added while the card is open
      _is_contact = true;
      memcpy(_key, ci.id.pub_key, PUB_KEY_SIZE);
      _key_len = PUB_KEY_SIZE;
    }
    float lat, lon;
    bool has_position = found && positionOf(ci, lat, lon);
    NodeInfo info = cachedInfo(found ? findCache(ci.id.pub_key) : NULL);
    translate(name, found ? ci.name : _heard_name, sizeof(name));
    formatCardTitle(c.title, sizeof(c.title), _key, 1, name);

    if (view() == V_NEARBY_CARD) {
      int i = findResult(_key);
      if (i < 0) return false;
      const ScanResult& r = _results[i];
      actions = nearbyActions(r.type, found, GPS_BUILT_IN, has_position, c.actions);
      lines = nearbyInfo(r.type, r.rx_snr_x4, r.tx_snr_x4, r.rssi, r.hops, c.lines, NODE_LINES_MAX);
    } else if (!found) {   // from Recently heard
      char age[4];
      formatNodeAge(age, sizeof(age), heardAge(_heard_at));
      snprintf(c.lines[lines++], sizeof(NodeLine), strcmp(age, "--") == 0 ? "Heard: %s" : "Heard: %s ago", age);
      snprintf(c.lines[lines++], sizeof(NodeLine), "Not in contacts");
    } else {
      actions = contactActions((NodeType)ci.type, GPS_BUILT_IN, has_position, c.actions);
      info.heard_s = ageOf(ci.lastmod);
      info.has_heard = ci.lastmod == 0 || info.heard_s != NODE_AGE_UNKNOWN;   // not "never" when only the clock is missing
    }
    lines += nodeInfo(info, &c.lines[lines], NODE_LINES_MAX - lines);
  }

  for (uint8_t i = 0; i < actions; i++) c.rows[i] = nodeActionLabel(c.actions[i]);
  for (uint8_t i = 0; i < lines; i++) c.rows[actions + i] = c.lines[i];
  c.model = { c.title, (uint8_t)(actions + lines), actions, c.rows, NULL };
  return true;
}

// Builds the card, or closes it if its node is gone. True if it was closed.
bool NodesScreen::closeIfGone(Card& c, ContactInfo& ci) {
  if (buildCard(c, ci)) return false;
  _task->showAlert(view() == V_SIGNAL_CARD ? "No longer heard" : "Contact removed", 1200);
  pop();
  return true;
}

void NodesScreen::openContact(const ContactInfo& contact) {
  memcpy(_key, contact.id.pub_key, PUB_KEY_SIZE);
  _key_len = PUB_KEY_SIZE;
  _is_contact = true;
  push(V_CONTACT_CARD);
}

// A node in Recently heard that is not (known to be) a contact
void NodesScreen::openHeard(const AdvertPath& heard) {
  memset(_key, 0, sizeof(_key));
  _key_len = sizeof(heard.pubkey_prefix);
  memcpy(_key, heard.pubkey_prefix, _key_len);
  _is_contact = false;
  StrHelper::strncpy(_heard_name, heard.name, sizeof(_heard_name));
  _heard_at = heard.recv_timestamp;
  push(V_CONTACT_CARD);
}

void NodesScreen::openResult(const ScanResult& r) {
  memcpy(_key, r.key, PUB_KEY_SIZE);
  _key_len = r.key_len;
  _is_contact = false;   // buildCard() finds out
  _heard_name[0] = 0;
  push(V_NEARBY_CARD);
}

// ---- Drawing ----

int NodesScreen::render(DisplayDriver& display) {
  _display = &display;
  bool signals = view() == V_SIGNALS || view() == V_SIGNAL_CARD;
  bool fast = false;

  if (view() == V_SIGNAL_CARD || view() == V_CONTACT_CARD || view() == V_NEARBY_CARD) {
    Card c;
    ContactInfo ci;
    if (!closeIfGone(c, ci)) {
      fast = _task->drawStatusBar(display, signals ? STATUS_NOISE_FLOOR : 0);
      // Other actions than a moment ago: Enter was not meant for them
      bool same = _shown_count == c.model.actions && memcmp(_shown, c.actions, _shown_count * sizeof(_shown[0])) == 0;
      if (!same) _task->guardEnter();
      _shown_count = c.model.actions;
      memcpy(_shown, c.actions, _shown_count * sizeof(_shown[0]));
      renderCard(display, _card, c.model);
      if (_confirming) drawConfirm(display, _confirm);
      return signals && _task->_auto_ping_pending ? 300 : 1000;
    }
    // Closed: draw the list. If the card was the first view, another screen is drawn after this.
  }

  fast |= _task->drawStatusBar(display, signals ? STATUS_NOISE_FLOOR : 0);
  switch (view()) {
    case V_SIGNALS: {
      SignalRow rows[SIGNAL_MAX];
      uint8_t order[SIGNAL_MAX];
      SignalsModel m = signalsModel(rows, fillSignals(rows, order));
      if (!signalsSync(_signals, m)) _task->guardEnter();
      renderSignals(display, _signals, m);
      return _task->_auto_ping_pending ? 300 : 1000;
    }
    case V_CONTACTS:
    case V_RECENT: {
      if (!nodeSync(_sel, nodeKeys())) _task->guardEnter();
      _seconds = false;
      ListSource src = { _row_count, rowCallback, this };
      if (view() == V_CONTACTS) renderContacts(display, _sel, _filter, src);
      else drawListScreen(display, "Recently heard", NULL, src, _sel.list, "Nothing heard yet");
      fast |= _seconds;
      break;
    }
    case V_NEARBY: {
      NearbyRow rows[MAX_SCAN_RESULTS];
      nameResults();
      NearbyModel m = nearbyModel(rows);
      if (!nearbySync(_sel, m)) _task->guardEnter();
      renderNearby(display, _sel, m);
      break;
    }
    default: {   // V_REQUEST
      char title[48], buf[48];
      RequestModel m = requestModel(title, sizeof(title));
      translate(buf, title, sizeof(buf));
      m.title = buf;
      renderRequest(display, m);
      break;
    }
  }
  return fast ? 1000 : 5000;
}

// ---- Keys ----

bool NodesScreen::handleInput(char c) {
  switch (view()) {
    case V_SIGNALS: {
      SignalRow rows[SIGNAL_MAX];
      uint8_t order[SIGNAL_MAX];
      SignalsModel m = signalsModel(rows, fillSignals(rows, order));
      SignalsResult r = signalsKey(_signals, m, c);
      if (r == SIGNALS_OPEN) {
        _sig_id = rows[_signals.list.sel].id;
        push(V_SIGNAL_CARD);
      } else if (r == SIGNALS_PROBE) {
        _task->startSignalProbe(true);
      } else if (r == SIGNALS_EXIT) {
        pop();
      }
      break;
    }
    case V_CONTACTS:
    case V_RECENT: {
      NodeKeys keys = nodeKeys();
      NodeResult r = view() == V_CONTACTS ? contactsKey(_sel, _filter, keys, c) : nodeListKey(_sel, keys, c);
      if (r == NODES_EXIT) {
        pop();
      } else if (r == NODES_FILTER) {
        nodeSync(_sel, nodeKeys());
        _task->guardEnter();
      } else if (r == NODES_OPEN) {
        ContactInfo ci;
        uint8_t i = _sel.list.sel;
        bool found = view() == V_CONTACTS
            ? the_mesh.getSavedContact(_contacts.idx[i], ci)
            : the_mesh.lookupUniqueContact(_recent[i].pubkey_prefix, sizeof(_recent[i].pubkey_prefix), ci) == 1;
        if (found) openContact(ci);
        else if (view() == V_RECENT) openHeard(_recent[i]);
      }
      break;
    }
    case V_NEARBY: {
      NearbyRow rows[MAX_SCAN_RESULTS];
      NodeResult r = nearbyKey(_sel, nearbyModel(rows), c);
      if (r == NODES_EXIT) pop();
      else if (r == NODES_SCAN) startScan();
      else if (r == NODES_OPEN) openResult(_results[_sel.list.sel - 1]);
      break;
    }
    case V_REQUEST: {
      char title[48];
      RequestResult r = requestKey(requestModel(title, sizeof(title)), c);
      if (r == REQUEST_EXIT) pop();
#if ENV_INCLUDE_GPS == 1
      else if (r == REQUEST_PRIMARY) _task->navigateTo(_req.lat, _req.lon, _req.name);
#endif
      break;
    }
    default:
      cardInput(c);
      break;
  }
  return true;
}

void NodesScreen::cardInput(char key) {
  Card c;
  ContactInfo ci;
  if (closeIfGone(c, ci)) return;   // the key was meant for the card
  if (_confirming) {
    ConfirmResult r = confirmKey(_confirm, key);
    if (r == CONFIRM_NONE) return;
    _confirming = false;
    _task->guardEnter();
    if (r == CONFIRM_YES) deleteSignal();
    return;
  }
  CardResult r = cardKey(_card, c.model, key);
  if (r == CARD_EXIT) {
    pop();
  } else if (r == CARD_ACTION) {
    // Only what is on screen: the actions may have changed since they were drawn
    if (_card.sel >= _shown_count || _shown[_card.sel] != c.actions[_card.sel]) return;
    if (view() == V_SIGNAL_CARD) signalAction(c.actions[_card.sel]);
    else if (_is_contact) contactAction(c.actions[_card.sel], ci);
  }
}

// The card stays open if the action was refused
void NodesScreen::signalAction(NodeAction a) {
  SignalRow row;
  int i = cardSignal(row);
  if (i < 0) return;
  switch (a) {
    case NODE_ACT_PING:
      if (!pingSignal(i)) return;
      break;
    case NODE_ACT_WATCH:
    case NODE_ACT_UNWATCH: {
      bool on = a == NODE_ACT_WATCH;
      if (!_task->setWatchedSignal(_task->_signals[i], on)) {
        // Watching needs a confirmed multi-byte identity first (ambiguous 1-byte id)
        _task->showAlert(on ? "Ping it first" : "Unwatch failed", 1000);
        return;
      }
      _task->showAlert(on ? "Watching" : "Watch off", ALERT_MS);
      break;
    }
    case NODE_ACT_PROBE_ALL:
      if (!_task->startSignalProbe(true)) return;
      break;
    case NODE_ACT_DELETE:
      snprintf(_question, sizeof(_question), row.watched ? "Delete+unwatch %02X?" : "Delete %02X?", _sig_id.bytes[0]);
      _confirm.question = _question;
      _confirm.yes_selected = false;
      _confirming = true;
      _task->guardEnter();
      return;
    default:
      return;
  }
  pop();   // the result shows in the list
}

bool NodesScreen::pingSignal(int i) {
  // Only the user's own exchanges are in the way: a probe, or a ping asked for here that is
  // still queued or in flight. Automatic pings give way: the queue is replaced below, and one
  // in flight is given up (the mesh keeps one ping tag, so its late answer is dropped).
  bool own_ping = _task->_manual_ping_id != 0 && (_task->_auto_ping_queue_count != 0 || _task->_auto_ping_pending);
  if (_task->_probe_active || own_ping || isPinging()) {
    _task->showAlert("Ping busy", ALERT_MS);
    return false;
  }
  _task->_auto_ping_pending = false;
  DigitainoUI::SignalEntry& e = _task->_signals[i];
  e.tx_failed = false;
  e.fail_count = 0;
  e.has_tx = false;
  _task->_auto_ping_queue[0] = e.id;
  _task->_manual_ping_id = e.id;
  _task->_auto_ping_queue_count = 1;
  _task->_auto_ping_next = 0;
  _task->_auto_ping_next_time = millis() + 500;
  _task->showAlert("Ping queued", ALERT_MS);
  return true;
}

void NodesScreen::deleteSignal() {
  SignalRow row;
  int i = cardSignal(row);
  if (i >= 0) {
    if (row.watched) _task->setWatchedSignal(_task->_signals[i], false);   // or it would be reported as silent
    _task->removeSignal(i);
  }
  pop();
}

void NodesScreen::contactAction(NodeAction a, ContactInfo& ci) {
  switch (a) {
    case NODE_ACT_MESSAGE:       _task->replyTo(ci); break;
    case NODE_ACT_SEND_LOCATION: _task->askLocation(ci); break;
    case NODE_ACT_PING:          send(REQ_PING, ci); break;
    case NODE_ACT_FIND_PATH:     send(REQ_PATH, ci); break;
    case NODE_ACT_TELEMETRY:     send(REQ_TELEMETRY, ci); break;
    case NODE_ACT_STATUS:        send(REQ_STATUS, ci); break;
    case NODE_ACT_ASK_LOCATION:  send(REQ_LOCATION, ci); break;
#if ENV_INCLUDE_GPS == 1
    case NODE_ACT_NAVIGATE: {
      float lat, lon;
      if (positionOf(ci, lat, lon)) _task->navigateTo(lat, lon, ci.name);
      break;
    }
#endif
    default: break;
  }
}
