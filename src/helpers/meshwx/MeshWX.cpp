#include "MeshWX.h"
#include <string.h>

namespace meshwx {

static uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t* p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static int32_t rdi24(const uint8_t* p) {
  int32_t v = (int32_t)p[0] | ((int32_t)p[1] << 8) | ((int32_t)p[2] << 16);
  return (v & 0x800000) ? v - 0x1000000 : v;
}

bool decodeHeader(const uint8_t* d, size_t len, Header& h) {
  if (len < (size_t)HEADER_SIZE) return false;
  h.seq = d[0];
  h.bot = rd16(&d[1]);
  h.type = d[3] >> 4;
  h.flags = d[3] & 0x0F;
  return true;
}

bool decodeObs(const uint8_t* d, size_t len, Obs& out) {
  if (len < 9) return false;
  uint8_t flags = d[3] & 0x0F;
  out.ts_min = rd32(&d[4]);
  uint8_t n = d[8];
  if (n > MAX_OBS_STATIONS) return false;
  if (len < 9 + 11 * (size_t)n) return false;
  const uint8_t* ages = NULL;
  if (flags & 0x01) {   // revision 5: one age nibble per station after the records
    if (len < 9 + 11 * (size_t)n + (n + 1) / 2) return false;
    ages = &d[9 + 11 * n];
  }
  out.count = n;
  const uint8_t* r = &d[9];
  for (int i = 0; i < n; i++, r += 11) {
    ObsStation& s = out.st[i];
    s.station = rd16(r);
    s.temp_f = (int8_t)r[2];
    s.dewpoint_f = (int8_t)r[3];
    s.wind_dir = r[4] >> 4;
    s.sky = r[4] & 0x0F;
    s.wind_mph = r[5];
    s.gust_mph = r[6];
    s.vis_mi = r[7];
    s.pressure = r[8];
    s.humidity = r[9];
    s.feels_delta_f = (int8_t)r[10];
    if (ages) {
      uint8_t b = ages[i / 2];
      s.age_min = (int16_t)(((i & 1) ? (b >> 4) : (b & 0x0F)) * 10);
    } else {
      s.age_min = -1;
    }
  }
  return true;
}

bool decodeForecast(const uint8_t* d, size_t len, Forecast& out) {
  if (len < 12) return false;
  out.point = rd16(&d[4]);
  out.issued_min = rd32(&d[6]);
  out.first = d[10];
  uint8_t n = d[11];
  if (n > MAX_FC_PERIODS) return false;
  if (len < 12 + 5 * (size_t)n) return false;
  out.count = n;
  const uint8_t* r = &d[12];
  for (int i = 0; i < n; i++, r += 5) {
    out.p[i].high_f = (int8_t)r[0];
    out.p[i].low_f = (int8_t)r[1];
    out.p[i].pop = r[2];
    out.p[i].cond = r[3];
    out.p[i].wind = r[4];
  }
  return true;
}

bool decodeWarning(const uint8_t* d, size_t len, Warning& out) {
  if (len < 15) return false;
  out.flags = d[3] & 0x0F;
  out.event = d[4];
  out.office = d[5];
  out.etn = rd16(&d[6]);
  out.expires_min = rd32(&d[8]);
  out.tags = d[12];
  out.hail_qin = d[13];
  out.wind_mph = d[14];
  out.issued_min = 0;
  out.begins_min = 0;
  out.poly_n = 0;
  out.run_n = 0;

  size_t off = 15;
  if (out.tags & 0x02) {   // polygon follows
    if (len < off + 1) return false;
    uint8_t n = d[off++];
    if (n < 1 || n > MAX_POLYGON) return false;
    if (len < off + 6 + 4 * (size_t)(n - 1)) return false;
    int32_t lat = rdi24(&d[off]);
    int32_t lon = rdi24(&d[off + 3]);
    off += 6;
    out.poly_lat[0] = lat;
    out.poly_lon[0] = lon;
    for (int i = 1; i < n; i++, off += 4) {
      lat += (int16_t)rd16(&d[off]) * 10;      // deltas are 0.001 degree
      lon += (int16_t)rd16(&d[off + 2]) * 10;
      out.poly_lat[i] = lat;
      out.poly_lon[i] = lon;
    }
    out.poly_n = n;
  }
  if (out.tags & 0x01) {   // area runs follow
    if (len < off + 1) return false;
    uint8_t k = d[off++];
    if (k > MAX_RUNS) return false;
    if (len < off + 4 * (size_t)k) return false;
    for (int i = 0; i < k; i++, off += 4) {
      out.runs[i].state = d[off] & 0x7F;
      out.runs[i].county = (d[off] & 0x80) != 0;
      out.runs[i].start = rd16(&d[off + 1]);
      out.runs[i].run = d[off + 3];
    }
    out.run_n = k;
  }
  if (out.flags & 0x02) {   // revision 5: issue time, as minutes before expiry
    if (len < off + 2) return false;
    uint16_t issued_before = rd16(&d[off]);
    out.issued_min = out.expires_min - issued_before;
    off += 2;
    if (len >= off + 2) {   // revision 12: start, found by length
      uint16_t begins_before = rd16(&d[off]);
      if (begins_before > 0 && begins_before < issued_before) {
        out.begins_min = out.expires_min - begins_before;
      }
    }
  }
  return true;
}

bool polygonContains(const Warning& w, int32_t lat_e4, int32_t lon_e4) {
  if (w.poly_n < 3) return false;
  bool inside = false;
  for (int i = 0, j = w.poly_n - 1; i < w.poly_n; j = i++) {
    int64_t yi = w.poly_lat[i], yj = w.poly_lat[j];
    int64_t xi = w.poly_lon[i], xj = w.poly_lon[j];
    if ((yi > lat_e4) != (yj > lat_e4)) {
      // x where the edge crosses this latitude, compared without division
      int64_t lhs = (int64_t)(lon_e4 - xi) * (yj - yi);
      int64_t rhs = (xj - xi) * (int64_t)(lat_e4 - yi);
      if ((yj - yi) > 0 ? lhs < rhs : lhs > rhs) inside = !inside;
    }
  }
  return inside;
}

bool runsContain(const Warning& w, uint8_t state, bool county, uint16_t num) {
  for (int i = 0; i < w.run_n; i++) {
    const AreaRun& r = w.runs[i];
    if (r.state == state && r.county == county && num >= r.start && num < r.start + r.run) return true;
  }
  return false;
}

bool decodeCancel(const uint8_t* d, size_t len, Cancel& out) {
  if (len < 8) return false;
  out.reason = d[3] & 0x0F;   // the whole flags nibble is the reason
  out.event = d[4];
  out.office = d[5];
  out.etn = rd16(&d[6]);
  return true;
}

bool decodeDigest(const uint8_t* d, size_t len, Digest& out) {
  if (len < 10) return false;
  out.now_min = rd32(&d[4]);
  out.feed_health = d[8];
  uint8_t n = d[9];
  if (n > MAX_DIGEST) return false;
  if (len < 10 + 6 * (size_t)n) return false;
  out.count = n;
  const uint8_t* r = &d[10];
  for (int i = 0; i < n; i++, r += 6) {
    out.e[i].event = r[0];
    out.e[i].office = r[1];
    out.e[i].etn = rd16(&r[2]);
    out.e[i].expires_min = out.now_min + rd16(&r[4]);
  }
  return true;
}

bool decodeNotAvailable(const uint8_t* d, size_t len, NotAvailable& out) {
  if (len < 6) return false;
  out.letter = (char)d[4];
  out.reason = d[5];
  return true;
}

int encodeRequest(uint8_t* out, size_t out_len, uint8_t seq, uint16_t bot,
                  const uint8_t sender[REQUEST_SENDER_BYTES], uint32_t ts, const char* text) {
  size_t tlen = strlen(text);
  if (tlen < 1 || tlen > (size_t)MAX_REQUEST_TEXT || text[0] != '>') return -1;
  size_t total = HEADER_SIZE + REQUEST_SENDER_BYTES + 4 + tlen;
  if (total > out_len) return -1;
  out[0] = seq;
  out[1] = bot & 0xFF;
  out[2] = bot >> 8;
  out[3] = TYPE_REQUEST << 4;   // flags reserved, 0
  memcpy(&out[4], sender, REQUEST_SENDER_BYTES);
  out[10] = ts & 0xFF;
  out[11] = (ts >> 8) & 0xFF;
  out[12] = (ts >> 16) & 0xFF;
  out[13] = (ts >> 24) & 0xFF;
  memcpy(&out[14], text, tlen);
  return (int)total;
}

const char* compassLabel(uint8_t nibble) {
  static const char* const labels[16] = {
    "N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE",
    "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW",
  };
  return labels[nibble & 0x0F];
}

const char* skyLabel(uint8_t sky) {
  static const char* const labels[16] = {
    "Clear", "Few clouds", "Scattered", "Broken", "Overcast", "Fog", "Smoke", "Haze",
    "Rain", "Snow", "T-storm", "Drizzle", "Mist", "Squall", "Dust", "",
  };
  return labels[sky & 0x0F];
}

const char* skyShort(uint8_t sky) {
  static const char* const labels[16] = {
    "Clr", "Few", "Sct", "Bkn", "Ovc", "Fog", "Smk", "Haze",
    "Rain", "Snow", "Tstm", "Drzl", "Mist", "Sqal", "Dust", "",
  };
  return labels[sky & 0x0F];
}

}  // namespace meshwx
