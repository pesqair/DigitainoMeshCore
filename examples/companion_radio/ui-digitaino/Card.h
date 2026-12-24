#pragma once

// A card about one thing: a title, actions, and information lines below them.
// Pure: the caller builds a CardModel for each call, only CardState lives between calls.

#include "UIKit.h"

struct CardModel {
  const char* title;
  uint8_t count;            // all rows
  uint8_t actions;          // the first rows are actions, may be 0
  // 20 characters fit in an action, 21 in an information line. In the display's
  // character set, so run names through translateUTF8ToBlocks first.
  const char* const* rows;
  // Right-hand text of each action, NULL or empty: none. NULL: no action has one.
  const char* const* values;
};

struct CardState {          // zero it to open a card
  uint8_t sel;              // the selected action
  uint8_t top;              // first visible row
};

enum CardResult : uint8_t { CARD_NONE, CARD_ACTION, CARD_EXIT };

// Draws only y >= 14; the caller draws the status bar.
void renderCard(DisplayDriver& d, const CardState& s, const CardModel& m);
// CARD_ACTION: the action with index s.sel was picked.
CardResult cardKey(CardState& s, const CardModel& m, char key);
