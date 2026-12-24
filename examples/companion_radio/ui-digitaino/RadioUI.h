#pragma once

// The Radio section: Radio status and Packet log.

#include <helpers/ui/UIScreen.h>
#include "RadioView.h"

class UITask;

class RadioScreen : public UIScreen {
public:
  explicit RadioScreen(UITask* task);

  void open(RadioPage page);
  void reset();

  // Only looking at a page or the list: a weather alert may take the screen
  bool isIdle() const { return !_state.sheet && !_state.detail; }

  int render(DisplayDriver& display) override;
  bool handleInput(char c) override;

private:
  UITask* _task;
  RadioState _state;

  RadioModel model() const;
};
