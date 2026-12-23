#pragma once

// Lists of nodes: Contacts, Nearby scan and Recently heard. They are drawn with
// uikit::drawListScreen; this is what the three have in common. Pure.

#include "UIKit.h"

// Same values as ADV_TYPE_*
enum NodeType : uint8_t { NODE_UNKNOWN, NODE_PERSON, NODE_REPEATER, NODE_ROOM, NODE_SENSOR };

static const uint8_t NODE_KEY_LEN = 6;                // start of the public key
static const uint32_t NODE_AGE_UNKNOWN = UINT32_MAX;  // clock not set, or never heard
static const int8_t NODE_HOPS_UNKNOWN = -1;

// ---- Rows ----

struct NodeRow {
  NodeType type;
  uint8_t id;           // first byte of the public key; not shown for people
  bool favourite;       // "*"
  const char* name;     // through translateUTF8ToBlocks
  int8_t hops;          // 0: direct, or NODE_HOPS_UNKNOWN
  uint32_t age_s;
};

// "*Ana" with "D 12m"; "AB Hilltop" with "R2  5m". The right-hand text is at most 7 characters:
//   R2 RD R?  repeater, with hops    2 D ?  person, with hops    Rm  room    S  sensor
void formatNodeRow(const NodeRow& r, char* text, size_t text_n, char* right, size_t right_n);
// formatAge(), or "--" for NODE_AGE_UNKNOWN
void formatNodeAge(char* buf, size_t n, uint32_t age_s);

// Order of Contacts: favourites first, then the most recently heard. True if a comes
// before b; equal ones keep their order. heard: a time, 0 = never.
bool nodeRanksAbove(bool a_favourite, uint32_t a_heard, bool b_favourite, uint32_t b_heard);

// ---- Selection ----

// What is in each row, as a public key of at least NODE_KEY_LEN bytes; NULL for a row that
// is not a node ("Scan"). The pointer only has to be valid until the next call.
struct NodeKeys {
  uint8_t count;
  const uint8_t* (*at)(void* ctx, uint8_t row);
  void* ctx;
};

struct NodeSelection {   // zero it to open a list
  uikit::ListState list;
  bool has_key;
  uint8_t key[NODE_KEY_LEN];
};

enum NodeResult : uint8_t { NODES_NONE, NODES_OPEN, NODES_FILTER, NODES_SCAN, NODES_EXIT };

int nodeFind(const NodeKeys& keys, const uint8_t* key);   // row, or -1
// Moves the selection to where the selected node is now; if it is gone, the selection
// stays at the same position. Call it before drawing; the key handlers do it themselves.
// False if something else is selected than before.
bool nodeSync(NodeSelection& s, const NodeKeys& keys);
// Up/Down, Enter (NODES_OPEN: row s.list.sel) and Back. For Recently heard.
NodeResult nodeListKey(NodeSelection& s, const NodeKeys& keys, char key);

// ---- Contacts ----

enum NodeFilter : uint8_t { NODES_ALL, NODES_PEOPLE, NODES_REPEATERS, NODE_FILTERS };

// Rooms and sensors are only in NODES_ALL
bool nodeMatches(NodeType type, NodeFilter filter);

struct NodeRank {
  NodeType type;
  bool favourite;
  uint32_t heard;       // a time, 0 = never
};

// The first `max` of n nodes in the order of nodeRanksAbove(), as indices for get(). get()
// returns false for an index that is not a node. Returns how many.
int nodesBest(uint16_t* out, int max, int n, NodeFilter filter, bool (*get)(void* ctx, int i, NodeRank& r), void* ctx);

void renderContacts(DisplayDriver& d, const NodeSelection& s, NodeFilter filter, const uikit::ListSource& src);
// As nodeListKey(), and Left/Right changes the filter. After NODES_FILTER the caller has to
// make a new list; its first row is selected.
NodeResult contactsKey(NodeSelection& s, NodeFilter& filter, const NodeKeys& keys, char key);

// ---- Nearby scan ----

enum ScanState : uint8_t { SCAN_NEVER, SCAN_RUNNING, SCAN_DONE };

struct NearbyRow {
  uint8_t key[NODE_KEY_LEN];
  const char* name;     // NULL or empty: not in the contacts
  int8_t snr_x4;        // quarter dB
};

struct NearbyModel {
  ScanState state;
  uint8_t count;
  const NearbyRow* rows;
};

// List row 0 is "Scan", so list row n is rows[n - 1]
bool nearbySync(NodeSelection& s, const NearbyModel& m);
void renderNearby(DisplayDriver& d, const NodeSelection& s, const NearbyModel& m);
// NODES_SCAN: start a scan (never while one is running). NODES_OPEN: rows[s.list.sel - 1].
NodeResult nearbyKey(NodeSelection& s, const NearbyModel& m, char key);
