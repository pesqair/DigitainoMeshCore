#pragma once

// The Location section: GPS and Navigation. Also keeps the waypoint and the trip, which go on
// while other screens are shown.

#include <helpers/ContactInfo.h>
#include <helpers/ui/UIScreen.h>
#include "LocationView.h"

class UITask;

class LocationScreen : public UIScreen {
public:
  explicit LocationScreen(UITask* task);

  void open(LocationPage page);
  // Navigation with a new waypoint, from a card or an answer in Mesh nodes. Back returns there.
  void navigate(float lat, float lon, const char* name);
  void reset();

  // Only looking at a page: a weather alert may take the screen
  bool isIdle() const { return !_state.sheet; }

  // Counts the trip. Called on every pass, whatever is shown and also with the display off.
  void track();

  int render(DisplayDriver& display) override;
  bool handleInput(char c) override;
  void poll() override;         // only called while this is the current screen

private:
  UITask* _task;
  LocationState _state;
  bool _from_nodes;             // Back from the first page returns there
  bool _keep_on;                // until the section is left

  // Kept while the device is on
  char _waypoint[sizeof(ContactInfo::name)];   // its name, UTF-8
  bool _has_waypoint;
  GeoPoint _waypoint_at;
  Trip _trip;
  unsigned long _next_sample;

  // name: room for the waypoint's name, used by the returned model
  LocationModel model(char* name, size_t n, DisplayDriver* display) const;
  void leave();
};
