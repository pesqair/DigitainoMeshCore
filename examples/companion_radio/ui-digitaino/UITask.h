#pragma once

#include <MeshCore.h>
#include <helpers/ui/DisplayDriver.h>
#include <helpers/ui/UIScreen.h>
#include <helpers/SensorManager.h>
#include <helpers/MultiSerialInterface.h>
#include <Arduino.h>
#include <helpers/sensors/LPPDataHelpers.h>

#ifndef LED_STATE_ON
  #define LED_STATE_ON 1
#endif

#ifdef PIN_BUZZER
  #include <helpers/ui/buzzer.h>
#endif
#ifdef PIN_VIBRATION
  #include <helpers/ui/GenericVibration.h>
#endif

#include "../DigitainoUI.h"
#if MESHWX_WEATHER
  #include "../MeshWXClient.h"
#endif
#include <helpers/ContactInfo.h>
#include <helpers/BaseChatMesh.h>

class UITask : public DigitainoUI {
  DisplayDriver* _display;
  SensorManager* _sensors;
#ifdef PIN_BUZZER
  genericBuzzer buzzer;
#endif
#ifdef PIN_VIBRATION
  GenericVibration vibration;
#endif
  unsigned long _next_refresh, _auto_off;
  NodePrefs* _node_prefs;
  char _alert[80];
  unsigned long _alert_expiry;
  int _msgcount;
  int _unread_ui = 0;  // UI-only unread counter, cleared when Messages page is viewed
  unsigned long ui_started_at, next_batt_chck;
  int next_backlight_btn_check = 0;
#ifdef PIN_STATUS_LED
  int led_state = 0;
  int next_led_change = 0;
  int last_led_increment = 0;
#endif

#ifdef PIN_USER_BTN_ANA
  unsigned long _analogue_pin_read_millis = millis();
#endif

  UIScreen* splash;
  UIScreen* dashboard;     // the home page
  UIScreen* menu;          // main menu and quick actions
  UIScreen* home;          // all other pages (HomeScreen)
  UIScreen* compose;
  UIScreen* contact_select;
  UIScreen* channel_select;
  UIScreen* curr;
  UIScreen* _page_return;  // where Back from a page's top level goes: dashboard or menu

  void userLedHandler();

  // Button action handlers
  char checkDisplayOn(char c);
  char handleLongPress(char c);
  char handleDoubleClick(char c);
  char handleTripleClick(char c);
  void openQuickActions();
  void leavePage();

  friend class MenuScreen;
  void setCurrScreen(UIScreen* c);
  unsigned long _enter_guard_start = 0;
  void guardEnter() { _enter_guard_start = millis(); }   // ignore Enter for a moment
  void newMsg(uint8_t path_len, const char* from_name, const char* text, int channel_idx, const uint8_t* path);
  bool shouldBeep() const;

public:

  UITask(mesh::MainBoard* board, DisplayDriver* display = NULL) : DigitainoUI(board), _display(display), _sensors(NULL) {
    next_batt_chck = _next_refresh = 0;
    ui_started_at = 0;
    curr = NULL;
    _msg_log_count = 0;
    _msg_log_next = 0;
    _preset_pending = false;
    _preset_add_mode = false;
    _pending_preset[0] = '\0';
  }
  // Same signature as the stock UIs, so main.cpp can start any of them. This UI talks to the
  // global the_mesh (MyMesh) directly, because it needs far more than BaseChatMesh offers.
  void begin(DisplayDriver* display, SensorManager* sensors, NodePrefs* node_prefs, MultiSerialInterface* serial,
             BaseChatMesh* mesh, uint32_t ble_pin, const char* ver, const char* build_date);

  struct MessageLogEntry {
    uint32_t timestamp;
    char origin[24];
    char text[164];
    bool is_sent;
    uint8_t path_len;     // hops: 0=direct/self, 0xFF=DM, else=flood hops
    uint8_t path_hash_size;   // 1, 2, or 3 bytes per hop hash in path[]
    int channel_idx;      // >=0 = channel msg (reply on this channel), -1 = DM
    char contact_name[24]; // for DM: sender name to reply to
    uint8_t path[MAX_PATH_SIZE]; // repeater hashes (hop_i at offset i*path_hash_size, hash_size bytes each)
    int16_t rssi;             // RSSI at receive time (0 = not recorded)
    int8_t  snr_x4;           // SNR * 4 at receive time (0.25 dB resolution)
    // Sent message repeat tracking
    uint8_t packet_hash[MAX_HASH_SIZE]; // for matching RX packets against sent messages
    uint8_t heard_repeats;    // count of heard retransmissions
    int16_t repeat_rssi;      // RSSI of most recent repeat heard
    int8_t  repeat_snr_x4;    // SNR*4 of most recent repeat heard
    uint8_t repeat_path[MAX_PATH_SIZE]; // unique repeater hashes (entry_i at offset i*repeat_path_hash_size)
    uint8_t repeat_path_hash_size; // 1, 2, or 3 bytes per entry in repeat_path[]
    int16_t repeat_path_rssi[MAX_PATH_SIZE]; // per-repeater RSSI
    int8_t  repeat_path_snr_x4[MAX_PATH_SIZE]; // per-repeater SNR*4
    uint8_t repeat_path_len;  // count of unique repeaters heard
    uint8_t tx_count;         // number of times this message was transmitted
    uint32_t expected_ack;    // ACK hash for delivery tracking (DMs only)
    bool delivered;           // true when delivery ACK received
  };
  #define MSG_LOG_SIZE 16
  MessageLogEntry _msg_log[MSG_LOG_SIZE];
  int _msg_log_count;
  int _msg_log_next;

  // Packet log (circular buffer)
  struct PacketLogEntry {
    uint8_t payload_type;
    uint8_t first_hop;    // first byte of last hop's hash
    int16_t rssi;
    int8_t  snr_x4;
    unsigned long timestamp;  // millis()
    uint8_t path_len;     // number of hops in path
    uint8_t path_hash_size; // 1, 2, or 3 bytes per hop hash in path[]
    uint8_t path[12];     // up to 12 bytes: enough for 12 hops (1B), 6 hops (2B), or 4 hops (3B)
    uint8_t route_type;   // 2-bit from header (PH_ROUTE_MASK)
    uint8_t payload_len;  // size of payload in bytes
  };
  #define PACKET_LOG_SIZE 32
  PacketLogEntry _pkt_log[PACKET_LOG_SIZE];
  int _pkt_log_count = 0;
  int _pkt_log_next = 0;
  void logPacket(uint8_t payload_type, uint8_t path_len, const uint8_t* path, int16_t rssi, int8_t snr_x4, uint8_t route_type = 0, uint8_t payload_len = 0) override;

  // Pending preset for Channel/DM target selection
  char _pending_preset[80];
  bool _preset_pending;
  bool _preset_add_mode;  // true = compose will save as preset instead of sending

  void gotoDashboard();
  void gotoMenu(bool keep_position);
  void openPage(uint8_t page, UIScreen* from);
  void closePage();
  void backToPage() { setCurrScreen(home); }   // from the composer and the pickers
  void gotoMessagesScreenFiltered(int channel_idx, const char* dm_name);
  void gotoComposeScreen();
  void gotoContactSelect(bool gps_mode = false);
  void gotoChannelSelect();
  void startDMCompose(const ContactInfo& contact, const char* prefill_text = NULL);
  void startChannelCompose(int channel_idx, const char* channel_name, const char* prefill_text = NULL);
  void sendGPSDM(const ContactInfo& contact);
  void sendPresetToChannel(int channel_idx);
  void sendPresetDM(const ContactInfo& contact);
  void addToMsgLog(const char* origin, const char* text, bool is_sent, uint8_t path_len = 0, int channel_idx = -1, const char* contact_name = NULL, const uint8_t* path = NULL, const uint8_t* packet_hash = NULL, uint32_t expected_ack = 0);
  void updateMsgLogRetry(const char* text, const char* contact_name, const uint8_t* packet_hash, uint32_t expected_ack) override;
  void onAckReceived(uint32_t ack_hash, int16_t rssi = 0, int8_t snr_x4 = 0) override;
  void matchRxPacket(const uint8_t* packet_hash, uint8_t path_len, const uint8_t* path, int16_t rssi, int8_t snr_x4) override;
  void onPathUpdated(const ContactInfo& contact, int16_t rssi, int8_t snr_x4) override;
  void onTelemetryResponse(const ContactInfo& contact, float voltage, float temperature, float gps_lat = 0, float gps_lon = 0) override;
  void onStatusResponse(const ContactInfo& contact, uint32_t uptime_secs, uint16_t batt_mv) override;
  void onPingResponse(uint32_t latency_ms, float snr_there, float snr_back) override;
  void onDiscoverResponse(uint8_t node_type, int8_t snr_x4, int16_t rssi, uint8_t path_len, const uint8_t* pub_key, uint8_t pub_key_len) override;
  void showAlert(const char* text, int duration_millis);
  bool setWatchedSignal(const SignalEntry& se, bool on);  // repeater watch toggle (persisted)
  int  getMsgCount() const { return _unread_ui; }
  void clearUnread() { _unread_ui = 0; }
  bool hasDisplay() const { return _display != NULL; }
  bool isButtonPressed() const;

  void extendAutoOff();
  bool isBuzzerQuiet() {
#ifdef PIN_BUZZER
    return buzzer.isQuiet();
#else
    return true;
#endif
  }

  void startSignalProbe(bool manual = true);
  void sendAdvert();
  void toggleBuzzer();
  bool getGPSState();
  void toggleGPS();
  void triggerGPS();

#if MESHWX_WEATHER
  MeshWXClient _wx;              // weather from #meshwx, shown on the Weather page
  uint32_t _wx_seen_rev = 0;
  void onChannelData(const mesh::GroupChannel& channel, uint16_t data_type, const uint8_t* data, size_t len) override {
    _wx.onChannelData(channel, data_type, data, len);
  }
  void gotoWeatherAlerts();
#endif


  // MeshEventListener
  void onMessageRecv(mesh::Packet *pkt, const ContactInfo &from, uint8_t txt_type, uint32_t sender_timestamp, const char* text) override;
  void onChannelMessageRecv(mesh::Packet *pkt, ChannelDetails& channel_details, const char* text) override;
  void onQueueSizeChanged(int msgcount) override { _msgcount = msgcount; }
  void onDiscoveredContact(ContactInfo &contact, bool is_new, uint8_t path_len, const uint8_t* path) override;

  // from AbstractUITask
  void notify(UIEventType t = UIEventType::none) override;
  void loop() override;

  void shutdown(bool restart = false);
};
