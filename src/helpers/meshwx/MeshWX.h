#pragma once

#include <stdint.h>
#include <stddef.h>

// MeshWX v5: weather datagrams from a WX- bot, sent as GRP_DATA (data_type 0xFF10)
// on the #meshwx hashtag channel. Ported from the reference codec
// (meshcore_weather/protocol/v5.py); see docs/MeshWX_v5_Spec.md in the meshwx repo.
//
// Every decoder is allocation-free, reads little-endian, and tolerates trailing
// bytes (the spec forbids rejecting a longer message). They return false only
// when the message is too short for what its own counts say.

namespace meshwx {

static const uint16_t DATA_TYPE = 0xFF10;
static const int MAX_DATA = 165;        // what a decoder must accept
static const int HEADER_SIZE = 4;
static const uint16_t BOT_ANY = 0xFFFF; // Request addressed to any bot

enum MsgType : uint8_t {
  TYPE_WARNING = 1,
  TYPE_CANCEL = 2,
  TYPE_DIGEST = 3,
  TYPE_OBS = 4,
  TYPE_FORECAST = 5,
  TYPE_TEXT = 6,
  TYPE_NOT_AVAILABLE = 7,
  TYPE_COVERAGE = 8,
  TYPE_REQUEST = 9,
};

// Not-available reasons (spec 8.3).
enum : uint8_t {
  REASON_NO_DATA = 0,
  REASON_UNKNOWN_LOCATION = 1,
  REASON_UNSUPPORTED = 2,
  REASON_BOT_ERROR = 3,
  REASON_RATE_LIMITED = 4,
};

static const int8_t TEMP_UNKNOWN = -128;     // observation temperatures
static const uint8_t U8_UNKNOWN = 255;
static const int8_t FC_TEMP_UNKNOWN = 127;   // forecast temperatures
static const uint16_t POINT_NONE = 0xFFFF;   // forecast for a place with no bundled point
static const uint8_t SKY_OTHER = 15;

struct Header {
  uint8_t seq;
  uint16_t bot;    // first two bytes of the bot's public key, little-endian
  uint8_t type;
  uint8_t flags;
};
bool decodeHeader(const uint8_t* d, size_t len, Header& h);

// ---- Type 4: observations ----
struct ObsStation {
  uint16_t station;      // index into the station table
  int8_t temp_f;         // TEMP_UNKNOWN when missing
  int8_t dewpoint_f;     // TEMP_UNKNOWN when missing
  uint8_t wind_dir;      // 16-point compass nibble (0 N, 4 E, 8 S, 12 W)
  uint8_t sky;           // sky code, SKY_OTHER = other/none
  uint8_t wind_mph;      // U8_UNKNOWN when missing
  uint8_t gust_mph;      // 0 = no gust
  uint8_t vis_mi;        // whole miles, 0 = under 1 mi, U8_UNKNOWN when missing
  uint8_t pressure;      // inHg = 29.00 + v/100, U8_UNKNOWN when missing
  uint8_t humidity;      // percent, U8_UNKNOWN when missing
  int8_t feels_delta_f;  // feels-like minus temp
  int16_t age_min;       // report is this much older than the batch time; -1 = not sent
};
static const int MAX_OBS_STATIONS = 14;
struct Obs {
  uint32_t ts_min;       // Unix minutes of the newest report
  uint8_t count;
  ObsStation st[MAX_OBS_STATIONS];
};
bool decodeObs(const uint8_t* d, size_t len, Obs& out);

// ---- Type 5: forecast ----
struct ForecastPeriod {
  int8_t high_f;   // FC_TEMP_UNKNOWN when missing
  int8_t low_f;    // FC_TEMP_UNKNOWN when missing
  uint8_t pop;     // percent, U8_UNKNOWN when not given
  uint8_t cond;    // low nibble sky; bit4 thunder, bit5 wintry, bit6 windy, bit7 fog
  uint8_t wind;    // high nibble compass, low nibble speed/5 mph
};
static const int MAX_FC_PERIODS = 14;
struct Forecast {
  uint16_t point;      // index into the PFM point table, or POINT_NONE
  uint32_t issued_min; // Unix minutes
  uint8_t first;       // half-day period id of the first entry (even = day)
  uint8_t count;
  ForecastPeriod p[MAX_FC_PERIODS];
};
bool decodeForecast(const uint8_t* d, size_t len, Forecast& out);

// ---- Type 1: warning, watch or advisory ----
struct AreaRun {
  uint8_t state;   // index into the state table
  bool county;     // false = public forecast zone
  uint16_t start;
  uint8_t run;     // covers start .. start+run-1
};
static const int MAX_POLYGON = 30;
static const int MAX_RUNS = 30;
struct Warning {
  uint8_t flags;
  uint8_t event;         // protocol.json events code
  uint8_t office;
  uint16_t etn;
  uint32_t expires_min;
  uint8_t tags;          // bits 7-6 tornado, 5-4 flood source, 3-2 flood damage
  uint8_t hail_qin;      // quarter inches, 0 = none
  uint8_t wind_mph;      // 0 = none
  uint32_t issued_min;   // 0 when not sent
  uint32_t begins_min;   // 0 when the product is in effect from issuance
  uint8_t poly_n;
  int32_t poly_lat[MAX_POLYGON];  // degrees x 10000
  int32_t poly_lon[MAX_POLYGON];
  uint8_t run_n;
  AreaRun runs[MAX_RUNS];

  uint8_t tornadoTag() const { return (tags >> 6) & 0x03; }      // 0 none, 1 possible, 2 radar, 3 observed
  uint8_t floodDamageTag() const { return (tags >> 2) & 0x03; }  // 0 none, 1 considerable, 2 catastrophic
};
bool decodeWarning(const uint8_t* d, size_t len, Warning& out);

// True when the point (degrees x 10000) is inside the warning's polygon.
bool polygonContains(const Warning& w, int32_t lat_e4, int32_t lon_e4);
// True when one of the warning's area runs covers that zone or county.
bool runsContain(const Warning& w, uint8_t state, bool county, uint16_t num);

// ---- Type 2: cancel ----
struct Cancel {
  uint8_t event, office;
  uint16_t etn;
  uint8_t reason;  // 0 cancelled, 1 expired early, 2 upgraded
};
bool decodeCancel(const uint8_t* d, size_t len, Cancel& out);

// ---- Type 3: digest of active warnings in the bot's coverage ----
struct DigestEntry {
  uint8_t event, office;
  uint16_t etn;
  uint32_t expires_min;
};
static const int MAX_DIGEST = 25;
struct Digest {
  uint32_t now_min;
  uint8_t feed_health;
  uint8_t count;
  DigestEntry e[MAX_DIGEST];
};
bool decodeDigest(const uint8_t* d, size_t len, Digest& out);

// ---- Type 7: not available ----
struct NotAvailable {
  char letter;     // first letter of the request it answers ('o', 'f', 'w', ...)
  uint8_t reason;
};
bool decodeNotAvailable(const uint8_t* d, size_t len, NotAvailable& out);

// ---- Type 9: request (the only message an app sends) ----
static const int REQUEST_SENDER_BYTES = 6;
static const int MAX_REQUEST_TEXT = 40;
// Writes a Request datagram for `text` (starting with '>') into out. `ts` is the
// sender's Unix seconds, repeated unchanged on a resend. Returns the length, or -1.
int encodeRequest(uint8_t* out, size_t out_len, uint8_t seq, uint16_t bot,
                  const uint8_t sender[REQUEST_SENDER_BYTES], uint32_t ts, const char* text);

// Display helpers.
const char* compassLabel(uint8_t nibble);   // "N", "NNE", ...
const char* skyLabel(uint8_t sky);          // "Clear", "Broken", ... ("" for other)
const char* skyShort(uint8_t sky);          // 4-char form: "Clr", "Bkn", ...

}  // namespace meshwx
