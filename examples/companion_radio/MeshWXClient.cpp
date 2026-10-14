#if MESHWX_WEATHER

#include "MeshWXClient.h"
#include "MyMesh.h"
#include <math.h>

using namespace meshwx;

#define WX_CHANNEL_NAME   "#meshwx"
#define WX_CACHE_FILE     "/wx_cache"
#define WX_CACHE_MAGIC    0x3158574D   // "MWX1"

static const unsigned long REQ_SPACING_MS = 5000;   // spec 13: at most one request per 5 s
static const unsigned long REQ_RESEND_MS = 10000;   // resend a datagram once after 10 s
static const unsigned long REQ_GIVE_UP_MS = 15000;  // then wait up to 15 s more
static const unsigned long RECENT_MS = 5UL * 60 * 1000;   // don't re-ask for what arrived in 5 min
static const float OBS_MAX_KM = 80.0f;
static const float FC_MAX_KM = 80.0f;      // the bot's own reach for >f lat,lon
static const uint32_t OBS_STALE_MIN = 120;  // spec 10.3
static const uint32_t FC_STALE_MIN = 12 * 60;

void MeshWXClient::begin(NodePrefs* prefs) {
  _prefs = prefs;
  mesh::Utils::sha256(_key, sizeof(_key), (const uint8_t*)WX_CHANNEL_NAME, strlen(WX_CHANNEL_NAME));
  memset(&_obs, 0, sizeof(_obs));
  memset(&_fc, 0, sizeof(_fc));
  memset(_warn, 0, sizeof(_warn));
  memset(_seen, 0, sizeof(_seen));
  memset(_bots, 0, sizeof(_bots));
  load();
  updateLocation(true);
}

void MeshWXClient::loop() {
  unsigned long now = millis();
  if ((long)(now - _next_loc_check) >= 0) {
    _next_loc_check = now + 5000;
    updateLocation(false);
  }
  if ((long)(now - _next_sweep) >= 0) {
    _next_sweep = now + 30000;
    sweepExpired();
  }
  if ((long)(now - _next_name_lookup) >= 0) {
    _next_name_lookup = now + 30000;
    lookupBotNames();
  }
  runRequests(now);
  if (_dirty && (long)(now - _next_save) >= 0) {
    _dirty = false;
    _next_save = now + 60000;   // spare the flash: at most one write a minute
    save();
  }
}

// ---------------------------------------------------------------- channel, clock

bool MeshWXClient::isWxChannel(const mesh::GroupChannel& ch) const {
  if (memcmp(ch.secret, _key, sizeof(_key)) != 0) return false;
  for (size_t i = sizeof(_key); i < sizeof(ch.secret); i++) {
    if (ch.secret[i] != 0) return false;
  }
  return true;
}

bool MeshWXClient::hasChannel() {
  mesh::GroupChannel gc;
  memset(&gc, 0, sizeof(gc));
  memcpy(gc.secret, _key, sizeof(_key));
  return the_mesh.findChannelIdx(gc) >= 0;
}

bool MeshWXClient::addChannel() {
  return the_mesh.findHashtagChannel(WX_CHANNEL_NAME, true) >= 0;
}

bool MeshWXClient::timeValid() const {
  // The boards without an RTC chip boot at 2024-05-15 until GPS or the phone sets
  // the clock, so only a date after this code was written counts as set.
  return the_mesh.getRTCClock()->getCurrentTime() > 1767225600;   // 2026-01-01
}

uint32_t MeshWXClient::nowMin() const {
  return the_mesh.getRTCClock()->getCurrentTime() / 60;
}

// ---------------------------------------------------------------- position

bool MeshWXClient::locationFromGps() const {
#if ENV_INCLUDE_GPS == 1
  LocationProvider* loc = sensors.getLocationProvider();
  return loc != NULL && loc->isValid();
#else
  return false;
#endif
}

bool MeshWXClient::fixedStation() const {
  return _prefs->wx_loc_mode == 1 && _prefs->wx_station < STATION_COUNT;
}

void MeshWXClient::setFixedStation(bool on) {
  _prefs->wx_loc_mode = on ? 1 : 0;
  the_mesh.savePrefs();
  _loc_valid = false;
  updateLocation(true);
  if (!_loc_valid) {   // GPS mode with no position yet: forget the station's area
    _near_station = -1;
    _zone_n = _county_n = 0;
    reevaluateWarnings();
  }
  dropFarData();
}

void MeshWXClient::pickStation(uint16_t idx) {
  if (idx >= STATION_COUNT) return;
  _prefs->wx_station = idx;
  setFixedStation(true);
}

// After the location jumps, what was shown for the old one no longer applies.
void MeshWXClient::dropFarData() {
  float okm = obsDistanceKm(), fkm = forecastDistanceKm();
  if (_obs.valid && okm > 40.0f) { _obs.valid = false; _obs_rx_ms = 0; }
  if (_fc.valid && fkm > FC_MAX_KM) { _fc.valid = false; _fc_rx_ms = 0; }
  changed();
}

void MeshWXClient::updateLocation(bool force) {
  float la, lo;
  if (fixedStation()) {
    stationPos(_prefs->wx_station, la, lo);
  } else {
    // sensors.node_lat follows the GPS fix, and starts from the saved position at boot
    la = (float)sensors.node_lat;
    lo = (float)sensors.node_lon;
    if (la == 0 && lo == 0) return;
  }
  if (!force && _loc_valid && distanceKm(_loc_lat, _loc_lon, la, lo) < 1.0f) return;

  _loc_valid = true;
  _loc_lat = la;
  _loc_lon = lo;
  _near_station = fixedStation() ? _prefs->wx_station : nearestStation(la, lo);
  _zone_n = nearbyUgcs(la, lo, false, _zones);
  _county_n = nearbyUgcs(la, lo, true, _counties);
  reevaluateWarnings();
  _revision++;
}

float MeshWXClient::obsDistanceKm() const {
  float slat, slon;
  if (!_obs.valid || !_loc_valid || !stationPos(_obs.st.station, slat, slon)) return -1;
  return distanceKm(_loc_lat, _loc_lon, slat, slon);
}

float MeshWXClient::forecastDistanceKm() const {
  if (!_fc.valid || !_fc.has_loc || !_loc_valid) return -1;
  return distanceKm(_loc_lat, _loc_lon, _fc.lat, _fc.lon);
}

// ---------------------------------------------------------------- receive

void MeshWXClient::onChannelData(const mesh::GroupChannel& ch, uint16_t data_type, const uint8_t* d, size_t len) {
  if (data_type != DATA_TYPE || len > (size_t)MAX_DATA || !isWxChannel(ch)) return;
  Header h;
  if (!decodeHeader(d, len, h)) return;
  if (h.type == TYPE_REQUEST) return;   // someone else's question; its answer is what we want
  if (seenBefore(h.bot, h.seq)) return; // a resend that slipped past the packet-hash table
  noteBot(h.bot);

  switch (h.type) {
    case TYPE_OBS:           handleObs(h, d, len); break;
    case TYPE_FORECAST:      handleForecast(h, d, len); break;
    case TYPE_WARNING:       handleWarning(h, d, len); break;
    case TYPE_CANCEL:        handleCancel(d, len); break;
    case TYPE_DIGEST:        handleDigest(h, d, len); break;
    case TYPE_NOT_AVAILABLE: handleNotAvailable(h, d, len); break;
    default: break;   // text, coverage, radar...: not shown on this device
  }
}

bool MeshWXClient::seenBefore(uint16_t bot, uint8_t seq) {
  unsigned long now = millis();
  for (auto& s : _seen) {
    if (s.ms != 0 && s.bot == bot && s.seq == seq && now - s.ms < 5UL * 60 * 1000) return true;
  }
  _seen[_seen_next] = { bot, seq, now ? now : 1 };
  _seen_next = (_seen_next + 1) % (sizeof(_seen) / sizeof(_seen[0]));
  return false;
}

void MeshWXClient::noteBot(uint16_t id) {
  for (int i = 0; i < _bot_n; i++) {
    if (_bots[i].id == id) { _bots[i].heard_ms = millis(); return; }
  }
  int slot = _bot_n;
  if (_bot_n < (int)(sizeof(_bots) / sizeof(_bots[0]))) {
    _bot_n++;
  } else {   // replace the one heard longest ago
    slot = 0;
    for (int i = 1; i < _bot_n; i++) if (_bots[i].heard_ms < _bots[slot].heard_ms) slot = i;
  }
  _bots[slot].id = id;
  _bots[slot].heard_ms = millis();
  _bots[slot].name[0] = 0;
  _next_name_lookup = millis();   // look its name up soon
  _revision++;
}

// A bot's ID is the first two bytes of its public key, so its name comes from the
// contact (or recently heard advert) whose key starts that way and is named WX-...
void MeshWXClient::lookupBotNames() {
  bool missing = false;
  for (int i = 0; i < _bot_n; i++) if (_bots[i].name[0] == 0) missing = true;
  if (!missing) return;

  ContactsIterator it = the_mesh.startContactsIterator();
  ContactInfo c;
  while (it.hasNext(&the_mesh, c)) {
    if (strncmp(c.name, "WX-", 3) != 0) continue;
    uint16_t id = c.id.pub_key[0] | (c.id.pub_key[1] << 8);
    for (int i = 0; i < _bot_n; i++) {
      if (_bots[i].id == id && _bots[i].name[0] == 0) {
        StrHelper::strncpy(_bots[i].name, c.name, sizeof(_bots[i].name));
        _revision++;
      }
    }
  }
  AdvertPath recent[4];
  int n = the_mesh.getRecentlyHeard(recent, 4);
  for (int k = 0; k < n; k++) {
    if (strncmp(recent[k].name, "WX-", 3) != 0) continue;
    uint16_t id = recent[k].pubkey_prefix[0] | (recent[k].pubkey_prefix[1] << 8);
    for (int i = 0; i < _bot_n; i++) {
      if (_bots[i].id == id && _bots[i].name[0] == 0) {
        StrHelper::strncpy(_bots[i].name, recent[k].name, sizeof(_bots[i].name));
        _revision++;
      }
    }
  }
}

void MeshWXClient::botLabel(uint16_t id, char* out, size_t n) const {
  if (id == BOT_ANY) { snprintf(out, n, "any bot"); return; }
  for (int i = 0; i < _bot_n; i++) {
    if (_bots[i].id == id && _bots[i].name[0]) { snprintf(out, n, "%s", _bots[i].name); return; }
  }
  snprintf(out, n, "bot %02X%02X", id & 0xFF, id >> 8);   // key byte order
}

uint16_t MeshWXClient::activeBot() const {
  if (_prefs->wx_bot != BOT_ANY) return _prefs->wx_bot;
  int best = -1;
  for (int i = 0; i < _bot_n; i++) {
    if (best < 0 || (long)(_bots[i].heard_ms - _bots[best].heard_ms) > 0) best = i;
  }
  return best >= 0 ? _bots[best].id : BOT_ANY;
}

void MeshWXClient::cycleBotPref() {
  uint16_t cur = _prefs->wx_bot, next = BOT_ANY;
  if (cur == BOT_ANY) {
    if (_bot_n > 0) next = _bots[0].id;
  } else {
    for (int i = 0; i < _bot_n; i++) {
      if (_bots[i].id == cur) { next = (i + 1 < _bot_n) ? _bots[i + 1].id : BOT_ANY; break; }
    }
  }
  _prefs->wx_bot = next;
  the_mesh.savePrefs();
  _revision++;
}

void MeshWXClient::cycleAlertsPref() {
  _prefs->wx_alerts = (_prefs->wx_alerts + 1) % 3;
  the_mesh.savePrefs();
  for (auto& s : _warn) {   // raise what was kept quiet and is still over us
    if (s.len && s.affects && !s.alerted) s.alerted = queueAlert(s);
  }
  _revision++;
}

bool MeshWXClient::fromRequestedBot(uint16_t bot) const {
  return _req_bot == BOT_ANY || bot == _req_bot;
}

MeshWXClient::Req* MeshWXClient::pendingReq(char letter) {
  if (!_req_active) return NULL;
  for (int i = 0; i < _req_n; i++) {
    if (_req[i].status == RQ_SENT && _req[i].text[1] == letter) return &_req[i];
  }
  return NULL;
}

// ---------------------------------------------------------------- observations

void MeshWXClient::handleObs(const Header& h, const uint8_t* d, size_t len) {
  Obs& o = _scratch.obs;
  if (!decodeObs(d, len, o) || o.count == 0) return;
  Req* rq = fromRequestedBot(h.bot) ? pendingReq('o') : NULL;

  // The station nearest to us. Without a position, the bot's own order: its batch
  // lists the stations nearest its home first.
  int best = -1;
  float best_km = 0;
  for (int i = 0; i < o.count; i++) {
    float slat, slon;
    if (!stationPos(o.st[i].station, slat, slon)) continue;
    float km = _loc_valid ? distanceKm(_loc_lat, _loc_lon, slat, slon) : (float)i;
    if (best < 0 || km < best_km) { best = i; best_km = km; }
  }

  // ">o ICAO" is answered with that station, or the nearest one reporting within
  // 40 km of it (spec 6). Anything else is someone else's answer.
  bool answer = false;
  float rlat, rlon;
  if (rq && _req_station >= 0 && stationPos((uint16_t)_req_station, rlat, rlon)) {
    int ai = -1;
    float akm = 0;
    for (int i = 0; i < o.count; i++) {
      float slat, slon;
      if (!stationPos(o.st[i].station, slat, slon)) continue;
      float km = distanceKm(rlat, rlon, slat, slon);
      if (ai < 0 || km < akm) { ai = i; akm = km; }
    }
    if (ai >= 0 && akm <= 40.0f) {
      answer = true;
      best = ai;
      float slat, slon;
      stationPos(o.st[ai].station, slat, slon);
      best_km = _loc_valid ? distanceKm(_loc_lat, _loc_lon, slat, slon) : 0;
      rq->status = RQ_OK;
      _revision++;
    }
  }
  if (best < 0) return;
  if (_loc_valid && best_km > OBS_MAX_KM && !answer) return;

  const ObsStation& c = o.st[best];
  uint32_t rep = o.ts_min - (c.age_min > 0 ? (uint32_t)c.age_min : 0);
  bool take;
  if (!_obs.valid) {
    take = true;
  } else if (c.station == _obs.st.station) {
    take = rep >= _obs.report_min;
  } else {
    bool tv = timeValid();
    uint32_t now = nowMin();
    bool cur_stale = tv && now > _obs.report_min + OBS_STALE_MIN;
    bool cand_fresh = !tv || now <= rep + OBS_STALE_MIN;
    float cur_km = obsDistanceKm();
    take = answer ||
           (cur_stale && (cand_fresh || rep > _obs.report_min)) ||
           (_loc_valid && cand_fresh && cur_km >= 0 && best_km + 3.0f < cur_km);
  }
  if (!take) return;
  _obs.valid = true;
  _obs.bot = h.bot;
  _obs.report_min = rep;
  _obs.st = c;
  _obs_rx_ms = millis();
  changed();
}

// ---------------------------------------------------------------- forecast

void MeshWXClient::handleForecast(const Header& h, const uint8_t* d, size_t len) {
  Forecast& f = _scratch.fc;
  if (!decodeForecast(d, len, f) || f.count == 0) return;
  Req* rq = fromRequestedBot(h.bot) ? pendingReq('f') : NULL;

  float plat = 0, plon = 0;
  bool has_pt = pointPos(f.point, plat, plon);
  // Our ">f lat,lon" is answered with the nearest point the bot holds within 80 km,
  // or 0xFFFF for one outside the bundle. A point farther than that from where we
  // asked is the bot's home broadcast or someone else's answer.
  bool answer = rq != NULL && (!has_pt || !_req_has_loc ||
                               distanceKm(_req_lat, _req_lon, plat, plon) <= FC_MAX_KM);
  bool take = false;
  if (answer) {
    rq->status = RQ_OK;
    take = true;
    if (!has_pt && _req_has_loc) { plat = _req_lat; plon = _req_lon; has_pt = true; }
  } else if (has_pt) {   // a broadcast, or someone else's answer: use it if it is near us
    float km = _loc_valid ? distanceKm(_loc_lat, _loc_lon, plat, plon) : 0;
    if (km <= FC_MAX_KM) {
      if (!_fc.valid || _fc.fc.point == POINT_NONE) {   // a real point beats a guessed one
        take = true;
      } else if (f.point == _fc.fc.point) {
        take = f.issued_min >= _fc.fc.issued_min;
      } else if (_loc_valid) {
        float cur = forecastDistanceKm();
        bool stale = timeValid() && nowMin() > _fc.fc.issued_min + FC_STALE_MIN;
        take = stale || cur < 0 || km + 5.0f < cur;
      }
    }
  }
  if (!take) return;
  _fc.valid = true;
  _fc.bot = h.bot;
  _fc.has_loc = has_pt;
  _fc.lat = plat;
  _fc.lon = plon;
  _fc.fc = f;
  _fc_rx_ms = millis();
  changed();
}

// ---------------------------------------------------------------- warnings

bool MeshWXClient::warningCoversUs(const Warning& w) const {
  if (!_loc_valid) return false;
  // A storm-based warning's polygon is the warned area; its county list only names
  // the counties it touches, so the polygon decides when there is one.
  if (w.poly_n >= 3) {
    return polygonContains(w, (int32_t)lroundf(_loc_lat * 10000.0f), (int32_t)lroundf(_loc_lon * 10000.0f));
  }
  for (int i = 0; i < _zone_n; i++) {
    if (runsContain(w, _zones[i].state, false, _zones[i].num)) return true;
  }
  for (int i = 0; i < _county_n; i++) {
    if (runsContain(w, _counties[i].state, true, _counties[i].num)) return true;
  }
  return false;
}

void MeshWXClient::handleWarning(const Header& h, const uint8_t* d, size_t len) {
  Warning& w = _scratch.w;
  if (!decodeWarning(d, len, w)) return;

  bool asked = false;   // part of the answer to one of our ">w <zone/county>"
  if (fromRequestedBot(h.bot) && (long)(millis() - _wq_until) < 0) {
    for (int i = 0; i < _wq_n; i++) {
      if (runsContain(w, _wq_ugc[i].state, _wq_ugc[i].county, _wq_ugc[i].num)) asked = true;
    }
  }
  if (_req_active && fromRequestedBot(h.bot)) {
    for (int i = 0; i < _req_n; i++) {
      Req& r = _req[i];
      if (r.status != RQ_SENT || r.text[1] != 'w') continue;
      // the bot may shed the area list from a big storm warning and keep its polygon
      if ((r.has_ugc && runsContain(w, r.ugc.state, r.ugc.county, r.ugc.num)) || w.run_n == 0) {
        r.status = RQ_OK;
        asked = true;
        _revision++;
      }
    }
  }

  int slot = -1;
  for (int i = 0; i < MAX_WARNINGS; i++) {
    const WarnSlot& s = _warn[i];
    if (s.len && s.event == w.event && s.office == w.office && s.etn == w.etn) { slot = i; break; }
  }
  if (timeValid() && w.expires_min <= nowMin()) {   // already over
    if (slot >= 0) removeWarning(slot);
    return;
  }
  bool affects = warningCoversUs(w);
  bool fresh = slot < 0;
  if (fresh) {
    for (int i = 0; i < MAX_WARNINGS && slot < 0; i++) if (_warn[i].len == 0) slot = i;
  }
  if (slot < 0) {
    // full: give up the one ending soonest, sparing those that cover us
    for (int pass = 0; pass < 2 && slot < 0; pass++) {
      for (int i = 0; i < MAX_WARNINGS; i++) {
        if (pass == 0 && _warn[i].affects) continue;
        if (slot < 0 || _warn[i].expires_min < _warn[slot].expires_min) slot = i;
      }
      if (pass == 0 && slot < 0 && !affects) return;   // everything held covers us; this doesn't
    }
  }

  WarnSlot& s = _warn[slot];
  if (fresh) {
    s.alerted = false;
    s.via_request = asked;
  } else {
    // Once we asked for it, a digest that doesn't list it (the bot's coverage may not
    // reach us) is no reason to drop it; its cancel or expiry still is.
    s.via_request = s.via_request || asked;
  }
  s.event = w.event;
  s.office = w.office;
  s.etn = w.etn;
  s.bot = h.bot;
  s.expires_min = w.expires_min;
  s.affects = affects;
  s.len = (uint8_t)len;
  memcpy(s.data, d, len);
  if (s.affects && !s.alerted) s.alerted = queueAlert(s);
  changed();
}

void MeshWXClient::handleCancel(const uint8_t* d, size_t len) {
  Cancel c;
  if (!decodeCancel(d, len, c)) return;
  for (int i = 0; i < MAX_WARNINGS; i++) {
    const WarnSlot& s = _warn[i];
    if (s.len && s.event == c.event && s.office == c.office && s.etn == c.etn) removeWarning(i);
  }
}

// The digest lists everything active in the bot's coverage: refresh expiries, and drop
// what that bot broadcast to us that is no longer listed. A list of 24 or more may have
// been cut (spec 5), so it removes nothing.
void MeshWXClient::handleDigest(const Header& h, const uint8_t* d, size_t len) {
  Digest& g = _scratch.dg;
  if (!decodeDigest(d, len, g)) return;
  for (int i = 0; i < MAX_WARNINGS; i++) {
    WarnSlot& s = _warn[i];
    if (!s.len) continue;
    bool listed = false;
    for (int k = 0; k < g.count; k++) {
      const DigestEntry& e = g.e[k];
      if (e.event == s.event && e.office == s.office && e.etn == s.etn) {
        listed = true;
        if (s.expires_min != e.expires_min) { s.expires_min = e.expires_min; changed(); }
      }
    }
    if (!listed && g.count < 24 && s.bot == h.bot && !s.via_request) removeWarning(i);
  }
}

void MeshWXClient::reevaluateWarnings() {
  for (int i = 0; i < MAX_WARNINGS; i++) {
    WarnSlot& s = _warn[i];
    if (!s.len || !decodeWarning(s.data, s.len, _scratch.w)) continue;
    bool aff = warningCoversUs(_scratch.w);
    if (aff == s.affects) continue;
    s.affects = aff;
    if (aff && !s.alerted) s.alerted = queueAlert(s);   // we moved into it
    changed();
  }
}

// Returns false when the settings keep this one quiet, so it can still be raised if
// they change while it is in force.
bool MeshWXClient::queueAlert(const WarnSlot& s) {
  char sig = eventSignificance(s.event);
  uint8_t level = sig == 'W' ? 2 : sig == 'A' ? 1 : 0;
  if (level == 0) return false;   // advisories and statements show in the list only
  if (_prefs->wx_alerts == 0 || (_prefs->wx_alerts == 1 && level < 2)) return false;
  if (_alert_n == (int)(sizeof(_alerts) / sizeof(_alerts[0]))) {   // full: drop the oldest
    memmove(&_alerts[0], &_alerts[1], sizeof(_alerts[0]) * (_alert_n - 1));
    _alert_n--;
  }
  StrHelper::strncpy(_alerts[_alert_n].text, eventShortName(s.event), sizeof(_alerts[0].text));
  _alerts[_alert_n].level = level;
  _alert_n++;
  return true;
}

bool MeshWXClient::takeAlert(char* out, size_t n, uint8_t& level) {
  if (_alert_n == 0) return false;
  snprintf(out, n, "%s", _alerts[0].text);
  level = _alerts[0].level;
  memmove(&_alerts[0], &_alerts[1], sizeof(_alerts[0]) * (_alert_n - 1));
  _alert_n--;
  return true;
}

void MeshWXClient::sweepExpired() {
  if (!timeValid()) return;
  uint32_t now = nowMin();
  for (int i = 0; i < MAX_WARNINGS; i++) {
    if (_warn[i].len && _warn[i].expires_min <= now) removeWarning(i);
  }
}

void MeshWXClient::removeWarning(int i) {
  _warn[i].len = 0;
  changed();
}

static int warnRank(const MeshWXClient::WarnSlot& s) {
  char sig = eventSignificance(s.event);
  int sev = sig == 'W' ? 0 : sig == 'A' ? 1 : sig == 'Y' ? 2 : 3;
  return (s.affects ? 0 : 4) + sev;
}

int MeshWXClient::listWarnings(uint8_t out[MAX_WARNINGS], bool mine_only) const {
  int n = 0;
  for (int i = 0; i < MAX_WARNINGS; i++) {
    if (!_warn[i].len || (mine_only && !_warn[i].affects)) continue;
    // insertion sort: covering us, then severity, then ending soonest
    int k = n++;
    while (k > 0) {
      const WarnSlot& a = _warn[out[k - 1]];
      const WarnSlot& b = _warn[i];
      int ra = warnRank(a), rb = warnRank(b);
      if (ra < rb || (ra == rb && a.expires_min <= b.expires_min)) break;
      out[k] = out[k - 1];
      k--;
    }
    out[k] = i;
  }
  return n;
}

bool MeshWXClient::decodeWarnSlot(int i, Warning& out) const {
  if (i < 0 || i >= MAX_WARNINGS || !_warn[i].len) return false;
  return decodeWarning(_warn[i].data, _warn[i].len, out);
}

// ---------------------------------------------------------------- not available

void MeshWXClient::handleNotAvailable(const Header& h, const uint8_t* d, size_t len) {
  NotAvailable na;
  if (!decodeNotAvailable(d, len, na) || !fromRequestedBot(h.bot)) return;
  Req* rq = pendingReq(na.letter);
  if (!rq) return;
  // ">w <zone>" with nothing active there is answered "no data": that is an answer
  rq->status = (na.letter == 'w' && na.reason == REASON_NO_DATA) ? RQ_OK : RQ_NOT_AVAIL;
  rq->reason = na.reason;
  _revision++;
}

// ---------------------------------------------------------------- requests

MeshWXClient::Req& MeshWXClient::newReq() {
  Req& r = _req[_req_n++];
  memset(&r, 0, sizeof(r));
  r.status = RQ_QUEUED;
  return r;
}

MeshWXClient::RefreshResult MeshWXClient::refresh() {
  if (_req_active) return REFRESH_BUSY;
  if (!hasChannel()) return REFRESH_NO_CHANNEL;
  if (!timeValid()) return REFRESH_NO_CLOCK;
  updateLocation(false);

  unsigned long now = millis();
  auto recent = [now](unsigned long ms) { return ms != 0 && now - ms < RECENT_MS; };
  _req_n = 0;
  _req_station = -1;
  char icao[5];
  if (_loc_valid) {
    float okm = obsDistanceKm(), fkm = forecastDistanceKm();
    if (!(recent(_obs_rx_ms) && okm >= 0 && okm <= 40.0f) &&
        _near_station >= 0 && stationIcao((uint16_t)_near_station, icao)) {
      snprintf(newReq().text, sizeof(_req[0].text), ">o %s", icao);
      _req_station = _near_station;
    }
    if (!(recent(_fc_rx_ms) && fkm >= 0 && fkm <= FC_MAX_KM)) {
      snprintf(newReq().text, sizeof(_req[0].text), ">f %.3f,%.3f", _loc_lat, _loc_lon);
    }
    if (!recent(_warn_refresh_ms)) {
      char code[7];
      if (_zone_n > 0) {   // zone-coded products: watches, advisories, winter, heat...
        Req& r = newReq();
        formatUgc(_zones[0], code);
        snprintf(r.text, sizeof(r.text), ">w %s", code);
        r.has_ugc = true;
        r.ugc = _zones[0];
      }
      if (_county_n > 0) {   // county-coded: storm-based warnings
        Req& r = newReq();
        formatUgc(_counties[0], code);
        snprintf(r.text, sizeof(r.text), ">w %s", code);
        r.has_ugc = true;
        r.ugc = _counties[0];
      }
    }
    _req_has_loc = true;
    _req_lat = _loc_lat;
    _req_lon = _loc_lon;
  } else {
    // no position yet: what the bot's home gets, plus the station we already show
    if (_obs.valid && !recent(_obs_rx_ms) && stationIcao(_obs.st.station, icao)) {
      snprintf(newReq().text, sizeof(_req[0].text), ">o %s", icao);
      _req_station = _obs.st.station;
    }
    if (!recent(_fc_rx_ms)) snprintf(newReq().text, sizeof(_req[0].text), ">f");
    _req_has_loc = false;
  }
  if (_req_n == 0) return REFRESH_FRESH;

  _wq_n = 0;
  for (int i = 0; i < _req_n; i++) {
    _req[i].seq = _req_seq++;
    if (_req[i].has_ugc && _wq_n < 2) _wq_ugc[_wq_n++] = _req[i].ugc;
  }
  _req_bot = activeBot();
  _req_active = true;
  _req_last_tx = now - REQ_SPACING_MS;   // first one goes out straight away
  _result_ready = false;
  _revision++;
  return REFRESH_STARTED;
}

bool MeshWXClient::transmit(Req& r) {
  int idx = the_mesh.findHashtagChannel(WX_CHANNEL_NAME);
  ChannelDetails cd;
  if (idx < 0 || !the_mesh.getChannel(idx, cd)) return false;
  uint8_t buf[HEADER_SIZE + REQUEST_SENDER_BYTES + 4 + MAX_REQUEST_TEXT];
  int n = encodeRequest(buf, sizeof(buf), r.seq, _req_bot, the_mesh.self_id.pub_key, r.ts, r.text);
  if (n <= 0) return false;
  return the_mesh.sendGroupData(cd.channel, NULL, OUT_PATH_UNKNOWN, DATA_TYPE, buf, n);
}

void MeshWXClient::runRequests(unsigned long now) {
  if (!_req_active) return;

  for (int i = 0; i < _req_n; i++) {
    Req& r = _req[i];
    if (r.status == RQ_SENT && r.attempts >= 2 && now - r.sent_ms >= REQ_GIVE_UP_MS) {
      r.status = RQ_NO_ANSWER;
      _revision++;
    }
  }

  if (now - _req_last_tx >= REQ_SPACING_MS) {
    Req* next = NULL;
    for (int i = 0; i < _req_n && !next; i++) {
      if (_req[i].status == RQ_QUEUED) next = &_req[i];
    }
    for (int i = 0; i < _req_n && !next; i++) {   // a resend: same seq, same ts, same text
      Req& r = _req[i];
      if (r.status == RQ_SENT && r.attempts < 2 && now - r.sent_ms >= REQ_RESEND_MS) next = &r;
    }
    if (next) {
      if (next->attempts == 0) next->ts = the_mesh.getRTCClock()->getCurrentTime();
      next->attempts++;
      next->sent_ms = now;
      next->status = transmit(*next) ? RQ_SENT : RQ_NO_ANSWER;
      if (next->has_ugc) _wq_until = now + 30000;   // its warnings may trail in after the first
      _req_last_tx = now;
      _revision++;
    }
  }

  for (int i = 0; i < _req_n; i++) {
    if (_req[i].status == RQ_QUEUED || _req[i].status == RQ_SENT) return;
  }
  finishRequests();
}

void MeshWXClient::finishRequests() {
  int ok = 0, none = 0, busy = 0;
  bool warn_ok = false;
  for (int i = 0; i < _req_n; i++) {
    const Req& r = _req[i];
    if (r.status == RQ_OK) {
      ok++;
      if (r.text[1] == 'w') warn_ok = true;
    } else if (r.status == RQ_NO_ANSWER) {
      none++;
    } else if (r.reason == REASON_RATE_LIMITED) {
      busy++;
    }
  }
  if (warn_ok) _warn_refresh_ms = millis();

  if (busy) snprintf(_result, sizeof(_result), "Bot busy, try later");
  else if (ok == _req_n) snprintf(_result, sizeof(_result), "Weather updated");
  else if (none == _req_n) snprintf(_result, sizeof(_result), "No answer from bot");
  else if (ok > 0) snprintf(_result, sizeof(_result), "Partly updated");
  else snprintf(_result, sizeof(_result), "No data for here");
  _result_ready = true;
  _req_active = false;
  _revision++;
}

void MeshWXClient::progress(char* out, size_t n) const {
  int done = 0;
  for (int i = 0; i < _req_n; i++) {
    if (_req[i].status != RQ_QUEUED && _req[i].status != RQ_SENT) done++;
  }
  char bot[16];
  botLabel(_req_bot, bot, sizeof(bot));
  snprintf(out, n, "Asking %s %d/%d", bot, done, _req_n);
}

bool MeshWXClient::takeResult(char* out, size_t n) {
  if (!_result_ready) return false;
  _result_ready = false;
  snprintf(out, n, "%s", _result);
  return true;
}

// ---------------------------------------------------------------- persistence

struct WxCacheHeader {
  uint32_t magic;
  uint16_t obs_size, fc_size, slot_size;
  uint8_t slots, reserved;
};

void MeshWXClient::load() {
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  File f = InternalFS.open(WX_CACHE_FILE, FILE_O_READ);
#elif defined(RP2040_PLATFORM)
  File f = LittleFS.open(WX_CACHE_FILE, "r");
#elif defined(ESP32)
  File f = SPIFFS.open(WX_CACHE_FILE, "r", false);
#else
  File f;
#endif
  if (!f) return;
  WxCacheHeader hdr;
  bool ok = f.read((uint8_t*)&hdr, sizeof(hdr)) == (int)sizeof(hdr) &&
            hdr.magic == WX_CACHE_MAGIC && hdr.obs_size == sizeof(_obs) && hdr.fc_size == sizeof(_fc) &&
            hdr.slot_size == sizeof(WarnSlot) && hdr.slots == MAX_WARNINGS;
  ok = ok && f.read((uint8_t*)&_obs, sizeof(_obs)) == (int)sizeof(_obs);
  ok = ok && f.read((uint8_t*)&_fc, sizeof(_fc)) == (int)sizeof(_fc);
  ok = ok && f.read((uint8_t*)_warn, sizeof(_warn)) == (int)sizeof(_warn);
  f.close();
  if (!ok) {   // a different layout (or a torn write): start empty
    memset(&_obs, 0, sizeof(_obs));
    memset(&_fc, 0, sizeof(_fc));
    memset(_warn, 0, sizeof(_warn));
    return;
  }
  sweepExpired();
  _dirty = false;
  _revision++;
}

void MeshWXClient::save() {
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  InternalFS.remove(WX_CACHE_FILE);
  File f = InternalFS.open(WX_CACHE_FILE, FILE_O_WRITE);
#elif defined(RP2040_PLATFORM)
  File f = LittleFS.open(WX_CACHE_FILE, "w");
#elif defined(ESP32)
  File f = SPIFFS.open(WX_CACHE_FILE, "w", true);
#else
  File f;
#endif
  if (!f) return;
  WxCacheHeader hdr = { WX_CACHE_MAGIC, sizeof(_obs), sizeof(_fc), sizeof(WarnSlot), MAX_WARNINGS, 0 };
  f.write((const uint8_t*)&hdr, sizeof(hdr));
  f.write((const uint8_t*)&_obs, sizeof(_obs));
  f.write((const uint8_t*)&_fc, sizeof(_fc));
  f.write((const uint8_t*)_warn, sizeof(_warn));
  f.close();
}

#endif  // MESHWX_WEATHER
