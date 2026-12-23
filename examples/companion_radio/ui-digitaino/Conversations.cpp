#include "Conversations.h"

#include <string.h>

static ConvId makeId(int channel_idx, const uint8_t* key, const char* name) {
  ConvId id;
  memset(&id, 0, sizeof(id));
  id.channel_idx = channel_idx;
  if (key) {
    id.has_key = true;
    memcpy(id.key, key, CONV_KEY_LEN);
  }
  if (name) strncpy(id.name, name, sizeof(id.name) - 1);
  return id;
}

ConvId convChannel(int channel_idx, const uint8_t* secret, const char* name) { return makeId(channel_idx, secret, name); }
ConvId convPerson(const uint8_t* key, const char* name) { return makeId(-1, key, name); }

bool convSame(const ConvId& a, const ConvId& b) {
  // One of them without a key: the same name does not make it the same person
  if (a.channel_idx != b.channel_idx || a.has_key != b.has_key) return false;
  if (a.has_key) return memcmp(a.key, b.key, CONV_KEY_LEN) == 0;
  return a.channel_idx >= 0 || strcmp(a.name, b.name) == 0;
}

int convFind(const Conversation* list, uint8_t count, const ConvId& id) {
  for (uint8_t i = 0; i < count; i++) {
    if (convSame(list[i].id, id)) return i;
  }
  return -1;
}

uint8_t convList(const ConvLog& log, Conversation* out) {
  uint8_t n = 0;
  for (uint8_t pos = 0; pos < log.count; pos++) {
    const ConvEntry& e = *log.at(log.ctx, pos);
    int i = convFind(out, n, e.conv);
    if (i < 0) {
      if (n >= CONV_MAX) continue;
      i = n++;
      out[i].id = e.conv;
      out[i].unread = 0;
      out[i].timestamp = e.timestamp;
    }
    if (e.unread) out[i].unread++;
  }
  return n;
}

bool convStep(const Conversation* list, uint8_t count, ConvId& id, int dir) {
  if (count == 0) return false;
  int i = convFind(list, count, id);
  int to = i < 0 ? 0 : i + dir;
  if (to < 0 || to >= count) return false;
  id = list[to].id;
  return true;
}

uint8_t convMessages(const ConvLog& log, const ConvId& id, uint8_t* positions) {
  uint8_t n = 0;
  for (int pos = log.count - 1; pos >= 0 && n < CONV_MAX; pos--) {
    if (convSame(log.at(log.ctx, pos)->conv, id)) positions[n++] = pos;
  }
  return n;
}

int convFindSerial(const ConvLog& log, uint32_t serial) {
  for (uint8_t pos = 0; pos < log.count; pos++) {
    if (log.at(log.ctx, pos)->serial == serial) return pos;
  }
  return -1;
}

uint8_t convUnread(const ConvLog& log) {
  uint8_t n = 0;
  for (uint8_t pos = 0; pos < log.count; pos++) n += log.at(log.ctx, pos)->unread;
  return n;
}

ConvChange convTrack(ConvTracker& t, const ConvLog& log, const uint8_t* positions, uint8_t count) {
  ConvChange c = { 0, 0 };
  while (c.added_end < count && log.at(log.ctx, positions[count - 1 - c.added_end])->serial > t.last_serial) c.added_end++;
  c.removed_front = t.count - (count - c.added_end);   // messages only ever leave at the front
  t.count = count;
  if (count > 0) t.last_serial = log.at(log.ctx, positions[count - 1])->serial;
  return c;
}

bool convChannelSender(const char* text, char* name, size_t n) {
  const char* colon = strstr(text, ": ");
  if (!colon || colon == text) return false;
  size_t len = colon - text;
  if (len >= CONV_NAME_LEN || len >= n) return false;
  memcpy(name, text, len);
  name[len] = 0;
  return true;
}
