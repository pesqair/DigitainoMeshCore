#pragma once

#include <helpers/ui/AbstractUITask.h>
#include <helpers/CompanionNodePrefs.h>
#include <helpers/ContactInfo.h>
#include "RxPath.h"

// A clock at or before this (2026-01-01) was never set: boards without an RTC chip start at
// 2024-05-15 and count up from there until GPS or the phone sets the time.
static const uint32_t CLOCK_SET_AFTER = 1767225600;

/**
 * \brief  Base of the fork's on-device UI (ui-digitaino).
 *
 * Messages, queue size and adverts arrive through upstream's MeshEventListener. This class adds
 * what that interface has no events for: the repeater signal table and auto-ping engine, packet
 * log, delivery tracking and MeshWX datagrams. MyMesh calls these hooks via setUI().
 */
class DigitainoUI : public AbstractUITask {
protected:
  DigitainoUI(mesh::MainBoard* board) : AbstractUITask(board) { }

public:
  // Smoothed battery voltage, for anything that displays a level or a percentage.
  // Sampling straight off the ADC at render time made the reading jump with every
  // TX burst, and each raw read blocks ~10ms waiting on the ADC reference.
  uint16_t getBattMilliVoltsAvg() const {
    return _batt_mv != 0 ? _batt_mv : _board->getBattMilliVolts();
  }

  // Call once per loop(); re-reads on a timer and folds the sample into the average.
  void sampleBattery(unsigned long interval_ms = 5000) {
    if (_batt_mv != 0 && millis() < _batt_next_sample) return;
    _batt_next_sample = millis() + interval_ms;
    uint16_t raw = _board->getBattMilliVolts();
    if (raw < 1000) return;   // failed/implausible read — keep the last average
    // Seed on the first sample, then a 1/4-weight EMA (~20s to settle at 5s spacing),
    // which caps how far one TX-time sample can drag the displayed level.
    _batt_mv = (_batt_mv == 0) ? raw : (uint16_t)(((uint32_t)_batt_mv * 3 + raw) / 4);
  }

  uint16_t _batt_mv = 0;                // smoothed battery millivolts (0 = no sample yet)
  unsigned long _batt_next_sample = 0;

  virtual void matchRxPacket(const uint8_t* packet_hash, uint8_t path_len, const uint8_t* path, int16_t rssi, int8_t snr_x4) { }

  uint8_t _last_rx_id = 0;
  unsigned long _last_rx_time = 0;
  int16_t _last_rx_rssi = 0;
  int8_t _last_rx_snr_x4 = 0;
  unsigned long _last_tx_time = 0;

  // Unified per-repeater signal display (status bar)
  #define SIGNAL_MAX 8
  struct SignalEntry {
    uint8_t id;          // match/ping key = first byte of the advertised hash
    uint8_t id_hash[4];  // full advertised repeater hash for display (1-4 bytes)
    uint8_t id_len = 0;  // # valid bytes in id_hash; 0 => fall back to 1-byte id
    int8_t rx_snr_x4;   // RX: how well we hear them (from retransmission)
    int8_t tx_snr_x4;   // TX: how well they hear us (from a ping or a probe answer)
    bool has_rx;         // RX data available
    bool has_tx;         // TX data available (ping or probe answered)
    bool tx_failed;      // ping was attempted but failed
    unsigned long last_heard;  // millis() when last RX'd from this repeater
    uint16_t rx_count;   // number of packets received from this repeater
    uint16_t tx_count;   // number of successful exchanges: answered pings and probes
    uint32_t last_rtt_ms; // last ping round-trip time in ms (0 = unknown)
    uint8_t fail_count;           // consecutive ping failures (for backoff)
    unsigned long last_fail_time; // millis() when last failure occurred
    unsigned long last_ping_time; // millis() when TX was last checked: ping sent, or probe answered
    unsigned long last_tx_time;   // millis() when tx_snr_x4 was measured
  };
  SignalEntry _signals[SIGNAL_MAX];
  uint8_t _signal_count = 0;
  uint8_t _signal_cycle = 0;
  unsigned long _signal_time = 0;       // when data was last updated
  unsigned long _signal_cycle_time = 0; // when to advance cycle

  // Auto-ping queue (ping heard repeaters to get accurate snr_there)
  #define AUTO_PING_QUEUE_MAX 4
  uint8_t _auto_ping_queue[AUTO_PING_QUEUE_MAX];  // 1-byte repeater hashes
  uint8_t _auto_ping_queue_count = 0;
  uint8_t _auto_ping_next = 0;         // next index to ping
  bool _auto_ping_pending = false;      // waiting for response
  unsigned long _auto_ping_timeout = 0; // response timeout
  uint8_t _auto_ping_current_id = 0;    // hash of repeater being pinged
  unsigned long _auto_ping_next_time = 0; // when to send next ping
  unsigned long _retry_ping_time = 0;  // when to next sweep for failed pings to retry

  // Adaptive TX check state
  bool _auto_tx_enabled = true;        // toggle from settings (persisted via ui_flags bit4)
  uint8_t _motion_mode = 0;            // 0=off, 1=auto, 2=bike, 3=drive (ui_flags bits 5-6)
  uint8_t _best_ping_id = 0;           // currently tracked best repeater hash
  uint8_t _best_ping_count = 0;        // number of checks since last reset

  uint8_t _td = 1;              // current motion timing divisor (1/2/4), updated each loop
  uint8_t _manual_ping_id = 0;  // non-zero = waiting for manual ping result from signal detail
  bool _pending_auto_probe = false;  // ambiguous auto-ping id — quiet discovery probe once queue drains
  unsigned long _next_auto_probe_time = 0;  // rate limit for ambiguity probes (>=120s apart)

  // ----- Known-repeater cache (persisted): learned multi-byte hashes + watch flags -----
  // Discovery/ping confirmations remember a repeater's 3-byte hash here so its identity
  // survives table pruning and reboots — a recreated 1-byte entry re-adopts its hash
  // instead of starting out ambiguous. Watched entries alert on TX loss (see UITask).
  #define KNOWN_RPT_MAX 16
  struct KnownRepeater {
    uint8_t hash[4];
    uint8_t len;               // valid bytes in hash (0 = free slot)
    uint8_t watched;           // 1 = alert when this repeater's TX fails or it goes silent
    uint8_t watch_state;       // runtime only: 0=unknown 1=ok 2=tx-fail 3=silent
    unsigned long last_alert;  // runtime only: alert rate limit / recovery gating
  };
  KnownRepeater _known_rpts[KNOWN_RPT_MAX];
  uint8_t _known_evict = 0;    // round-robin eviction cursor
  bool _known_dirty = false;   // cache changed since last save

  // Index of the cache entry matching this hash (prefix compare over min len), -1 if none.
  int findKnownRepeater(const uint8_t* hash, uint8_t len) const {
    if (hash == NULL || len == 0) return -1;
    for (int i = 0; i < KNOWN_RPT_MAX; i++) {
      const KnownRepeater& k = _known_rpts[i];
      if (k.len == 0) continue;
      uint8_t n = k.len < len ? k.len : len;
      if (memcmp(k.hash, hash, n) == 0) return i;
    }
    return -1;
  }

  // Remember a CONFIRMED multi-byte hash (from a discovery response or an acked ping).
  // Updates an existing entry in place (keeping its watched flag), else takes a free
  // slot or evicts an unwatched one round-robin.
  void rememberRepeaterHash(const uint8_t* hash, uint8_t len) {
    if (hash == NULL || len < 2) return;   // a single byte adds no information
    if (len > 4) len = 4;
    int i = findKnownRepeater(hash, len);
    if (i >= 0) {
      if (len > _known_rpts[i].len) {
        memcpy(_known_rpts[i].hash, hash, len);
        _known_rpts[i].len = len;
        _known_dirty = true;
      }
      return;
    }
    for (int f = 0; f < KNOWN_RPT_MAX; f++) {
      if (_known_rpts[f].len == 0) { i = f; break; }
    }
    if (i < 0) {  // no free slot — evict an unwatched one
      for (int t = 0; t < KNOWN_RPT_MAX; t++) {
        uint8_t c = (uint8_t)((_known_evict + t) % KNOWN_RPT_MAX);
        if (!_known_rpts[c].watched) { i = c; _known_evict = (uint8_t)((c + 1) % KNOWN_RPT_MAX); break; }
      }
    }
    if (i < 0) return;  // every slot watched (unlikely)
    memcpy(_known_rpts[i].hash, hash, len);
    _known_rpts[i].len = len;
    _known_rpts[i].watched = 0;
    _known_rpts[i].watch_state = 0;
    _known_rpts[i].last_alert = 0;
    _known_dirty = true;
  }

  // How many cached repeaters start with this byte; fills idx_out with the last match.
  int knownMatchesByFirstByte(uint8_t b, int* idx_out = NULL) const {
    int n = 0;
    for (int i = 0; i < KNOWN_RPT_MAX; i++) {
      if (_known_rpts[i].len > 0 && _known_rpts[i].hash[0] == b) { n++; if (idx_out) *idx_out = i; }
    }
    return n;
  }

  // True if this signal entry matches a watched cache entry.
  bool isWatchedSignal(const SignalEntry& e) const {
    const uint8_t* h = (e.id_len >= 1) ? e.id_hash : &e.id;
    uint8_t hl = (e.id_len >= 1) ? e.id_len : 1;
    int i = findKnownRepeater(h, hl);
    return i >= 0 && _known_rpts[i].watched != 0;
  }
  unsigned long _discovery_sweep_time = 0;  // next periodic discovery while in motion

  // Signal probe state
  bool _probe_active = false;        // discovery scan phase in progress
  bool _probe_done = false;          // prevents re-triggering auto-probe until new RX
  unsigned long _probe_timeout = 0;  // discovery scan timeout
  uint32_t _probe_scan_tag = 0;      // tag for this probe's discovery scan

  // ----- Phone motion hint (from companion app via SYNC_ID_MOTION_HINT) -----
  uint8_t _phone_motion_level = 0;      // 0=stationary, 1=slow(walk/bike), 2=fast(run/drive)
  unsigned long _phone_motion_time = 0; // millis() when hint last received
  unsigned long _last_signal_poll = 0;  // millis() when the app last read the signal table (getSync)

  // True if a companion app read the signal table recently => it's actively mirroring it.
  bool isAppSyncingSignals() const {
    return _last_signal_poll != 0 && (millis() - _last_signal_poll) < 15000UL;
  }

  void setMotionHint(uint8_t level) {
    _phone_motion_level = (level > 2) ? 2 : level;
    _phone_motion_time = millis();
  }
  // Timing divisor implied by a fresh phone motion hint (1/2/4); 1 if stale/none.
  // 60s staleness window so GPS still wins whenever it's present and reporting.
  uint8_t phoneMotionDivisor() const {
    if (_phone_motion_level == 0) return 1;
    if (millis() - _phone_motion_time > 60000UL) return 1;  // stale
    return (_phone_motion_level == 1) ? 2 : 4;
  }

  // Store a repeater's advertised hash (for multi-byte display) while keeping `id` =
  // first byte as the match/ping key. null/len 0 falls back to the 1-byte id.
  void setSignalHash(SignalEntry& e, const uint8_t* hash, uint8_t len) {
    if (hash == nullptr || len == 0) { e.id_hash[0] = e.id; e.id_len = 1; return; }
    if (len > 4) len = 4;
    for (uint8_t k = 0; k < len; k++) e.id_hash[k] = hash[k];
    e.id_len = len;
    e.id = hash[0];
  }

  void removeSignal(int i) {
    if (i < 0 || i >= _signal_count) return;
    for (int j = i; j < _signal_count - 1; j++) _signals[j] = _signals[j + 1];
    _signal_count--;
    if (_signal_cycle >= _signal_count) _signal_cycle = 0;
  }

  // Drop entries not heard within prune_ms. Called from UITask::loop() every pass
  // (not just from the status-bar render) so the table can't go stale while the
  // display is off or the signal bars are hidden. Watched repeaters are exempt —
  // their growing age (and the watch alert) IS the information.
  void pruneStaleSignals(unsigned long prune_ms) {
    for (int i = 0; i < _signal_count; ) {
      if (millis() - _signals[i].last_heard > prune_ms && !isWatchedSignal(_signals[i])) {
        removeSignal(i);
      } else {
        i++;
      }
    }
  }

  // ----- Unified signal-bar scoring (shared by OLED + companion app) -----
  // Score in snr_x4 units. Bidirectional links: 0.6*TX + 0.4*RX, but if either
  // leg is <= -10 dB (-40 in x4) the link is ranked by its dead leg (weak-leg guard).
  int16_t signalScore(const SignalEntry& e) const {
    if (e.has_rx && e.has_tx) {
      int16_t weak = (e.rx_snr_x4 < e.tx_snr_x4) ? e.rx_snr_x4 : e.tx_snr_x4;
      if (weak <= -40) return weak;
      int s = (6 * (int)e.tx_snr_x4 + 4 * (int)e.rx_snr_x4) / 10;
      return (int16_t)s;
    }
    if (e.has_rx) return e.rx_snr_x4;
    if (e.has_tx) return e.tx_snr_x4;
    return -128;
  }
  // Index of the best repeater (bidirectional preferred, then signalScore). -1 if none.
  int pickBestSignal() const {
    if (_signal_count == 0) return -1;
    int best = 0;
    for (int i = 1; i < _signal_count; i++) {
      const SignalEntry& cur = _signals[i];
      const SignalEntry& bst = _signals[best];
      bool cur_bidi = cur.has_rx && cur.has_tx;
      bool bst_bidi = bst.has_rx && bst.has_tx;
      if (cur_bidi && !bst_bidi) {
        best = i;  // bidirectional beats unidirectional
      } else if (cur_bidi == bst_bidi) {
        if (signalScore(cur) > signalScore(bst)) best = i;
      }
    }
    return best;
  }

  // True if `a` should rank above `b` in the signal list: bidirectional links first,
  // then strongest by signalScore. The single canonical ordering shared by the OLED
  // Signals page, the serialized blob, and (mirrored) the companion app.
  bool signalRanksAbove(const SignalEntry& a, const SignalEntry& b) const {
    bool a_bidi = a.has_rx && a.has_tx;
    bool b_bidi = b.has_rx && b.has_tx;
    if (a_bidi != b_bidi) return a_bidi;
    return signalScore(a) > signalScore(b);
  }

  // The positions in _signals[] in that order; `order` needs room for SIGNAL_MAX. Returns
  // how many. The table itself is never sorted, so nothing has to follow entries around.
  uint8_t sortSignals(uint8_t* order) const {
    for (int i = 0; i < _signal_count; i++) {
      int j = i;
      for (; j > 0 && signalRanksAbove(_signals[i], _signals[order[j - 1]]); j--) order[j] = order[j - 1];
      order[j] = i;
    }
    return _signal_count;
  }

  // Serialize the live signal table for SYNC_ID_SIGNAL_BARS (radio -> app), already in
  // canonical display order (best first) so the app mirrors the OLED without re-sorting.
  // Layout: [ver=1][count] then count x { id, rx_x4, tx_x4, flags, age_s(LE), rtt_ms(LE) }
  // flags: bit0 has_rx, bit1 has_tx, bit2 tx_failed, bit3 is_best.
  uint16_t serializeSignalBars(uint8_t* out, uint16_t max) {
    _last_signal_poll = millis();   // record that a companion app is reading the table
    if (max < 2) return 0;
    uint8_t count = _signal_count;
    if ((uint16_t)(2 + count * 11) > max) count = (uint8_t)((max - 2) / 11);

    uint8_t order[SIGNAL_MAX];
    sortSignals(order);

    uint16_t i = 0;
    out[i++] = 2;       // version 2: per-entry { id_len, h0,h1,h2, rx, tx, flags, age(2), rtt(2) }
    out[i++] = count;
    unsigned long now = millis();
    for (uint8_t e = 0; e < count; e++) {
      const SignalEntry& s = _signals[order[e]];
      uint8_t hl = (s.id_len >= 1 && s.id_len <= 3) ? s.id_len : 1;
      out[i++] = hl;
      out[i++] = (s.id_len >= 1) ? s.id_hash[0] : s.id;
      out[i++] = (hl >= 2) ? s.id_hash[1] : 0;
      out[i++] = (hl >= 3) ? s.id_hash[2] : 0;
      out[i++] = (uint8_t)s.rx_snr_x4;
      out[i++] = (uint8_t)s.tx_snr_x4;
      uint8_t flags = 0;
      if (s.has_rx)    flags |= 0x01;
      if (s.has_tx)    flags |= 0x02;
      if (s.tx_failed) flags |= 0x04;
      if (e == 0)      flags |= 0x08;   // best repeater is first after the sort
      out[i++] = flags;
      unsigned long age = (now - s.last_heard) / 1000UL;
      uint16_t age16 = (age > 65535UL) ? 65535 : (uint16_t)age;
      out[i++] = (uint8_t)(age16 & 0xFF);
      out[i++] = (uint8_t)(age16 >> 8);
      uint16_t rtt = (s.last_rtt_ms > 65535UL) ? 65535 : (uint16_t)s.last_rtt_ms;
      out[i++] = (uint8_t)(rtt & 0xFF);
      out[i++] = (uint8_t)(rtt >> 8);
    }
    return i;
  }

  // Companion-app trigger: start a discovery probe (find new repeaters). The UITask
  // loop picks up this flag and calls startSignalProbe(); the auto-ping engine then
  // measures TX for any newly-found repeaters.
  bool _ext_probe_request = false;
  void requestSignalProbe() { _ext_probe_request = true; }

  // Companion-app or device-UI trigger: re-ping repeater(s) now via the auto-ping queue.
  // target_id != 0 pings just that repeater; 0 re-pings all tracked repeaters.
  void requestSignalRefresh(uint8_t target_id = 0) {
    if (_auto_ping_pending || _probe_active) return;  // busy — caller can retry
    _auto_ping_queue_count = 0;
    _auto_ping_next = 0;
    if (target_id != 0) {
      for (uint8_t i = 0; i < _signal_count; i++) {
        if (_signals[i].id == target_id) {
          _signals[i].tx_failed = false;
          _signals[i].fail_count = 0;
          _signals[i].has_tx = false;
          break;
        }
      }
      _auto_ping_queue[0] = target_id;
      _auto_ping_queue_count = 1;
    } else {
      for (uint8_t i = 0; i < _signal_count && _auto_ping_queue_count < AUTO_PING_QUEUE_MAX; i++) {
        _signals[i].tx_failed = false;
        _signals[i].fail_count = 0;
        _auto_ping_queue[_auto_ping_queue_count++] = _signals[i].id;
      }
    }
    _auto_ping_next_time = millis() + 200;
  }

  // A repeater answered a signal probe. That one exchange measures both directions, so no
  // ping is needed, and it works for repeaters that are not in the contacts.
  // rx_snr_x4: how well we heard the answer; tx_snr_x4: how well the repeater heard us.
  void onProbeAnswer(const uint8_t* pub_key, uint8_t key_len, int8_t rx_snr_x4, int8_t tx_snr_x4) {
    if (key_len == 0) return;
    // The full pub_key is known, so store up to 3 bytes (not the path's hash size). That lets
    // the entry be told apart from another repeater sharing the same first byte — otherwise
    // a 1-byte entry is ambiguous and unpingable.
    uint8_t len = key_len < 3 ? key_len : 3;
    rememberRepeaterHash(pub_key, len);   // persist: discovery confirms identity

    int idx = -1;
    for (int i = 0; i < _signal_count; i++) {
      if (_signals[i].id == pub_key[0]) { idx = i; break; }
    }
    if (idx < 0) {
      if (_signal_count >= SIGNAL_MAX) return;
      idx = _signal_count++;
      memset(&_signals[idx], 0, sizeof(_signals[idx]));
    } else if (_signals[idx].id_len >= 2) {
      // The table is keyed by the first byte. If the entry is already known by more bytes and
      // they differ, this is another repeater: its answer must not be credited to this one.
      uint8_t n = _signals[idx].id_len < len ? _signals[idx].id_len : len;
      if (memcmp(_signals[idx].id_hash, pub_key, n) != 0) return;
    }
    SignalEntry& e = _signals[idx];
    if (len > e.id_len) setSignalHash(e, pub_key, len);
    e.rx_snr_x4 = e.has_rx ? (int8_t)((e.rx_snr_x4 * 3 + rx_snr_x4) / 4) : rx_snr_x4;   // as in onRxPacket()
    e.has_rx = true;
    e.rx_count++;
    e.tx_snr_x4 = tx_snr_x4;
    e.has_tx = true;
    e.tx_failed = false;
    e.fail_count = 0;
    e.tx_count++;
    e.last_heard = e.last_tx_time = e.last_ping_time = _signal_time = millis();
  }

  // Every received packet. path_len is the encoded byte: hash size - 1 in the top 2 bits, hops
  // in the low 6. Only a repeater that we did hear is credited with the signal.
  void onRxPath(uint8_t route_type, uint8_t payload_type, uint8_t path_len, const uint8_t* path, int16_t rssi, int8_t snr_x4) {
    uint8_t hops = path_len & 0x3F, hash_size = (path_len >> 6) + 1;
    if (hops > 0 && pathEndsWithTransmitter(route_type, payload_type)) {
      const uint8_t* last_hop = &path[(hops - 1) * hash_size];
      onRxPacket(last_hop[0], last_hop, hash_size, rssi, snr_x4);
    } else {
      onRxPacket(0, nullptr, 0, rssi, snr_x4);   // from its sender, or a relay we can't tell
    }
  }

  virtual void onRxPacket(uint8_t first_path_byte, const uint8_t* hash, uint8_t hash_len, int16_t rssi, int8_t snr_x4) {
    _probe_done = false;
    _last_rx_id = first_path_byte; _last_rx_time = millis(); _last_rx_rssi = rssi; _last_rx_snr_x4 = snr_x4;
    if (first_path_byte == 0) return;  // no known repeater

    // Find or add repeater in _signals[]
    int idx = -1;
    for (int i = 0; i < _signal_count; i++) {
      if (_signals[i].id == first_path_byte) { idx = i; break; }
    }
    if (idx < 0 && _auto_ping_pending) {
      // Don't create new entries from packets received during an active ping
      // (reply may route through a different repeater)
      return;
    } else if (idx < 0 && _signal_count < SIGNAL_MAX) {
      idx = _signal_count++;
      setSignalHash(_signals[idx], hash, hash_len);
      _signals[idx].has_tx = false;
      _signals[idx].tx_failed = false;
      _signals[idx].tx_snr_x4 = 0;
      _signals[idx].rx_snr_x4 = snr_x4;
      _signals[idx].has_rx = true;
      _signals[idx].last_heard = millis();
      _signals[idx].rx_count = 1;
      _signals[idx].tx_count = 0;
      _signals[idx].last_rtt_ms = 0;
      _signals[idx].fail_count = 0;
      _signals[idx].last_fail_time = 0;
      _signals[idx].last_ping_time = 0;
    } else if (idx < 0) {
      // Array full — evict oldest entry
      int oldest = 0;
      for (int i = 1; i < _signal_count; i++) {
        if (_signals[i].last_heard < _signals[oldest].last_heard) oldest = i;
      }
      idx = oldest;
      setSignalHash(_signals[idx], hash, hash_len);
      _signals[idx].has_tx = false;
      _signals[idx].tx_failed = false;
      _signals[idx].tx_snr_x4 = 0;
      _signals[idx].rx_snr_x4 = snr_x4;
      _signals[idx].has_rx = true;
      _signals[idx].last_heard = millis();
      _signals[idx].rx_count = 1;
      _signals[idx].tx_count = 0;
      _signals[idx].last_rtt_ms = 0;
      _signals[idx].fail_count = 0;
      _signals[idx].last_fail_time = 0;
      _signals[idx].last_ping_time = 0;
    } else {
      // Rolling average: 75% old + 25% new
      _signals[idx].rx_snr_x4 = (int8_t)((_signals[idx].rx_snr_x4 * 3 + snr_x4) / 4);
      _signals[idx].last_heard = millis();
      _signals[idx].rx_count++;
      setSignalHash(_signals[idx], hash, hash_len);  // refresh advertised hash/size
    }
    _signal_time = millis();

    // Queue auto-ping if idle and this repeater needs TX data or TX is stale
    bool ping_busy = (_auto_ping_queue_count > 0 &&
                      (_auto_ping_next < _auto_ping_queue_count || _auto_ping_pending));
    if (_auto_tx_enabled && !ping_busy && idx >= 0) {
      bool needs_tx = !_signals[idx].has_tx && !_signals[idx].tx_failed;
      // Best repeater: ping back if TX data is stale (>60s/td since last ping)
      bool tx_stale = _signals[idx].has_tx && first_path_byte == _best_ping_id &&
                      _signals[idx].last_ping_time > 0 &&
                      (millis() - _signals[idx].last_ping_time > 60000UL / _td);
      if (needs_tx || tx_stale) {
        _auto_ping_queue[0] = first_path_byte;
        _auto_ping_queue_count = 1;
        _auto_ping_next = 0;
        _auto_ping_next_time = millis() + 2000;  // 2s delay: let packet burst settle
      }
    }
  }
  virtual void onPathUpdated(const ContactInfo& contact, int16_t rssi, int8_t snr_x4) { }
  // A GRP_DATA datagram decrypted on one of our channels. `data` is only valid during the call.
  virtual void onChannelData(const mesh::GroupChannel& channel, uint16_t data_type, const uint8_t* data, size_t len) { }
  virtual void logPacket(uint8_t payload_type, uint8_t path_len, const uint8_t* path, int16_t rssi, int8_t snr_x4, uint8_t route_type = 0, uint8_t payload_len = 0) { }

  virtual void onTelemetryResponse(const ContactInfo& contact, float voltage, float temperature, float gps_lat = 0, float gps_lon = 0) { }
  virtual void onStatusResponse(const ContactInfo& contact, uint32_t uptime_secs, uint16_t batt_mv) { }
  virtual void onPingResponse(uint32_t latency_ms, float snr_there, float snr_back) { }
  // rx_snr_x4: how well we heard the node's answer; tx_snr_x4: how well it heard our request
  virtual void onDiscoverResponse(uint8_t node_type, int8_t rx_snr_x4, int8_t tx_snr_x4, int16_t rssi, uint8_t path_len, const uint8_t* pub_key, uint8_t pub_key_len) { }
  virtual void addToMsgLog(const char* origin, const char* text, bool is_sent, uint8_t path_len = 0, int channel_idx = -1, const char* contact_name = NULL, const uint8_t* path = NULL, const uint8_t* packet_hash = NULL, uint32_t expected_ack = 0, const uint8_t* contact_key = NULL) { }
  virtual void onAckReceived(uint32_t ack_hash, int16_t rssi = 0, int8_t snr_x4 = 0) { }
  virtual void updateMsgLogRetry(const char* text, const char* contact_name, const uint8_t* packet_hash, uint32_t expected_ack, const uint8_t* contact_key) { }
};
