#include "UITask.h"

#include "../MyMesh.h"
#include "RadioUI.h"
#include "target.h"

RadioScreen::RadioScreen(UITask* task) : _task(task) { reset(); }

void RadioScreen::reset() { radioOpen(_state, RADIO_STATUS); }

void RadioScreen::open(RadioPage page) {
  radioOpen(_state, page);
  _task->guardEnter();
}

RadioModel RadioScreen::model() const {
  const NodePrefs* prefs = the_mesh.getNodePrefs();
  RadioModel m = {};
  m.freq_mhz = prefs->freq;
  m.bw_khz = prefs->bw;
  m.sf = prefs->sf;
  m.cr = prefs->cr;
  m.tx_dbm = prefs->tx_power_dbm;
  m.noise_floor = radio_driver.getNoiseFloor();
  m.received = radio_driver.getPacketsRecv();
  m.receive_errors = radio_driver.getPacketsRecvErrors();
  m.sent = radio_driver.getPacketsSent();
  m.rx_air_s = the_mesh.getReceiveAirTime() / 1000;
  m.tx_air_s = the_mesh.getTotalAirTime() / 1000;
  m.log = _task->packetLog();
  m.now_ms = millis();
  return m;
}

int RadioScreen::render(DisplayDriver& display) {
  RadioModel m = model();
  _task->drawStatusBar(display);
  if (_state.page == RADIO_PACKETS && !_state.detail && !radioSync(_state, m)) _task->guardEnter();
  renderRadio(display, _state, m);
  return 1000;   // the noise floor, new packets, ages
}

bool RadioScreen::handleInput(char c) {
  RadioState before = _state;
  RadioResult r = radioKey(_state, model(), c);
  if (_state.page != before.page || _state.sheet != before.sheet || _state.detail != before.detail) _task->guardEnter();

  switch (r) {
    case RADIO_NONE:
      break;
    case RADIO_CHANGED:
      _task->guardEnter();
      break;
    case RADIO_EXIT:
      reset();
      _task->closePage();
      break;
    case RADIO_SETTINGS:
      _task->openRadioSettings();
      break;
  }
  return true;
}
