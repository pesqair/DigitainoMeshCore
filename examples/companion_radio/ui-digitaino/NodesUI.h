#pragma once

// The Mesh nodes section: Signals, Contacts, Nearby scan and Recently heard, the cards
// opened from them, and the requests a card can send. One screen with a stack of views.

#include <Mesh.h>
#include <helpers/ContactInfo.h>
#include <helpers/ui/UIScreen.h>
#include "../MyMesh.h"
#include "NodeCards.h"
#include "NodeList.h"
#include "RequestView.h"
#include "SignalsView.h"

class UITask;

class NodesScreen : public UIScreen {
public:
  enum View : uint8_t {
    V_SIGNALS, V_CONTACTS, V_NEARBY, V_RECENT,   // the lists, always the first view
    V_SIGNAL_CARD, V_CONTACT_CARD, V_NEARBY_CARD,
    V_REQUEST,                                   // over a card: waiting, then the answer
  };

  explicit NodesScreen(UITask* task);

  void open(View list);
  // A path search that was started from a message. Back leads to the contact's card, and
  // from there to the message.
  void openPathSearch(const ContactInfo& contact, uint32_t est_timeout);
  void reset();

  // Only looking at a list: a weather alert may take the screen
  bool isIdle() const { return view() <= V_RECENT; }
  bool isScanning() const { return _scan_active; }
  bool isPinging() const { return view() == V_REQUEST && _req.waiting && _req.kind == REQ_PING; }

  // Answers from the mesh. They always update the cache, but complete a request only if it
  // was sent to this contact.
  void onPath(const ContactInfo& contact, int16_t rssi, int8_t snr_x4);
  void onTelemetry(const ContactInfo& contact, float voltage, float temperature, float lat, float lon);
  void onStatus(const ContactInfo& contact, uint32_t uptime_secs, uint16_t batt_mv);
  // Returns the public key of the repeater that was pinged, NULL if nobody is waiting.
  const uint8_t* onPing(uint32_t latency_ms, float snr_there, float snr_back);
  void onDiscovered(uint8_t type, int8_t rx_snr_x4, int8_t tx_snr_x4, int16_t rssi, uint8_t hops, const uint8_t* pub_key, uint8_t key_len);

  // The first `max` contacts in the order of the Contacts list, as getSavedContact() indices
  static int bestContacts(uint16_t* out, int max, NodeFilter filter);

  int render(DisplayDriver& display) override;
  bool handleInput(char c) override;
  // Timeouts. Called on every pass, also while another screen is shown or the display is off.
  void poll() override;

private:
  static const uint8_t MAX_DEPTH = 3;        // list, card, request
  static const uint8_t MAX_LISTED = 64;
  static const uint8_t MAX_SCAN_RESULTS = 16;
  static const uint8_t MAX_CACHED = 16;

  enum RequestKind : uint8_t { REQ_PING, REQ_STATUS, REQ_TELEMETRY, REQ_LOCATION, REQ_PATH };

  struct Request {
    RequestKind kind;
    bool waiting;
    unsigned long timeout;      // millis()
    uint8_t key[PUB_KEY_SIZE];  // who was asked
    char name[sizeof(ContactInfo::name)];
    uint8_t count;              // lines of the answer
    NodeLine lines[REQUEST_LINES];
    bool has_position;
    float lat, lon;
  };

  // What contacts have told us, kept while the device is on
  struct ContactCache {
    uint8_t pub_key_prefix[4];
    bool valid;
    bool has_path_info;
    uint8_t path_hops;          // decoded hop count (0 = direct)
    uint8_t path_hash_size;     // bytes per hop in path[]
    uint8_t path[MAX_PATH_SIZE];
    int16_t rssi;
    int8_t snr_x4;
    bool has_telem;
    float voltage;
    float temperature;          // -274 = not available
    bool has_status;
    uint32_t uptime_secs;
    uint16_t batt_mv;
    bool has_gps;
    float gps_lat, gps_lon;     // decimal degrees
  };

  struct ScanResult {
    uint8_t key[PUB_KEY_SIZE];
    uint8_t key_len;
    NodeType type;
    int8_t rx_snr_x4, tx_snr_x4;   // how well we heard it, and it us
    int16_t rssi;
    uint8_t hops;
    char name[sizeof(ContactInfo::name)];   // empty: not in the contacts, see nameResults()
  };

  struct Card {
    char title[48];
    NodeAction actions[NODE_ACTIONS_MAX];
    NodeLine lines[NODE_LINES_MAX];
    const char* rows[NODE_ACTIONS_MAX + NODE_LINES_MAX];
    CardModel model;
  };

  UITask* _task;
  DisplayDriver* _display;

  View _stack[MAX_DEPTH];
  uint8_t _depth;               // index of the current view
  bool _from_messages;          // Back from the first view returns there

  SignalsState _signals;
  SignalId _sig_id;             // the repeater of the signal card

  NodeFilter _filter;           // kept between visits
  NodeSelection _sel;           // in Contacts, Nearby or Recently heard
  uint8_t _row_count;
  union {                       // only one of these lists is open, and each call fills it again
    struct {
      uint16_t idx[MAX_LISTED];              // valid until the contacts change
      uint8_t key[MAX_LISTED][NODE_KEY_LEN];
    } _contacts;
    AdvertPath _recent[ADVERT_PATH_TABLE_SIZE];
  };
  bool _seconds;                // an age that is on screen counts seconds

  // The node of the contact or nearby card. The whole public key, except for an unknown
  // node that answered a scan with less.
  uint8_t _key[PUB_KEY_SIZE];
  uint8_t _key_len;
  bool _is_contact;
  char _heard_name[sizeof(AdvertPath::name)];   // of a node that is not a contact, may be empty
  uint32_t _heard_at;
  CardState _card;
  NodeAction _shown[NODE_ACTIONS_MAX];   // the actions as last drawn
  uint8_t _shown_count;

  uikit::ConfirmState _confirm;          // delete, over the signal card
  bool _confirming;
  char _question[20];

  Request _req;
  ContactCache _cache[MAX_CACHED];
  uint8_t _cache_next;          // the entry to overwrite when all are in use

  ScanResult _results[MAX_SCAN_RESULTS];
  uint8_t _result_count;
  bool _scan_active;
  unsigned long _scan_timeout;
  uint32_t _scan_tag;           // 0: never scanned

  View view() const { return _stack[_depth]; }
  void push(View v);
  void pop();
  void leave();

  uint8_t fillSignals(SignalRow* rows, uint8_t* order) const;
  SignalsModel signalsModel(const SignalRow* rows, uint8_t count) const;
  int cardSignal(SignalRow& row);
  void loadContacts();
  void loadRecent();
  void nameResults();
  int findResult(const uint8_t* key) const;
  NearbyModel nearbyModel(NearbyRow* rows) const;
  NodeKeys nodeKeys();
  static const uint8_t* keyAt(void* ctx, uint8_t row);
  static void rowCallback(void* ctx, uint8_t i, char* text, size_t text_n, char* right, size_t right_n);
  void row(uint8_t i, char* text, size_t text_n, char* right, size_t right_n);
  uint32_t ageOf(uint32_t timestamp) const;
  uint32_t heardAge(uint32_t timestamp) const;
  void translate(char* dest, const char* src, size_t n);

  bool buildCard(Card& c, ContactInfo& ci);
  bool closeIfGone(Card& c, ContactInfo& ci);
  void openContact(const ContactInfo& contact);
  void openHeard(const AdvertPath& heard);
  void openResult(const ScanResult& r);
  void cardInput(char c);
  void signalAction(NodeAction a);
  void contactAction(NodeAction a, ContactInfo& ci);
  void deleteSignal();
  bool pingSignal(int i);
  void startScan();

  void send(RequestKind kind, ContactInfo& ci);
  void openRequest(RequestKind kind, const ContactInfo& ci, uint32_t est_timeout);
  bool isWaitingFor(RequestKind kind, const uint8_t* pub_key) const;
  void endRequest();
  void finish();
  RequestModel requestModel(char* title, size_t n) const;

  ContactCache* findCache(const uint8_t* pub_key);
  ContactCache* findOrCreateCache(const uint8_t* pub_key);
  static NodeInfo cachedInfo(const ContactCache* cc);
  bool positionOf(const ContactInfo& ci, float& lat, float& lon);
};
