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
#include "MessageLog.h"
#include "RadioView.h"
#include "SettingsView.h"
#if MESHWX_WEATHER
  #include "../MeshWXClient.h"
#endif
#include <helpers/ContactInfo.h>
#include <helpers/BaseChatMesh.h>

class MessagesScreen;
class NodesScreen;
class LocationScreen;
class SettingsScreen;
class RadioScreen;

// What the status bar leaves to the page below it
enum StatusBarFlags : uint8_t {
  STATUS_NOISE_FLOOR = 1,   // the repeaters: show the noise floor instead of the best one
  STATUS_NO_GPS = 2,        // GPS state and satellites
  STATUS_NO_SPEED = 4,      // speed and heading
};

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
  uint32_t _auto_off_delay = 0;   // that _auto_off was set with
  NodePrefs* _node_prefs;
  char _alert[80];
  unsigned long _alert_expiry;
  int _msgcount;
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
  UIScreen* home;          // Weather (HomeScreen)
  MessagesScreen* messages;
  NodesScreen* nodes = NULL;   // the mesh can call before begin()
#if ENV_INCLUDE_GPS == 1
  LocationScreen* location = NULL;
#endif
  SettingsScreen* settings = NULL;
  RadioScreen* radio_pages = NULL;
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
  uint8_t _held_dir = 0;             // KEY_* of the direction being held on the keyboard
  unsigned long _next_repeat = 0;
  char repeatDirection();
  void newMsg(uint8_t path_len, const char* from_name, const char* text, int channel_idx, const uint8_t* path, const uint8_t* contact_key);
  bool shouldBeep() const;
  void applyUiFlags();
  bool autoOffDue();

public:

  UITask(mesh::MainBoard* board, DisplayDriver* display = NULL) : DigitainoUI(board), _display(display), _sensors(NULL) {
    next_batt_chck = _next_refresh = 0;
    ui_started_at = 0;
    curr = NULL;
    _msg_log_count = 0;
    _msg_log_next = 0;
  }
  // Same signature as the stock UIs, so main.cpp can start any of them. This UI talks to the
  // global the_mesh (MyMesh) directly, because it needs far more than BaseChatMesh offers.
  void begin(DisplayDriver* display, SensorManager* sensors, NodePrefs* node_prefs, MultiSerialInterface* serial,
             BaseChatMesh* mesh, uint32_t ble_pin, const char* ver, const char* build_date);

  MessageLogEntry _msg_log[MSG_LOG_SIZE];
  int _msg_log_count;
  int _msg_log_next;
  uint32_t _msg_serial = 0;   // of the newest message

  // Packet log (circular buffer)
  #define PACKET_LOG_SIZE 32
  PacketLogEntry _pkt_log[PACKET_LOG_SIZE];
  int _pkt_log_count = 0;
  int _pkt_log_next = 0;
  uint32_t _pkt_serial = 0;   // of the newest packet
  PacketLog packetLog();
  void logPacket(uint8_t payload_type, uint8_t path_len, const uint8_t* path, int16_t rssi, int8_t snr_x4, uint8_t route_type = 0, uint8_t payload_len = 0) override;

  void gotoDashboard();
  void gotoMenu(bool keep_position);
  void openPage(uint8_t page, UIScreen* from);
  void closePage();
  void guardEnter() { _enter_guard_start = millis(); }   // ignore Enter for a moment
  void refresh() { _next_refresh = 0; }   // draw again now

  // Mesh nodes (list: a NodesScreen::View), and what it needs from the other screens
  void openNodes(uint8_t list, UIScreen* from);
  void backToNodes();          // from Messages opened on a contact's card
  void backToMessages();       // from a path search
  void openLocation(uint8_t page, UIScreen* from);   // a LocationPage
  void navigateTo(float lat, float lon, const char* name);
  void postponeAutoPing();
  void openSettings(UIScreen* from);
  void openRadio(uint8_t page, UIScreen* from);      // a RadioPage
  void openRadioSettings();    // from Radio status
  void backToRadio();

  // Messages, and what it needs from the other screens
  void openMessages(UIScreen* from);
  void showMessages();
  void replyTo(const ContactInfo& contact);
  void askLocation(const ContactInfo& contact);
  void showPathSearch(const ContactInfo& contact, uint32_t est_timeout);
  // True while something in it is animated. flags: StatusBarFlags
  bool drawStatusBar(DisplayDriver& display, uint8_t flags = 0);
  int32_t tzSecs() const;
  int sortedPeople(uint16_t* out, int max);     // chat contacts in the order of the Contacts list
  ConvLog msgLog();
  void markRead(const ConvId& conv);

  void addToMsgLog(const char* origin, const char* text, bool is_sent, uint8_t path_len = 0, int channel_idx = -1, const char* contact_name = NULL, const uint8_t* path = NULL, const uint8_t* packet_hash = NULL, uint32_t expected_ack = 0, const uint8_t* contact_key = NULL) override;
  void updateMsgLogRetry(const char* text, const char* contact_name, const uint8_t* packet_hash, uint32_t expected_ack, const uint8_t* contact_key) override;
  void onAckReceived(uint32_t ack_hash, int16_t rssi = 0, int8_t snr_x4 = 0) override;
  void matchRxPacket(const uint8_t* packet_hash, uint8_t path_len, const uint8_t* path, int16_t rssi, int8_t snr_x4) override;
  void onPathUpdated(const ContactInfo& contact, int16_t rssi, int8_t snr_x4) override;
  void onTelemetryResponse(const ContactInfo& contact, float voltage, float temperature, float gps_lat = 0, float gps_lon = 0) override;
  void onStatusResponse(const ContactInfo& contact, uint32_t uptime_secs, uint16_t batt_mv) override;
  void onPingResponse(uint32_t latency_ms, float snr_there, float snr_back) override;
  void onDiscoverResponse(uint8_t node_type, int8_t rx_snr_x4, int8_t tx_snr_x4, int16_t rssi, uint8_t path_len, const uint8_t* pub_key, uint8_t pub_key_len) override;
  void showAlert(const char* text, int duration_millis);
  bool canPing(const SignalEntry& se) const;   // false: not in the contacts
  bool setKnownWatched(const uint8_t* hash, uint8_t len, bool on);
  bool setWatchedSignal(const SignalEntry& se, bool on);  // repeater watch toggle (persisted)
  int  getMsgCount();   // unread messages in the log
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

  bool startSignalProbe(bool manual = true);   // false: refused
  void sendAdvert();
  void toggleMute();           // and says so
  void setMuted(bool muted);   // this and the next save, but show nothing
  void setUiFlags(uint8_t flags);   // nothing else writes NodePrefs::ui_flags
  bool hasGPS();
  bool getGPSState();
  void toggleGPS();
  void setGPS(bool on, bool alert = true);        // saved. Also ends or outlives a single fix that is being taken
  bool triggerGPS();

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
