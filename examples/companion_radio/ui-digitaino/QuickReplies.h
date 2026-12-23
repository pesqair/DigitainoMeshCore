#pragma once

// The saved quick replies, kept in /presets.txt: one per line, a blank line is an
// empty slot. Indexes here skip the empty slots.

#include <stdint.h>

static const uint8_t QUICK_REPLY_MAX_TEXT = 47;   // bytes

void quickRepliesLoad();
uint8_t quickReplyCount();
const char* quickReplyText(uint8_t index);        // "" if there is none
bool quickRepliesFull();
// These return false, and change nothing, if the change could not be saved.
bool quickReplyAdd(const char* text);
bool quickReplySet(uint8_t index, const char* text);
bool quickReplyDelete(uint8_t index);
