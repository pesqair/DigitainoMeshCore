#include "QuickReplies.h"

#include "../MyMesh.h"

#ifndef PRESET_MSG_1
  #define PRESET_MSG_1 "OK"
#endif
#ifndef PRESET_MSG_2
  #define PRESET_MSG_2 "Help!"
#endif
#ifndef PRESET_MSG_3
  #define PRESET_MSG_3 "On my way"
#endif
#ifndef PRESET_MSG_4
  #define PRESET_MSG_4 "At destination"
#endif
#ifndef PRESET_MSG_5
  #define PRESET_MSG_5 "Yes"
#endif
#ifndef PRESET_MSG_6
  #define PRESET_MSG_6 "No"
#endif
#ifndef PRESET_MSG_7
  #define PRESET_MSG_7 "SOS Emergency"
#endif

#define PRESET_LINES  8                    // in the file
#define PRESET_SLOTS  (PRESET_LINES - 1)   // the last line is reserved and stays blank

static char slots[PRESET_LINES][QUICK_REPLY_MAX_TEXT + 1];

static const char* const DEFAULTS[PRESET_SLOTS] = {
  PRESET_MSG_1, PRESET_MSG_2, PRESET_MSG_3, PRESET_MSG_4, PRESET_MSG_5, PRESET_MSG_6, PRESET_MSG_7
};

// Cuts a text that is too long, but not in the middle of a UTF-8 character
static void setSlot(char* slot, const char* text) {
  int len = strnlen(text, QUICK_REPLY_MAX_TEXT);
  if (text[len]) {
    while (len > 0 && ((uint8_t)text[len] & 0xC0) == 0x80) len--;
  }
  memmove(slot, text, len);
  slot[len] = '\0';
}

static int findFreeSlot() {
  for (int i = 0; i < PRESET_SLOTS; i++) {
    if (!slots[i][0]) return i;
  }
  return -1;
}

// Slot of the index-th reply, or -1
static int slotOf(uint8_t index) {
  for (int i = 0; i < PRESET_SLOTS; i++) {
    if (slots[i][0] && index-- == 0) return i;
  }
  return -1;
}

static File openForReading() {
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  return InternalFS.open("/presets.txt", FILE_O_READ);
#elif defined(RP2040_PLATFORM)
  return LittleFS.open("/presets.txt", "r");
#elif defined(ESP32)
  return SPIFFS.open("/presets.txt", "r", false);
#else
  return File();
#endif
}

void quickRepliesLoad() {
  memset(slots, 0, sizeof(slots));
  for (int i = 0; i < PRESET_SLOTS; i++) setSlot(slots[i], DEFAULTS[i]);

  File f = openForReading();
  if (f) {
    int idx = 0;
    while (idx < PRESET_LINES && f.available()) {
      // Read up to the newline even when the text is full, so the rest of a long line is
      // not taken as the next slot.
      char line[QUICK_REPLY_MAX_TEXT + 2];   // one byte more, to see where it is cut
      size_t len = 0;
      while (f.available()) {
        char ch = f.read();
        if (ch == '\n') break;
        if (ch == '\r') continue;
        if (len < sizeof(line) - 1) line[len++] = ch;
      }
      line[len] = '\0';
      setSlot(slots[idx++], line);
    }
    f.close();
    MESH_DEBUG_PRINTLN("Loaded presets from /presets.txt");
  }

  // Text on the reserved line can't be used: move it to a free slot, or drop it
  char* reserved = slots[PRESET_LINES - 1];
  int slot = findFreeSlot();
  if (reserved[0] && slot >= 0) strcpy(slots[slot], reserved);
  reserved[0] = '\0';
}

static bool writeFile() {
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  File f = InternalFS.open("/presets.txt", FILE_O_WRITE);
  if (f) { f.truncate(0); f.seek(0); }
#elif defined(RP2040_PLATFORM)
  File f = LittleFS.open("/presets.txt", "w");
#elif defined(ESP32)
  File f = SPIFFS.open("/presets.txt", "w", true);
#else
  File f;
#endif
  if (!f) return false;
  for (int i = 0; i < PRESET_LINES; i++) {
    f.print(slots[i]);
    f.print('\n');
  }
  f.close();

  // A full or broken file system may only show in what can be read back
  File r = openForReading();
  if (!r) return false;
  bool same = true;
  for (int i = 0; same && i < PRESET_LINES; i++) {
    for (const char* p = slots[i]; same && *p; p++) same = r.available() && (char)r.read() == *p;
    same = same && r.available() && (char)r.read() == '\n';
  }
  same = same && !r.available();
  r.close();
  return same;
}

// Puts back `before` if the slots can't be saved, in the file too as far as possible
static bool save(const char (&before)[PRESET_LINES][QUICK_REPLY_MAX_TEXT + 1]) {
  if (writeFile()) return true;
  memcpy(slots, before, sizeof(slots));
  writeFile();
  return false;
}

uint8_t quickReplyCount() {
  uint8_t n = 0;
  while (slotOf(n) >= 0) n++;
  return n;
}

const char* quickReplyText(uint8_t index) {
  int slot = slotOf(index);
  return slot >= 0 ? slots[slot] : "";
}

bool quickRepliesFull() { return findFreeSlot() < 0; }

static bool store(int slot, const char* text) {
  if (slot < 0) return false;
  char before[PRESET_LINES][QUICK_REPLY_MAX_TEXT + 1];
  memcpy(before, slots, sizeof(slots));
  setSlot(slots[slot], text);
  return save(before);
}

bool quickReplyAdd(const char* text) { return store(findFreeSlot(), text); }
bool quickReplySet(uint8_t index, const char* text) { return store(slotOf(index), text); }

bool quickReplyDelete(uint8_t index) {
  int slot = slotOf(index);
  if (slot < 0) return false;
  char before[PRESET_LINES][QUICK_REPLY_MAX_TEXT + 1];
  memcpy(before, slots, sizeof(slots));
  for (; slot < PRESET_SLOTS - 1; slot++) strcpy(slots[slot], slots[slot + 1]);
  slots[PRESET_SLOTS - 1][0] = '\0';
  return save(before);
}
