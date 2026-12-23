#include "ChatView.h"

#include <stdio.h>

using namespace uikit;

static const int FIRST_X = 8, FIRST_CHARS = 20;
static const int NEXT_X = FIRST_X + 2 * CHAR_W, NEXT_CHARS = FIRST_CHARS - 2;

// Steps through the lines of one message without storing them
struct LineIter {
  const char* pos;     // rest of the text, NULL after the last line
  uint8_t mark_chars;  // mark plus space on the first line
  uint8_t width;

  const char* line;    // the current line, not terminated
  uint8_t len;

  explicit LineIter(const ChatMsg& msg) {
    mark_chars = msg.mark[0] ? strnlen(msg.mark, sizeof(msg.mark) - 1) + 1 : 0;
    width = FIRST_CHARS - mark_chars;
    pos = msg.text ? msg.text : "";
    while (*pos == ' ') pos++;
  }

  bool next() {
    if (!pos) return false;
    line = pos;
    int n = strnlen(line, width + 1);
    if (n <= width) {
      pos = NULL;
    } else {
      n = width;
      while (n > 0 && line[n] != ' ') n--;
      if (n == 0) n = width;   // a word longer than the line
      pos = line + n;
      while (*pos == ' ') pos++;
      if (!*pos) pos = NULL;
    }
    len = n;
    width = NEXT_CHARS;
    return true;
  }
};

uint8_t chatLineCount(const ChatMsg& msg) {
  uint8_t n = 0;
  for (LineIter it(msg); it.next();) n++;
  return n;
}

// Moves the view as little as possible so that the selected message is visible
// (a tall one fills all rows) and no row is left blank without need.
static void normalize(ChatState& s, const ChatModel& m) {
  if (m.count == 0) {
    s.sel = 0;
    s.row = 0;
    return;
  }
  if (s.sel >= m.count) s.sel = m.count - 1;

  int slack = LIST_ROWS - chatLineCount(m.msgs[s.sel]);   // negative for a tall message
  int lo = slack < 0 ? slack : 0;
  int hi = slack < 0 ? 0 : slack;

  int below = 0, above = 0;   // rows, counted only as far as they matter
  for (int i = s.sel + 1; i < m.count && below < LIST_ROWS; i++) below += chatLineCount(m.msgs[i]);
  for (int i = s.sel - 1; i >= 0 && above < LIST_ROWS; i--) above += chatLineCount(m.msgs[i]);
  if (lo < slack - below) lo = slack - below;
  if (hi > above) hi = above;

  int row = s.row;
  if (row < lo) row = lo;
  if (row > hi) row = hi;     // last: a short conversation starts at the top
  s.row = row;
}

void chatOpen(ChatState& s, const ChatModel& m) {
  s.sel = m.count ? m.count - 1 : 0;
  s.row = m.count ? LIST_ROWS - chatLineCount(m.msgs[s.sel]) : 0;
  normalize(s, m);
}

void chatClamp(ChatState& s, const ChatModel& m, uint8_t removed_front, uint8_t added_end) {
  if (m.count + removed_front <= added_end) {   // it was empty before
    chatOpen(s, m);
    return;
  }
  if (s.sel >= removed_front) {
    s.sel -= removed_front;
  } else {
    s.sel = 0;
    s.row = 0;
  }
  normalize(s, m);
}

void renderChat(DisplayDriver& d, const ChatState& state, const ChatModel& m) {
  ChatState s = state;
  normalize(s, m);

  char buf[12] = "";
  if (m.count > 0) snprintf(buf, sizeof(buf), "%u/%u", s.sel + 1u, (unsigned)m.count);
  drawHeader(d, m.title, buf);
  if (m.count == 0) {
    d.drawTextCentered(SCREEN_W / 2, LIST_Y + 15, "No messages");
    return;
  }

  int i = s.sel, row = s.row;
  while (row > 0 && i > 0) row -= chatLineCount(m.msgs[--i]);

  for (; i < m.count && row < LIST_ROWS; i++) {
    const ChatMsg& msg = m.msgs[i];
    bool first = true;
    for (LineIter it(msg); row < LIST_ROWS && it.next(); row++, first = false) {
      if (row < 0) continue;
      int y = LIST_Y + row * LIST_ROW_H;
      int x = NEXT_X;
      if (first) {
        if (i == s.sel) drawTextClipped(d, 0, y, 1, ">");
        drawTextClipped(d, FIRST_X, y, sizeof(msg.mark) - 1, msg.mark);
        x = FIRST_X + it.mark_chars * CHAR_W;
      }
      drawTextClipped(d, x, y, it.len, it.line);
    }
  }
}

ChatResult chatKey(ChatState& s, const ChatModel& m, char key) {
  normalize(s, m);
  switch ((uint8_t)key) {
    case KEY_LEFT:   return CHAT_PREV;
    case KEY_RIGHT:  return CHAT_NEXT;
    case KEY_CANCEL: return CHAT_EXIT;
    case KEY_ENTER:  return m.count ? CHAT_ACTIONS : CHAT_NONE;
    case KEY_UP:
      if (s.row < 0) {
        s.row++;               // the start of a tall message is still above
      } else if (s.sel > 0) {
        s.sel--;
        s.row -= chatLineCount(m.msgs[s.sel]);
      }
      break;
    case KEY_DOWN: {
      if (m.count == 0) break;
      int lines = chatLineCount(m.msgs[s.sel]);
      if (s.row + lines > LIST_ROWS) {
        s.row--;               // the end of a tall message is still below
      } else if (s.sel + 1 < m.count) {
        s.sel++;
        s.row += lines;
      }
      break;
    }
    default:
      return CHAT_NONE;
  }
  normalize(s, m);
  return CHAT_NONE;
}
