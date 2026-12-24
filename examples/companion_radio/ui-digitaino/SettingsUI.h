#pragma once

// The Settings section: fills the views of SettingsView.h with the live settings, and applies
// and saves what is changed there.

#include <helpers/ContactInfo.h>
#include <helpers/ui/UIScreen.h>
#include "SettingsView.h"

class UITask;

class SettingsScreen : public UIScreen {
public:
  explicit SettingsScreen(UITask* task);

  void open();
  // The radio settings alone, from Radio status. Back returns there.
  void openRadio();
  void reset();

  // Only looking at a list: a weather alert may take the screen
  bool isIdle() const { return _state.view <= SETTINGS_GROUP && !_reboot; }
  // Up and Down change a number: holding them repeats
  bool isEditing() const { return _state.view == SETTINGS_EDIT; }

  int render(DisplayDriver& display) override;
  bool handleInput(char c) override;
  void poll() override;         // only called while this is the current screen

private:
  UITask* _task;
  SettingsState _state;
  bool _reboot;                 // confirmed: as soon as that is on screen and the button is let go
  bool _reboot_shown;
  uint32_t _pin_at_start;       // NodePrefs::ble_pin then

  // name: room for the name of the node, used by the returned model
  SettingsModel model(char* name, size_t n, DisplayDriver* display) const;
  void apply(Setting setting, int32_t value);
};
