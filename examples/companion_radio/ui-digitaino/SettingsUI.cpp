#include "UITask.h"

#include <helpers/TxtDataHelpers.h>
#include "../MyMesh.h"
#include "SettingsUI.h"
#include "target.h"

static const int INFO_MS = 1200;

// Created while the device starts, right after the Bluetooth PIN was chosen
SettingsScreen::SettingsScreen(UITask* task) : _task(task), _pin_at_start(the_mesh.getNodePrefs()->ble_pin) { reset(); }

void SettingsScreen::reset() {
  settingsOpen(_state);
  _reboot = _reboot_shown = false;
}

void SettingsScreen::open() {
  reset();
  _task->guardEnter();
}

void SettingsScreen::openRadio() {
  reset();
  settingsOpenGroup(_state, GROUP_RADIO);
  _task->guardEnter();
}

// Everything is read again for each call: the app can change most of it as well
SettingsModel SettingsScreen::model(char* name, size_t n, DisplayDriver* display) const {
  const NodePrefs* prefs = the_mesh.getNodePrefs();
  SettingsModel m = {};
  m.timeout_s = prefs->ui_auto_off_delay;
  m.tz_hours = prefs->tz_offset;
  m.ui = readUiFlags(prefs->ui_flags);

#ifdef PIN_BUZZER
  m.has_buzzer = true;
#endif
  m.muted = prefs->buzzer_quiet;

  m.tx_dbm = prefs->tx_power_dbm;
  m.tx_max = MAX_LORA_TX_POWER;
  m.freq_mhz = prefs->freq;
  m.bw_khz = prefs->bw;
  m.sf = prefs->sf;
  m.cr = prefs->cr;

#if ENV_INCLUDE_GPS == 1
  // As in Location: a GPS that is on to take a single fix is not switched on
  if (!_task->hasGPS()) m.gps = SET_GPS_MISSING;
  else m.gps = prefs->gps_enabled && _task->getGPSState() ? SET_GPS_ON : SET_GPS_OFF;
#endif
  m.advert_position = prefs->advert_loc_policy != ADVERT_LOC_NONE;
  m.gps_period_s = prefs->gps_period;

#ifdef BLE_PIN_CODE
  m.has_bluetooth = true;
  m.bluetooth = _task->isBluetoothEnabled();
  m.pin = the_mesh.getBLEPin();
  m.pin_saved = prefs->ble_pin;
  m.pin_saved_at_start = _pin_at_start;
  m.pin_random = BLE_PIN_CODE == 123456;   // see main.cpp
#endif

  if (display) display->translateUTF8ToBlocks(name, prefs->node_name, n);
  else name[0] = 0;
  m.name = name;
  m.version = FIRMWARE_VERSION;
  m.build_date = FIRMWARE_BUILD_DATE;
  m.battery_mv = _task->getBattMilliVoltsAvg();
  return m;
}

void SettingsScreen::apply(Setting setting, int32_t value) {
  NodePrefs* prefs = the_mesh.getNodePrefs();
  switch (setting) {
    // These save by themselves
    case SETTING_MUTE:
      _task->setMuted(value);
      return;
    case SETTING_BAR_VOLTAGE:
    case SETTING_BAR_SIGNAL:
    case SETTING_BAR_SPEED:
    case SETTING_BEEP_WITH_APP:
    case SETTING_AUTO_PING:
    case SETTING_MOTION:
      _task->setUiFlags(uiFlagsWith(prefs->ui_flags, setting, value));
      if (setting == SETTING_MOTION && value == MOTION_AUTO && !_task->getGPSState()) _task->showAlert("Auto needs GPS", INFO_MS);
      return;
#if ENV_INCLUDE_GPS == 1
    case SETTING_GPS:
      _task->setGPS(value, false);
      return;
#endif

    // Not saved: Bluetooth is on again after a restart
    case SETTING_BLUETOOTH:
      if (value) _task->enableBluetooth();
      else _task->disableBluetooth();
      return;

    case SETTING_TIMEOUT:
      prefs->ui_auto_off_delay = (uint32_t)value;   // the key that did this restarts the timer
      break;
    case SETTING_TIME_ZONE:
      prefs->tz_offset = value / 60.0f;
      break;
    case SETTING_TX_POWER:
      prefs->tx_power_dbm = value;
      radio_driver.setTxPower(prefs->tx_power_dbm);
      break;
    case SETTING_ADVERT_POSITION:
      prefs->advert_loc_policy = value ? ADVERT_LOC_SHARE : ADVERT_LOC_NONE;   // from the next advert on
      break;
#if ENV_INCLUDE_GPS == 1
    case SETTING_GPS_PERIOD: {
      CommonGpsPrefs* gps = prefs->getGpsPrefs();
      if (!_task->hasGPS() || !gps->setGpsPeriod(sensors, (uint32_t)value)) {
        _task->showAlert("No GPS found", INFO_MS);
        return;
      }
      // As "gps period" of the CLI does: without this, a GPS that is asleep stays off when it
      // is changed to continuous. But a GPS that is off stays off.
      if (prefs->gps_enabled) gps->setGpsEnabled(sensors, true);
      break;
    }
#endif
    default:
      return;
  }
  the_mesh.savePrefs();
}

int SettingsScreen::render(DisplayDriver& display) {
  char name[sizeof(NodePrefs::node_name)];
  _task->drawStatusBar(display);
  renderSettings(display, _state, model(name, sizeof(name), &display));
  _reboot_shown = _reboot;
  return 1000;   // the app can change what is shown
}

bool SettingsScreen::handleInput(char c) {
  if (_reboot) return true;
  char name[sizeof(NodePrefs::node_name)];
  SettingsModel m = model(name, sizeof(name), NULL);
  SettingsView before = _state.view;
  SettingsResult r = settingsKey(_state, m, c);
  if (_state.view != before) _task->guardEnter();

  switch (r.kind) {
    case SettingsResult::NONE:
      break;
    case SettingsResult::EXIT: {
      bool to_radio = _state.direct;
      reset();
      if (to_radio) _task->backToRadio();
      else _task->closePage();
      break;
    }
    case SettingsResult::SET:
      apply(r.setting, r.value);
      break;
    case SettingsResult::INFO:
      _task->showAlert(settingInfo(r.setting, m), INFO_MS);
      break;
    case SettingsResult::REBOOT:
      _reboot = true;
      _task->showAlert("Rebooting...", 5000);
      break;
  }
  return true;
}

void SettingsScreen::poll() {
  // Holding the joystick while the device starts leads to CLI rescue
  if (_reboot_shown && !_task->isButtonPressed()) _task->shutdown(true);
}
