#pragma once

#if MESHWX_WEATHER

#include <Arduino.h>
#include <Mesh.h>
#include <helpers/meshwx/MeshWX.h>
#include <helpers/meshwx/MeshWXTables.h>
#include <helpers/CompanionNodePrefs.h>

// On-device MeshWX client. Listens to the #meshwx channel and keeps the latest
// observation, forecast and warnings for wherever the device is (its GPS position,
// else its saved one), and asks a WX- bot for fresh data when the user wants it.
//
// It follows the app rules of the MeshWX spec (section 13): it never polls, spaces
// requests 5 s apart, waits 10 s for an answer and resends the same bytes once.
class MeshWXClient {
public:
  struct ObsState {
    bool valid;
    uint16_t bot;
    uint32_t report_min;       // Unix minutes of this station's own report
    meshwx::ObsStation st;
  };
  struct ForecastState {
    bool valid;
    bool has_loc;              // lat/lon below are known
    uint16_t bot;
    float lat, lon;            // the point's position, or where we asked for it
    meshwx::Forecast fc;
  };
  static const int MAX_WARNINGS = 8;
  struct WarnSlot {
    uint8_t len;               // 0 = free
    uint8_t event, office;
    uint16_t etn;
    uint16_t bot;
    uint32_t expires_min;      // kept current from digests
    bool via_request;          // came from a >w answer, not the bot's coverage broadcast
    bool affects;              // covers our position (polygon or zone/county)
    bool alerted;
    uint8_t data[meshwx::MAX_DATA];
  };
  struct BotInfo {
    uint16_t id;
    unsigned long heard_ms;
    char name[16];             // "WX-AUS" once found among the contacts
  };
  enum RefreshResult : uint8_t {
    REFRESH_STARTED, REFRESH_BUSY, REFRESH_NO_CHANNEL, REFRESH_NO_CLOCK, REFRESH_FRESH
  };

  void begin(NodePrefs* prefs);
  void loop();
  void onChannelData(const mesh::GroupChannel& ch, uint16_t data_type, const uint8_t* data, size_t len);

  // Changes whenever anything shown on the weather page changes.
  uint32_t revision() const { return _revision; }

  // ---- channel and clock ----
  bool hasChannel();
  bool addChannel();
  bool timeValid() const;
  uint32_t nowMin() const;

  // ---- position ----
  // Where the weather is for: the GPS position (else the saved one), or a station
  // picked on the device.
  bool hasLocation() const { return _loc_valid; }
  bool locationFromGps() const;
  bool fixedStation() const;               // using the picked station rather than GPS
  uint16_t pickedStation() const { return _prefs->wx_station; }
  void setFixedStation(bool on);           // switch between GPS and the picked station
  void pickStation(uint16_t idx);          // pick a station and use it
  float lat() const { return _loc_lat; }
  float lon() const { return _loc_lon; }
  int nearestStationIdx() const { return _near_station; }
  int zoneCount() const { return _zone_n; }
  const meshwx::Ugc& zone(int i) const { return _zones[i]; }
  int countyCount() const { return _county_n; }
  const meshwx::Ugc& county(int i) const { return _counties[i]; }

  // ---- data ----
  const ObsState& obs() const { return _obs; }
  const ForecastState& forecast() const { return _fc; }
  float obsDistanceKm() const;        // -1 when unknown
  float forecastDistanceKm() const;   // -1 when unknown
  // Indices of the stored warnings, the ones covering us first, then by severity and
  // expiry. Returns the count; with mine_only, only those covering us.
  int listWarnings(uint8_t out[MAX_WARNINGS], bool mine_only) const;
  const WarnSlot& warnSlot(int i) const { return _warn[i]; }
  bool decodeWarnSlot(int i, meshwx::Warning& out) const;

  // ---- bots ----
  uint16_t activeBot() const;   // the bot requests go to; meshwx::BOT_ANY when none is known
  int botCount() const { return _bot_n; }
  const BotInfo& botAt(int i) const { return _bots[i]; }
  void botLabel(uint16_t id, char* out, size_t n) const;   // "WX-AUS" or "bot 4C7A"

  // ---- settings (saved in prefs) ----
  uint16_t botPref() const { return _prefs->wx_bot; }
  void cycleBotPref();          // Auto -> each heard bot -> Auto
  uint8_t alertsPref() const { return _prefs->wx_alerts; }
  void cycleAlertsPref();

  // ---- requests ----
  RefreshResult refresh();
  bool busy() const { return _req_active; }
  void progress(char* out, size_t n) const;
  bool takeResult(char* out, size_t n);
  unsigned long lastWarnRefreshMs() const { return _warn_refresh_ms; }

  // A new warning (or watch) covering us, once per identity. level: 2 warning, 1 watch.
  bool takeAlert(char* out, size_t n, uint8_t& level);

private:
  enum ReqStatus : uint8_t { RQ_QUEUED, RQ_SENT, RQ_OK, RQ_NOT_AVAIL, RQ_NO_ANSWER };
  struct Req {
    char text[28];
    bool has_ugc;              // ">w" for this zone or county
    meshwx::Ugc ugc;
    uint8_t seq;
    uint32_t ts;
    uint8_t attempts;
    uint8_t status;
    uint8_t reason;
    unsigned long sent_ms;
  };
  static const int MAX_REQS = 4;

  NodePrefs* _prefs = NULL;
  uint8_t _key[16];                // #meshwx channel secret
  uint32_t _revision = 0;

  // dedupe of (bot, seq)
  struct Seen { uint16_t bot; uint8_t seq; unsigned long ms; };
  Seen _seen[16];
  uint8_t _seen_next = 0;

  bool _loc_valid = false;
  float _loc_lat = 0, _loc_lon = 0;
  int _near_station = -1;
  meshwx::Ugc _zones[2], _counties[2];
  int _zone_n = 0, _county_n = 0;
  unsigned long _next_loc_check = 0;

  ObsState _obs;
  ForecastState _fc;
  unsigned long _obs_rx_ms = 0, _fc_rx_ms = 0;   // 0 = not received since boot
  WarnSlot _warn[MAX_WARNINGS];
  unsigned long _warn_refresh_ms = 0;

  BotInfo _bots[4];
  int _bot_n = 0;
  unsigned long _next_name_lookup = 0;

  Req _req[MAX_REQS];
  int _req_n = 0;
  bool _req_active = false;
  uint16_t _req_bot = meshwx::BOT_ANY;
  uint8_t _req_seq = 0;
  unsigned long _req_last_tx = 0;
  float _req_lat = 0, _req_lon = 0;
  bool _req_has_loc = false;
  int _req_station = -1;           // what ">o" asked for
  // The zones/counties our ">w" asked about, and until when an answer may still come
  // in: an answer is up to six warnings, one packet each.
  meshwx::Ugc _wq_ugc[2];
  int _wq_n = 0;
  unsigned long _wq_until = 0;
  char _result[32];
  bool _result_ready = false;

  struct PendingAlert { char text[24]; uint8_t level; };
  PendingAlert _alerts[3];
  int _alert_n = 0;

  bool _dirty = false;
  unsigned long _next_save = 0;
  unsigned long _next_sweep = 0;

  // scratch for decoding, kept off the stack
  union {
    meshwx::Obs obs;
    meshwx::Forecast fc;
    meshwx::Warning w;
    meshwx::Digest dg;
  } _scratch;

  bool isWxChannel(const mesh::GroupChannel& ch) const;
  bool seenBefore(uint16_t bot, uint8_t seq);
  void noteBot(uint16_t id);
  void lookupBotNames();
  bool fromRequestedBot(uint16_t bot) const;
  Req* pendingReq(char letter);

  void handleObs(const meshwx::Header& h, const uint8_t* d, size_t len);
  void handleForecast(const meshwx::Header& h, const uint8_t* d, size_t len);
  void handleWarning(const meshwx::Header& h, const uint8_t* d, size_t len);
  void handleCancel(const uint8_t* d, size_t len);
  void handleDigest(const meshwx::Header& h, const uint8_t* d, size_t len);
  void handleNotAvailable(const meshwx::Header& h, const uint8_t* d, size_t len);

  void updateLocation(bool force);
  void dropFarData();
  Req& newReq();
  bool warningCoversUs(const meshwx::Warning& w) const;
  void reevaluateWarnings();
  bool queueAlert(const WarnSlot& s);
  void sweepExpired();
  void removeWarning(int i);

  void runRequests(unsigned long now);
  bool transmit(Req& r);
  void finishRequests();

  void changed() { _revision++; _dirty = true; }
  void load();
  void save();
};

#endif  // MESHWX_WEATHER
