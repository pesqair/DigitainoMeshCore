#include "RequestView.h"

using namespace uikit;

void renderRequest(DisplayDriver& d, const RequestModel& m) {
  drawHeader(d, m.title, NULL);
  if (m.waiting) {
    d.drawTextCentered(SCREEN_W / 2, LIST_Y + 15, m.waiting);
    return;
  }
  const int y = LIST_Y + 1;   // as the information lines of a card
  uint8_t max = m.primary ? REQUEST_LINES - 1 : REQUEST_LINES;
  for (uint8_t i = 0; i < m.count && i < max; i++) {
    d.drawTextEllipsized(2, y + i * LIST_ROW_H, SCREEN_W - 2, m.lines[i]);
  }
  if (m.primary) d.drawTextCentered(SCREEN_W / 2, y + max * LIST_ROW_H, m.primary);
}

RequestResult requestKey(const RequestModel& m, char key) {
  switch ((uint8_t)key) {
    case KEY_CANCEL: return REQUEST_EXIT;
    case KEY_ENTER:  return m.waiting ? REQUEST_NONE : m.primary ? REQUEST_PRIMARY : REQUEST_EXIT;
    default:         return REQUEST_NONE;
  }
}
