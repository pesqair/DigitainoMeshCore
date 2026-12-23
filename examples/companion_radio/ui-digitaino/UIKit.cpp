#include "UIKit.h"

#include <stdio.h>

namespace uikit {

static bool hasText(const char* s) { return s && s[0]; }

void drawSignalBars(DisplayDriver& d, int x, int y, int bars, bool up_arrow, int H) {
  for (int r = 0; r < 3; r++) {
    int w = up_arrow ? 1 + 2 * r : 5 - 2 * r;
    d.fillRect(x + (5 - w) / 2, y + r, w, 1);
  }
  for (int b = 0; b < 4; b++) {
    int h = H - 6 + 2 * b;
    if (h < 2) h = 2;       // in 7px rows, keep the lowest bar distinct from a stub
    if (b >= bars) h = 1;
    d.fillRect(x + b * 3, y + H - h, 2, h);
  }
}

int snrToBars(int8_t snr_x4) {
  return snr_x4 > 40 ? 4 : snr_x4 > 20 ? 3 : snr_x4 > 0 ? 2 : snr_x4 > -40 ? 1 : 0;
}

void drawBattery(DisplayDriver& d, int x, int y, int percent) {
  if (percent < 0) percent = 0;
  if (percent > 100) percent = 100;
  const int inner_h = BATTERY_H - 5;   // cap, outline and a 1px gap inside it
  int fill = (percent * inner_h + 50) / 100;
  if (percent > 0 && fill == 0) fill = 1;

  d.fillRect(x + 2, y, 4, 1);
  d.drawRect(x, y + 1, BATTERY_W, BATTERY_H - 1);
  if (fill > 0) d.fillRect(x + 2, y + BATTERY_H - 2 - fill, BATTERY_W - 4, fill);
}

void drawTextClipped(DisplayDriver& d, int x, int y, int max_chars, const char* str) {
  char buf[SCREEN_W / CHAR_W + 1];
  int i = 0;
  if (max_chars > (int)sizeof(buf) - 1) max_chars = sizeof(buf) - 1;
  for (; i < max_chars && str[i]; i++) buf[i] = str[i];
  buf[i] = 0;
  d.setCursor(x, y);
  d.print(buf);
}

void drawSplitText(DisplayDriver& d, int x, int y, int right_limit, const char* text, const char* right) {
  int limit = right_limit;
  if (hasText(right)) {
    int max_w = (right_limit - x) / 2;
    int w = d.getTextWidth(right);
    if (w > max_w) w = max_w;
    d.drawTextEllipsized(right_limit - w, y, w, right);
    limit = right_limit - w - CHAR_W;
  }
  if (hasText(text)) d.drawTextEllipsized(x, y, limit - x, text);
}

void drawHeader(DisplayDriver& d, const char* title, const char* right) {
  d.setTextSize(1);
  d.setColor(UIColor::primary_txt);
  d.fillRect(0, HEADER_Y, SCREEN_W, HEADER_H);
  d.setColor(UIColor::window_bkg);
  drawSplitText(d, 2, HEADER_Y + 1, 126, title, right);
  d.setColor(UIColor::primary_txt);
}

void drawListRow(DisplayDriver& d, int row, bool selected, const char* text, const char* right) {
  int y = LIST_Y + row * LIST_ROW_H;
  d.setTextSize(1);
  d.setColor(UIColor::primary_txt);
  if (selected) {
    d.setCursor(0, y);
    d.print(">");
  }
  // Alone, the text may use the last column too: 20 characters fit exactly
  drawSplitText(d, 8, y, hasText(right) ? 126 : SCREEN_W, text, right);
}

void drawListScreen(DisplayDriver& d, const char* title, const char* header_right, const ListSource& src,
                    const ListState& s, const char* empty_text) {
  ListState list = s;
  listClamp(list, src.count, LIST_ROWS);

  char right[12] = "";
  if (!header_right && src.count > 0) snprintf(right, sizeof(right), "%u/%u", list.sel + 1u, (unsigned)src.count);
  drawHeader(d, title, header_right ? header_right : right);

  if (src.count == 0) {
    if (hasText(empty_text)) d.drawTextCentered(SCREEN_W / 2, LIST_Y + 15, empty_text);
    return;
  }
  for (uint8_t row = 0; row < LIST_ROWS && list.top + row < src.count; row++) {
    char text[32] = "";   // longer than a row, so cut text still gets its ellipsis
    right[0] = 0;
    src.row(src.ctx, list.top + row, text, sizeof(text), right, sizeof(right));
    drawListRow(d, row, list.top + row == list.sel, text, right);
  }
}

void listClamp(ListState& s, uint8_t count, uint8_t visible) {
  s.count = count;
  if (count == 0 || visible == 0) {
    s.sel = s.top = 0;
    return;
  }
  if (s.sel >= count) s.sel = count - 1;
  if (s.top > s.sel) s.top = s.sel;
  if (s.sel - s.top >= visible) s.top = s.sel - visible + 1;
  // Do not leave blank rows at the bottom when the list got shorter
  uint8_t max_top = count > visible ? count - visible : 0;
  if (s.top > max_top) s.top = max_top;
}

bool listKey(ListState& s, char key, uint8_t visible) {
  uint8_t k = (uint8_t)key;   // KEY_* are above 0x7F and char may be signed
  if (k == KEY_UP) {
    if (s.sel > 0) s.sel--;
  } else if (k == KEY_DOWN) {
    if (s.sel + 1 < s.count) s.sel++;
  } else {
    return false;
  }
  listClamp(s, s.count, visible);
  return true;
}

static void drawButton(DisplayDriver& d, int mid_x, int y, const char* label, bool selected) {
  int w = d.getTextWidth(label);
  int x = mid_x - w / 2;
  d.setColor(UIColor::primary_txt);
  if (selected) {
    d.fillRect(x - 5, y - 2, w + 9, CHAR_H + 3);
    d.setColor(UIColor::window_bkg);
  }
  d.setCursor(x, y);
  d.print(label);
}

void drawConfirm(DisplayDriver& d, const ConfirmState& s, int y) {
  const char* q = s.question ? s.question : "";
  const int h = 38;
  d.setTextSize(1);
  int tw = d.getTextWidth(q);
  int w = tw + 12;
  if (w < 92) w = 92;
  if (w > 124) w = 124;
  if (tw > w - 10) tw = w - 10;
  int x = (SCREEN_W - w) / 2;

  // Blank one pixel more than the box, so what is behind never touches it
  d.setColor(UIColor::window_bkg);
  d.fillRect(x - 1, y - 1, w + 2, h + 2);
  d.setColor(UIColor::primary_txt);
  d.drawRect(x, y, w, h);
  d.drawTextEllipsized((SCREEN_W - tw) / 2, y + 8, tw, q);

  drawButton(d, SCREEN_W / 2 - 20, y + 23, "No", !s.yes_selected);
  drawButton(d, SCREEN_W / 2 + 20, y + 23, "Yes", s.yes_selected);
  d.setColor(UIColor::primary_txt);
}

ConfirmResult confirmKey(ConfirmState& s, char key) {
  switch ((uint8_t)key) {
    case KEY_UP:
    case KEY_DOWN:
    case KEY_LEFT:
    case KEY_RIGHT:
      s.yes_selected = !s.yes_selected;
      return CONFIRM_NONE;
    case KEY_ENTER:
      return s.yes_selected ? CONFIRM_YES : CONFIRM_NO;
    case KEY_CANCEL:
      return CONFIRM_NO;
    default:
      return CONFIRM_NONE;
  }
}

void formatAge(char* buf, size_t n, uint32_t age_s) {
  uint32_t v;
  char unit;
  if (age_s < 60) { v = age_s; unit = 's'; }
  else if (age_s < 3600) { v = age_s / 60; unit = 'm'; }
  else if (age_s < 86400) { v = age_s / 3600; unit = 'h'; }
  else { v = age_s / 86400; unit = 'd'; }
  if (v > 99) v = 99;
  snprintf(buf, n, "%u%c", (unsigned)v, unit);
}

void formatUnread(char* buf, size_t n, uint32_t unread) {
  if (unread > 99) snprintf(buf, n, "99+");
  else if (unread > 0) snprintf(buf, n, "%u", (unsigned)unread);
  else if (n > 0) buf[0] = 0;
}

void formatUnreadAge(char* buf, size_t n, uint32_t unread, uint32_t age_s) {
  char count[4], age[4];
  formatAge(age, sizeof(age), age_s);
  formatUnread(count, sizeof(count), unread);
  if (count[0]) snprintf(buf, n, "%s %3s", count, age);
  else snprintf(buf, n, "%s", age);
}

}  // namespace uikit
