#include "NodeList.h"

#include <stdio.h>

using namespace uikit;

// ---- Rows ----

void formatNodeAge(char* buf, size_t n, uint32_t age_s) {
  if (age_s == NODE_AGE_UNKNOWN) snprintf(buf, n, "--");
  else formatAge(buf, n, age_s);
}

void formatNodeRow(const NodeRow& r, char* text, size_t text_n, char* right, size_t right_n) {
  const char* star = r.favourite ? "*" : "";
  const char* name = r.name ? r.name : "";
  if (r.type == NODE_PERSON) snprintf(text, text_n, "%s%s", star, name);
  else snprintf(text, text_n, "%02X %s%s", (unsigned)r.id, star, name);

  char hops[5], kind[6], age[4];
  if (r.hops < 0) snprintf(hops, sizeof(hops), "?");
  else if (r.hops == 0) snprintf(hops, sizeof(hops), "D");
  else snprintf(hops, sizeof(hops), "%d", r.hops);

  if (r.type == NODE_REPEATER) snprintf(kind, sizeof(kind), "R%s", hops);
  else if (r.type == NODE_ROOM) snprintf(kind, sizeof(kind), "Rm");
  else if (r.type == NODE_SENSOR) snprintf(kind, sizeof(kind), "S");
  else snprintf(kind, sizeof(kind), "%s", hops);

  formatNodeAge(age, sizeof(age), r.age_s);
  snprintf(right, right_n, "%s %3s", kind, age);
}

bool nodeRanksAbove(bool a_favourite, uint32_t a_heard, bool b_favourite, uint32_t b_heard) {
  if (a_favourite != b_favourite) return a_favourite;
  return a_heard > b_heard;
}

int nodesBest(uint16_t* out, int max, int n, NodeFilter filter, bool (*get)(void* ctx, int i, NodeRank& r), void* ctx) {
  NodeRank r, other;
  int count = 0;
  for (int i = 0; i < n; i++) {
    if (!get(ctx, i, r) || !nodeMatches(r.type, filter)) continue;
    int at = 0, end = count;   // after the ones it does not rank above
    while (at < end) {
      int mid = (at + end) / 2;
      if (!get(ctx, out[mid], other)) return count;
      if (nodeRanksAbove(r.favourite, r.heard, other.favourite, other.heard)) end = mid;
      else at = mid + 1;
    }
    if (at >= max) continue;
    if (count < max) count++;
    memmove(&out[at + 1], &out[at], (count - 1 - at) * sizeof(out[0]));
    out[at] = i;
  }
  return count;
}

// ---- Selection ----

int nodeFind(const NodeKeys& keys, const uint8_t* key) {
  for (uint8_t i = 0; i < keys.count; i++) {
    const uint8_t* k = keys.at(keys.ctx, i);
    if (k && memcmp(k, key, NODE_KEY_LEN) == 0) return i;
  }
  return -1;
}

static void rememberSelected(NodeSelection& s, const NodeKeys& keys) {
  const uint8_t* k = keys.count > 0 ? keys.at(keys.ctx, s.list.sel) : NULL;
  s.has_key = k != NULL;
  if (k) memcpy(s.key, k, NODE_KEY_LEN);
}

bool nodeSync(NodeSelection& s, const NodeKeys& keys) {
  bool had_key = s.has_key;
  int i = had_key ? nodeFind(keys, s.key) : -1;
  if (i >= 0) s.list.sel = i;
  listClamp(s.list, keys.count, LIST_ROWS);
  rememberSelected(s, keys);
  return had_key ? i >= 0 : !s.has_key;
}

NodeResult nodeListKey(NodeSelection& s, const NodeKeys& keys, char key) {
  bool same = nodeSync(s, keys);
  if (listKey(s.list, key, LIST_ROWS)) {
    rememberSelected(s, keys);
    return NODES_NONE;
  }
  uint8_t k = (uint8_t)key;
  if (k == KEY_CANCEL) return NODES_EXIT;
  // Not if the node vanished just before the press: it was not meant for its successor
  if (k == KEY_ENTER && same && keys.count > 0) return NODES_OPEN;
  return NODES_NONE;
}

// ---- Contacts ----

// At most 14 characters fit beside "12/64"
static const struct { const char *title, *empty; } FILTERS[NODE_FILTERS] = {
  { "<All contacts>", "No contacts" },
  { "<People>",       "No people" },
  { "<Repeaters>",    "No repeaters" },
};

bool nodeMatches(NodeType type, NodeFilter filter) {
  if (filter == NODES_PEOPLE) return type == NODE_PERSON;
  if (filter == NODES_REPEATERS) return type == NODE_REPEATER;
  return true;
}

void renderContacts(DisplayDriver& d, const NodeSelection& s, NodeFilter filter, const ListSource& src) {
  uint8_t f = filter < NODE_FILTERS ? filter : NODES_ALL;
  drawListScreen(d, FILTERS[f].title, NULL, src, s.list, FILTERS[f].empty);
}

NodeResult contactsKey(NodeSelection& s, NodeFilter& filter, const NodeKeys& keys, char key) {
  uint8_t k = (uint8_t)key;
  if (k == KEY_LEFT || k == KEY_RIGHT) {
    filter = (NodeFilter)((filter + (k == KEY_RIGHT ? 1 : NODE_FILTERS - 1)) % NODE_FILTERS);
    memset(&s, 0, sizeof(s));
    return NODES_FILTER;
  }
  return nodeListKey(s, keys, key);
}

// ---- Nearby scan ----

static const uint8_t* nearbyKeyAt(void* ctx, uint8_t row) {
  return row == 0 ? NULL : ((const NearbyModel*)ctx)->rows[row - 1].key;
}

static NodeKeys nearbyKeys(const NearbyModel& m) {
  return { (uint8_t)(m.count + 1), nearbyKeyAt, (void*)&m };
}

static void nearbyRow(void* ctx, uint8_t i, char* text, size_t text_n, char* right, size_t right_n) {
  const NearbyModel& m = *(const NearbyModel*)ctx;
  if (i == 0) {
    snprintf(text, text_n, "%s", m.state == SCAN_RUNNING ? "Scanning..." : m.state == SCAN_DONE ? "Scan again" : "Scan");
    return;
  }
  const NearbyRow& r = m.rows[i - 1];
  snprintf(text, text_n, "%02X %s", (unsigned)r.key[0], r.name && r.name[0] ? r.name : "unknown");
  snprintf(right, right_n, "%.1f", r.snr_x4 / 4.0f);
}

bool nearbySync(NodeSelection& s, const NearbyModel& m) { return nodeSync(s, nearbyKeys(m)); }

void renderNearby(DisplayDriver& d, const NodeSelection& state, const NearbyModel& m) {
  NodeSelection s = state;
  nearbySync(s, m);

  char right[12] = "";
  if (m.count > 0 && s.list.sel == 0) snprintf(right, sizeof(right), "%u found", (unsigned)m.count);
  else if (m.count > 0) snprintf(right, sizeof(right), "%u/%u", (unsigned)s.list.sel, (unsigned)m.count);
  ListSource src = { (uint8_t)(m.count + 1), nearbyRow, (void*)&m };
  drawListScreen(d, "Nearby scan", right, src, s.list, NULL);
  if (m.count > 0) return;

  const int mid = SCREEN_W / 2, y = LIST_Y + 2 * LIST_ROW_H - 2;
  if (m.state == SCAN_NEVER) {
    d.drawTextCentered(mid, y, "Finds repeaters and");
    d.drawTextCentered(mid, y + LIST_ROW_H, "sensors in range");
  } else {
    d.drawTextCentered(mid, y + LIST_ROW_H / 2, m.state == SCAN_RUNNING ? "Nothing yet" : "No results");
  }
}

NodeResult nearbyKey(NodeSelection& s, const NearbyModel& m, char key) {
  NodeResult r = nodeListKey(s, nearbyKeys(m), key);
  if (r != NODES_OPEN || s.list.sel > 0) return r;
  return m.state == SCAN_RUNNING ? NODES_NONE : NODES_SCAN;
}
