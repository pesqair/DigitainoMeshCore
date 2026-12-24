#include "Card.h"

using namespace uikit;

// The arrows of the display's font
#define ARROW_UP   "\x18"
#define ARROW_DOWN "\x19"

static uint8_t maxTop(const CardModel& m) { return m.count > LIST_ROWS ? m.count - LIST_ROWS : 0; }

static bool selVisible(const CardState& s, const CardModel& m) {
  return s.sel < m.actions && s.sel >= s.top && s.sel < s.top + LIST_ROWS;
}

static void showSel(CardState& s) {
  if (s.top > s.sel) s.top = s.sel;
  if (s.sel - s.top >= LIST_ROWS) s.top = s.sel - LIST_ROWS + 1;
}

// Rows can come and go while the card is open
static void normalize(CardState& s, const CardModel& m) {
  if (s.sel >= m.actions) s.sel = m.actions ? m.actions - 1 : 0;
  if (s.top > maxTop(m)) s.top = maxTop(m);
  // Only from the last action can the view be scrolled away from the selection
  if (m.actions && (s.sel + 1 < m.actions || s.top < s.sel)) showSel(s);
}

void renderCard(DisplayDriver& d, const CardState& state, const CardModel& m) {
  CardState s = state;
  normalize(s, m);

  char arrows[3] = "";
  if (maxTop(m) > 0) {
    arrows[0] = s.top > 0 ? ARROW_UP[0] : ' ';
    arrows[1] = s.top < maxTop(m) ? ARROW_DOWN[0] : ' ';
    arrows[2] = 0;
  }
  drawHeader(d, m.title, arrows);

  for (uint8_t row = 0; row < LIST_ROWS && s.top + row < m.count; row++) {
    uint8_t i = s.top + row;
    if (i < m.actions) {
      drawListRow(d, row, i == s.sel, m.rows[i], m.values ? m.values[i] : NULL);
      continue;
    }
    // Information starts at the edge and one pixel lower, which leaves room for the rule
    int y = LIST_Y + row * LIST_ROW_H + 1;
    if (i == m.actions && row > 0) d.fillRect(0, y - 2, SCREEN_W, 1);
    d.drawTextEllipsized(2, y, SCREEN_W - 2, m.rows[i]);
  }
}

CardResult cardKey(CardState& s, const CardModel& m, char key) {
  normalize(s, m);
  switch ((uint8_t)key) {
    case KEY_DOWN:
      if (s.sel + 1 < m.actions) {
        s.sel++;
        showSel(s);
      } else if (s.top < maxTop(m)) {
        s.top++;
      }
      break;
    case KEY_UP: {
      uint8_t home = m.actions > LIST_ROWS ? m.actions - LIST_ROWS : 0;   // top with the last action in view
      if (s.sel + 1 >= m.actions && s.top > home) {
        s.top--;               // back through the information first
      } else if (s.sel > 0) {
        s.sel--;
        showSel(s);
      }
      break;
    }
    case KEY_ENTER:
      if (selVisible(s, m)) return CARD_ACTION;
      if (m.actions) showSel(s);   // never do something that cannot be seen
      break;
    case KEY_CANCEL:
      return CARD_EXIT;
  }
  return CARD_NONE;
}
