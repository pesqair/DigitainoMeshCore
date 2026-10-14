#include "MeshWXTables.h"
#include <math.h>
#include <ctype.h>

namespace meshwx {

static const float KM_PER_DEG = 111.195f;

float distanceKm(float lat1, float lon1, float lat2, float lon2) {
  float dlon = lon2 - lon1;
  while (dlon > 180.0f) dlon -= 360.0f;
  while (dlon < -180.0f) dlon += 360.0f;
  float x = dlon * cosf((lat1 + lat2) * 0.5f * (float)M_PI / 180.0f);
  float y = lat2 - lat1;
  return sqrtf(x * x + y * y) * KM_PER_DEG;
}

// Squared distance in degrees, for ranking table entries around one position:
// the longitude scale is taken once, at the query latitude, so a scan of thousands
// of entries costs no trig per entry.
struct NearScan {
  float lat, lon, kx;
  NearScan(float la, float lo) : lat(la), lon(lo), kx(cosf(la * (float)M_PI / 180.0f)) { }
  float d2(float la, float lo) const {
    float dlon = lo - lon;
    if (dlon > 180.0f) dlon -= 360.0f;
    else if (dlon < -180.0f) dlon += 360.0f;
    float x = dlon * kx, y = la - lat;
    return x * x + y * y;
  }
};

bool stationIcao(uint16_t idx, char out[5]) {
  if (idx >= STATION_COUNT) { out[0] = 0; return false; }
  for (int i = 0; i < 4; i++) out[i] = STATION_ICAO[idx][i];
  out[4] = 0;
  return true;
}

bool stationPos(uint16_t idx, float& lat, float& lon) {
  if (idx >= STATION_COUNT) return false;
  lat = STATION_POS[idx][0] / 100.0f;
  lon = STATION_POS[idx][1] / 100.0f;
  return true;
}

int findStation(const char* icao) {
  for (uint16_t i = 0; i < STATION_COUNT; i++) {
    int k = 0;
    while (k < 4 && STATION_ICAO[i][k] && icao[k] && toupper((unsigned char)icao[k]) == STATION_ICAO[i][k]) k++;
    if ((k == 4 || STATION_ICAO[i][k] == 0) && icao[k] == 0) return i;
  }
  return -1;
}

int nearestStation(float lat, float lon, float* dist_km) {
  NearScan scan(lat, lon);
  int best = -1;
  float best_d2 = 0;
  for (uint16_t i = 0; i < STATION_COUNT; i++) {
    float d2 = scan.d2(STATION_POS[i][0] / 100.0f, STATION_POS[i][1] / 100.0f);
    if (best < 0 || d2 < best_d2) { best = i; best_d2 = d2; }
  }
  if (best >= 0 && dist_km) *dist_km = distanceKm(lat, lon, STATION_POS[best][0] / 100.0f, STATION_POS[best][1] / 100.0f);
  return best;
}

int stationNextChars(const char* code, int pos, char* out, int max) {
  if (pos < 0 || pos > 3) return 0;
  int n = 0;
  for (uint16_t i = 0; i < STATION_COUNT; i++) {
    bool match = true;
    for (int k = 0; k < pos && match; k++) {
      if (STATION_ICAO[i][k] != code[k] || code[k] == 0) match = false;
    }
    if (!match) continue;
    char c = STATION_ICAO[i][pos];
    int j = 0;
    while (j < n && out[j] < c) j++;
    if (j < n && out[j] == c) continue;   // already listed
    if (n == max) continue;
    for (int m = n; m > j; m--) out[m] = out[m - 1];
    out[j] = c;
    n++;
  }
  return n;
}

bool pointPos(uint16_t idx, float& lat, float& lon) {
  if (idx >= POINT_COUNT) return false;
  lat = POINT_POS[idx][0] / 100.0f;
  lon = POINT_POS[idx][1] / 100.0f;
  return true;
}

// The two zones (or counties) with the nearest centroids. Returns how many were found.
static int nearestTwoUgcs(float lat, float lon, bool county, Ugc out[2], float dist[2]) {
  const UgcGroup* groups = county ? COUNTY_GROUPS : ZONE_GROUPS;
  const uint16_t* nums = county ? COUNTY_NUM : ZONE_NUM;
  const uint8_t* qlat = county ? COUNTY_QLAT : ZONE_QLAT;
  const uint8_t* qlon = county ? COUNTY_QLON : ZONE_QLON;

  NearScan scan(lat, lon);
  int found = 0;
  dist[0] = dist[1] = 0;
  for (uint8_t s = 0; s < STATE_COUNT; s++) {
    const UgcGroup& g = groups[s];
    for (uint16_t k = 0; k < g.count; k++) {
      uint16_t i = g.first + k;
      float clat = (g.lat_min + qlat[i] * (float)g.lat_span / 255.0f) / 100.0f;
      float clon = (g.lon_min + qlon[i] * (float)g.lon_span / 255.0f) / 100.0f;
      float d = scan.d2(clat, clon);
      Ugc u = { s, county, nums[i] };
      if (found == 0 || d < dist[0]) {
        out[1] = out[0]; dist[1] = dist[0];
        out[0] = u; dist[0] = d;
        if (found < 2) found++;
      } else if (found == 1 || d < dist[1]) {
        out[1] = u; dist[1] = d;
        found = 2;
      }
    }
  }
  for (int i = 0; i < found; i++) dist[i] = sqrtf(dist[i]) * KM_PER_DEG;
  return found;
}

bool nearestUgc(float lat, float lon, bool county, Ugc& out, float* dist_km) {
  Ugc two[2];
  float dist[2];
  if (nearestTwoUgcs(lat, lon, county, two, dist) == 0) return false;
  out = two[0];
  if (dist_km) *dist_km = dist[0];
  return true;
}

int nearbyUgcs(float lat, float lon, bool county, Ugc out[2]) {
  float dist[2];
  int n = nearestTwoUgcs(lat, lon, county, out, dist);
  if (n == 2) {
    float slack = dist[0] * 0.3f;
    if (slack < 5.0f) slack = 5.0f;
    if (dist[1] - dist[0] > slack) n = 1;
  }
  return n;
}

void formatUgc(const Ugc& u, char out[7]) {
  const char* st = stateCode(u.state);
  out[0] = st[0];
  out[1] = st[1];
  out[2] = u.county ? 'C' : 'Z';
  unsigned n = u.num % 1000;
  out[3] = '0' + n / 100;
  out[4] = '0' + (n / 10) % 10;
  out[5] = '0' + n % 10;
  out[6] = 0;
}

const char* stateCode(uint8_t idx) {
  return idx < STATE_COUNT ? STATE_CODE[idx] : "??";
}

const char* officeCode(uint8_t idx) {
  return idx < OFFICE_COUNT ? OFFICE_CODE[idx] : "???";
}

const char* eventShortName(uint8_t ev) {
  return (ev >= 1 && ev <= EVENT_COUNT) ? EVENT_SHORT[ev] : "WX EVENT";
}

char eventSignificance(uint8_t ev) {
  return (ev >= 1 && ev <= EVENT_COUNT) ? EVENT_SIG[ev] : '?';
}

}  // namespace meshwx
