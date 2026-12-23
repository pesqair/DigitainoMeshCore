#pragma once

// Groups the message log into conversations: one per channel, one per person.
// Pure, and the only place that decides which messages belong together, so that
// a reply can never end up with somebody else.

#include <stddef.h>
#include <stdint.h>

static const uint8_t CONV_KEY_LEN = 6;
static const uint8_t CONV_NAME_LEN = 24;
static const uint8_t CONV_MAX = 16;       // the log is never longer than this

// Who a conversation is with. Compare with convSame(), never by name.
struct ConvId {
  int16_t channel_idx;        // the channel's slot, or -1 for a person
  bool has_key;               // false: only the slot or the name is known
  uint8_t key[CONV_KEY_LEN];  // start of the public key, or of the channel's secret:
                              // the phone app can put another channel in the same slot
  char name[CONV_NAME_LEN];   // may be cut or out of date
};

// What this module needs to know about a logged message
struct ConvEntry {
  ConvId conv;
  uint32_t serial;      // grows by one with each message and is never reused
  uint32_t timestamp;
  bool unread;
};

// The log, newest message first. Positions change with every new message.
struct ConvLog {
  uint8_t count;        // at most CONV_MAX
  const ConvEntry* (*at)(void* ctx, uint8_t pos);
  void* ctx;
};

struct Conversation {
  ConvId id;
  uint8_t unread;
  uint32_t timestamp;   // of its newest message
};

// key: at least CONV_KEY_LEN bytes, or NULL if unknown
ConvId convChannel(int channel_idx, const uint8_t* secret, const char* name);
ConvId convPerson(const uint8_t* key, const char* name);
bool convSame(const ConvId& a, const ConvId& b);

// Fills `out` (room for CONV_MAX) with the conversations, newest activity first.
uint8_t convList(const ConvLog& log, Conversation* out);
// Index in the list, or -1.
int convFind(const Conversation* list, uint8_t count, const ConvId& id);
// Changes `id` to the conversation `dir` (-1 or 1) places further in the list, or
// to the newest one if `id` is not in it. False at the ends: nothing changed.
bool convStep(const Conversation* list, uint8_t count, ConvId& id, int dir);

// Log positions of a conversation's messages, OLDEST first. Room for CONV_MAX.
uint8_t convMessages(const ConvLog& log, const ConvId& id, uint8_t* positions);
// Log position of the message with this serial, or -1 if it has been dropped.
int convFindSerial(const ConvLog& log, uint32_t serial);
uint8_t convUnread(const ConvLog& log);

// Follows one conversation while messages are added to and dropped from the log.
struct ConvTracker {
  uint8_t count;
  uint32_t last_serial;   // of its newest message
};
struct ConvChange { uint8_t removed_front, added_end; };
ConvChange convTrack(ConvTracker& t, const ConvLog& log, const uint8_t* positions, uint8_t count);

// The sender of a received channel message ("Name: text"). False if there is none
// or it does not fit in a name.
bool convChannelSender(const char* text, char* name, size_t n);
