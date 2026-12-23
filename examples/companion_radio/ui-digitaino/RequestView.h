#pragma once

// "Asked a node for something": waiting, then the answer. Pure, and without a
// timer: the caller decides when it has taken too long.

#include "UIKit.h"

static const uint8_t REQUEST_LINES = 4;

struct RequestModel {
  const char* title;                  // "Ping: Name"
  const char* waiting;                // "Pinging...", NULL once there is an answer
  uint8_t count;
  const char* lines[REQUEST_LINES];   // 21 characters each
  // "Press to navigate": what a press does with the answer, NULL if nothing. Takes the
  // place of the last line.
  const char* primary;
};

enum RequestResult : uint8_t { REQUEST_NONE, REQUEST_PRIMARY, REQUEST_EXIT };

// Draws only y >= 14; the caller draws the status bar.
void renderRequest(DisplayDriver& d, const RequestModel& m);
// Enter closes an answer that has no primary
RequestResult requestKey(const RequestModel& m, char key);
