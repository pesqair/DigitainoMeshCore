#pragma once

// One conversation as a scrolling thread of word-wrapped messages. Pure: the
// caller builds a ChatModel for each call, only ChatState lives between calls.

#include "UIKit.h"

struct ChatMsg {
  // "Name: text" in a channel, just the text in a direct chat. One byte is one
  // character on screen, so run it through translateUTF8ToBlocks first.
  const char* text;
  // "<AB>" received via repeater AB, "" received directly, "(D)" delivered,
  // "(2)" sent and 2 repeats heard, "(-)" sent and nothing confirmed yet
  char mark[6];
};

struct ChatModel {
  const char* title;
  uint8_t count;
  const ChatMsg* msgs;   // oldest first
};

struct ChatState {
  uint8_t sel;   // index of the selected message
  int8_t row;    // list row of its first line; negative when scrolled into a tall message
};

enum ChatResult : uint8_t { CHAT_NONE, CHAT_ACTIONS, CHAT_PREV, CHAT_NEXT, CHAT_EXIT };

// Selects the newest message and shows its end.
void chatOpen(ChatState& s, const ChatModel& m);
// Call when messages were dropped from the front and/or added at the end; m is
// the conversation after the change. The selection stays on the same message,
// or moves to the oldest one if that message was dropped.
void chatClamp(ChatState& s, const ChatModel& m, uint8_t removed_front, uint8_t added_end);
// Draws only y >= 14; the caller draws the status bar.
void renderChat(DisplayDriver& d, const ChatState& s, const ChatModel& m);
ChatResult chatKey(ChatState& s, const ChatModel& m, char key);
// Number of rows the message takes, at least 1.
uint8_t chatLineCount(const ChatMsg& msg);
