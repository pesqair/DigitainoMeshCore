// The Messages section: list screens, chat thread and keyboard. main() is in
// test_ui_snapshots.cpp.

#include <vector>
#include "ChatView.h"
#include "Keyboard.h"
#include "Snapshot.h"
#include "UIKit.h"

using namespace uikit;

static void belowStatusBar(const FramebufferDisplay& d, const char* name) {
  snapshot(d, name);
  for (int y = 0; y < 14; y++)
    for (int x = 0; x < 128; x++) ASSERT_FALSE(d.lit(x, y)) << name << ": the status bar belongs to the caller";
}

// ---- List screens ----

struct Row { const char* text; const char* right; };

static void fakeRow(void* ctx, uint8_t i, char* text, size_t text_n, char* right, size_t right_n) {
  const Row& r = (*(const std::vector<Row>*)ctx)[i];
  snprintf(text, text_n, "%s", r.text);
  if (r.right) snprintf(right, right_n, "%s", r.right);
}

static void listScene(const char* name, const char* title, const char* right, std::vector<Row> rows, uint8_t sel,
                      const char* empty = "Nothing here") {
  ListSource src = { (uint8_t)rows.size(), fakeRow, &rows };
  ListState s = { src.count, 0, 0 };
  while (s.sel < sel) listKey(s, K_DOWN, LIST_ROWS);
  FramebufferDisplay d;
  drawListScreen(d, title, right, src, s, empty);
  belowStatusBar(d, name);
}

struct Conv { const char* name; uint32_t unread, age_s; };

static void convRow(void* ctx, uint8_t i, char* text, size_t text_n, char* right, size_t right_n) {
  if (i == 0) {
    snprintf(text, text_n, "+ New message");
    return;
  }
  const Conv& c = (*(const std::vector<Conv>*)ctx)[i - 1];
  snprintf(text, text_n, "%s", c.name);
  formatUnreadAge(right, right_n, c.unread, c.age_s);
}

static void chatsScene(const char* name, std::vector<Conv> convs, uint8_t sel) {
  ListSource src = { (uint8_t)(convs.size() + 1), convRow, &convs };
  ListState s = { src.count, 0, 0 };
  while (s.sel < sel) listKey(s, K_DOWN, LIST_ROWS);
  FramebufferDisplay d;
  drawListScreen(d, "Messages", NULL, src, s, NULL);
  belowStatusBar(d, name);
}

TEST(MessageLists, Chats) {
  std::vector<Conv> convs = { { "#hike", 2, 300 }, { "Ana", 12, 2400 }, { "Public", 0, 7200 }, { "Base camp", 0, 10800 },
                              { "Luis", 1, 90000 }, { "#weather", 140, 200000 }, { "Marta", 0, 400000 },
                              { "Jorge", 0, 9000000 } };
  chatsScene("chats-top", convs, 1);
  chatsScene("chats-last", convs, 8);
  chatsScene("chats-long-names", { { "Expedition Base Camp 01", 140, 59 * 60 }, { "Rescue Coordinator West", 3, 300 },
                                   { "Yolanda Quintero Pagan ", 0, 23 * 3600 } }, 1);
  chatsScene("chats-empty", {}, 0);
}

TEST(MessageLists, Actions) {
  std::vector<Row> rows = { { "Reply", 0 }, { "Reply privately", 0 }, { "Details", 0 }, { "Resend", 0 }, { "Find path", 0 } };
  listScene("actions-top", "#hike", NULL, rows, 0);
  listScene("actions-last", "#hike", NULL, rows, 4);
}

TEST(MessageLists, Reply) {
  std::vector<Row> rows = { { "Type a message", 0 }, { "OK", 0 }, { "On my way", 0 }, { "Running late", 0 },
                            { "At the trailhead", 0 }, { "Need a hand here", 0 }, { "Call me when you can please", 0 },
                            { "Send location", 0 }, { "Manage quick replies", 0 } };
  listScene("reply-top", "To #hike", NULL, rows, 0);
  listScene("reply-bottom", "To #hike", NULL, rows, 8);
}

TEST(MessageLists, QuickReplies) {
  listScene("quick-replies", "Quick replies", NULL,
            { { "+ Add", 0 }, { "OK", 0 }, { "On my way", 0 }, { "Running late", 0 }, { "At the trailhead", 0 } }, 2);
  listScene("quick-reply-item", "On my way", NULL, { { "Edit", 0 }, { "Delete", 0 } }, 0);
}

TEST(MessageLists, RecipientPicker) {
  listScene("recipient-channels", "To channel", "People >",
            { { "Public", 0 }, { "#hike", 0 }, { "#weather", 0 }, { "#rescue", 0 }, { "#test", 0 } }, 1);
  listScene("recipient-people", "To person", "< Channels", { { "Ana", 0 }, { "Base camp", 0 }, { "Luis", 0 } }, 0);
  listScene("recipient-people-none", "To person", "< Channels", {}, 0, "No contacts");
}

TEST(MessageLists, Details) {
  std::vector<Row> rows = { { "23-Dec 14:05", 0 }, { "From: Ana", 0 }, { "To: #hike", 0 }, { "Hops: 2", 0 },
                            { "Hop 1: AB", 0 }, { "Hop 2: 3F", 0 }, { "SNR 8.5 RSSI -92", 0 } };
  listScene("details-top", "Details", NULL, rows, 0);
  listScene("details-bottom", "Details", NULL, rows, 6);
}

static bool rowBlank(const FramebufferDisplay& d, int row) {
  for (int y = LIST_Y + row * LIST_ROW_H; y < LIST_Y + row * LIST_ROW_H + CHAR_H; y++)
    for (int x = 0; x < 128; x++)
      if (d.lit(x, y)) return false;
  return true;
}

static void recordRow(void* ctx, uint8_t i, char* text, size_t n, char*, size_t) {
  ((std::vector<int>*)ctx)->push_back(i);
  snprintf(text, n, "Row %u", (unsigned)i);
}

TEST(ListScreen, AsksOnlyForVisibleRows) {
  const struct { uint8_t count; ListState s; std::vector<int> rows; } cases[] = {
    { 0, { 0, 0, 0 }, {} },
    { 1, { 1, 0, 0 }, { 0 } },
    { 4, { 4, 3, 0 }, { 0, 1, 2, 3 } },
    { 9, { 9, 8, 5 }, { 5, 6, 7, 8 } },
    { 9, { 9, 4, 3 }, { 3, 4, 5, 6 } },
    { 2, { 9, 8, 5 }, { 0, 1 } },   // the list got shorter since the last key
  };
  for (auto& c : cases) {
    std::vector<int> seen;
    ListSource src = { c.count, recordRow, &seen };
    FramebufferDisplay d;
    drawListScreen(d, "Title", NULL, src, c.s, "Empty");
    EXPECT_EQ(c.rows, seen) << (int)c.count;
    EXPECT_EQ(0, d.oob_writes);
    for (int r = 0; r < LIST_ROWS && c.count; r++) EXPECT_EQ(r >= (int)c.rows.size(), rowBlank(d, r));
  }
}

TEST(ListScreen, TwentyCharactersFitWithoutEllipsis) {
  FramebufferDisplay got, want;
  drawListRow(got, 0, false, "Manage quick replies", "");
  want.setCursor(8, LIST_Y);
  want.print("Manage quick replies");
  EXPECT_TRUE(got.same(want));
  EXPECT_EQ(0, got.oob_writes);
}

TEST(ListScreen, EmptyShowsTextAndNoPosition) {
  ListSource src = { 0, recordRow, NULL };
  ListState s = { 0, 0, 0 };
  FramebufferDisplay d, header, no_text;
  drawListScreen(d, "Title", NULL, src, s, "Empty");
  drawListScreen(no_text, "Title", NULL, src, s, NULL);
  drawHeader(header, "Title", NULL);
  EXPECT_TRUE(no_text.same(header));
  EXPECT_FALSE(d.same(header));
}

TEST(UIKit, FormatUnreadAge) {
  const struct { uint32_t unread, age; const char* out; } cases[] = {
    { 0, 300, "5m" }, { 2, 300, "2  5m" }, { 12, 2400, "12 40m" }, { 99, 5, "99  5s" }, { 100, 9000000, "99+ 99d" },
  };
  for (auto& c : cases) {
    char buf[8];
    formatUnreadAge(buf, sizeof(buf), c.unread, c.age);
    EXPECT_STREQ(c.out, buf);
  }
}

// ---- Chat ----

static ChatMsg msg(const char* text, const char* mark = "") {
  ChatMsg m = {};
  m.text = text;
  snprintf(m.mark, sizeof(m.mark), "%s", mark);
  return m;
}

static ChatModel model(const char* title, const std::vector<ChatMsg>& v) {
  return { title, (uint8_t)v.size(), v.data() };
}

static void chatPress(ChatState& s, const ChatModel& m, char key, int times = 1) {
  while (times-- > 0) EXPECT_EQ(CHAT_NONE, chatKey(s, m, key));
}

static void chatScene(const char* name, const ChatState& s, const ChatModel& m) {
  FramebufferDisplay d;
  renderChat(d, s, m);
  belowStatusBar(d, name);
}

static const char* TEXT_160 =
    "Trail update: the bridge at mile 4 is out, take the north fork and cross at the old mill. "
    "Water is high but passable. Meet at the shelter by 5pm and bring rope.";

static std::vector<ChatMsg> channelThread() {
  return { msg("Ana: Anyone at the trailhead yet?", "<AB>"), msg("Luis: 10 min away", "<3F>"),
           msg("Me: Parking now", "(2)"), msg("Ana: Great, see you there", "<AB>"), msg("Me: OK", "(-)") };
}

TEST(Chat, Snapshots) {
  ChatState s;
  std::vector<ChatMsg> v = channelThread();
  ChatModel m = model("#hike", v);
  chatOpen(s, m);
  EXPECT_EQ(4, s.sel);
  chatScene("chat-channel", s, m);
  chatPress(s, m, K_UP, 2);
  chatScene("chat-channel-middle", s, m);
  chatPress(s, m, K_UP, 9);
  EXPECT_EQ(0, s.sel);
  chatScene("chat-channel-oldest", s, m);

  v = { msg("Are you coming tonight?"), msg("Yes, around 8", "(D)"), msg("Bring the maps please"), msg("Will do", "(D)") };
  m = model("Ana", v);
  chatOpen(s, m);
  chatScene("chat-direct", s, m);

  v = { msg("Hi") };
  m = model("Expedition Base Camp 01", v);
  chatOpen(s, m);
  chatScene("chat-single-short", s, m);

  m = model("#hike", {});
  chatOpen(s, m);
  chatScene("chat-empty", s, m);
}

TEST(Chat, TallMessageSnapshots) {
  ASSERT_EQ(160u, strlen(TEXT_160));
  std::vector<ChatMsg> v = { msg("Luis: Morning", "<3F>"), msg(TEXT_160, "<AB>"), msg("Me: Thanks", "(1)") };
  ChatModel m = model("#hike", v);
  int lines = chatLineCount(v[1]);
  ASSERT_GT(lines, 6);
  ChatState s;
  chatOpen(s, m);
  chatPress(s, m, K_UP);
  EXPECT_EQ(1, s.sel);
  EXPECT_EQ(LIST_ROWS - lines, s.row);   // coming from below shows the end first
  chatScene("chat-tall-end", s, m);
  chatPress(s, m, K_UP, (lines - LIST_ROWS) / 2);
  chatScene("chat-tall-middle", s, m);
  chatPress(s, m, K_UP, lines - LIST_ROWS - (lines - LIST_ROWS) / 2);
  EXPECT_EQ(1, s.sel);
  EXPECT_EQ(0, s.row);
  chatScene("chat-tall-start", s, m);
}

TEST(Chat, LineCounts) {
  const struct { const char* mark; const char* text; int lines; } cases[] = {
    { "", "", 1 },
    { "", "Hi", 1 },
    { "", "12345678901234567890", 1 },                           // exactly 20
    { "", "123456789012345678901", 2 },                          // one more, no space
    { "", "1234567890123456789 1", 2 },
    { "", "12345678901234567890 ", 1 },                          // only a space is left over
    { "", "12345678901234567890 123456789012345678", 2 },        // 20 + 18
    { "", "12345678901234567890 1234567890123456789", 3 },
    { "<AB>", "123456789012345", 1 },                            // 5 + 15
    { "<AB>", "1234567890123456", 2 },
    { "<AB>", "", 1 },
    { "", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", 3 },   // 56 = 20 + 18 + 18
    { "", "see aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", 3 },       // the 36-letter word starts on line 2
    { "", "   ", 1 },
    { "", "    12345678901234567890", 1 },
  };
  for (auto& c : cases) EXPECT_EQ(c.lines, chatLineCount(msg(c.text, c.mark))) << c.mark << "|" << c.text << "|";
  EXPECT_EQ(1, chatLineCount(msg(NULL)));
}

TEST(Chat, WrappedLinesAreDrawnWhereExpected) {
  std::vector<ChatMsg> v = { msg("Ana: Anyone at the trailhead yet?", "<AB>") };
  ChatModel m = model("#hike", v);
  ChatState s;
  chatOpen(s, m);
  FramebufferDisplay got, want;
  renderChat(got, s, m);
  drawHeader(want, "#hike", "1/1");
  const struct { int x, y; const char* t; } parts[] = {
    { 0, 25, ">" }, { 8, 25, "<AB> Ana: Anyone at" }, { 20, 35, "the trailhead yet?" },
  };
  for (auto& p : parts) {
    want.setCursor(p.x, p.y);
    want.print(p.t);
  }
  EXPECT_TRUE(got.same(want));
}

TEST(Chat, KeysAndNoWrap) {
  std::vector<ChatMsg> v = channelThread();
  ChatModel m = model("#hike", v);
  ChatState s;
  chatOpen(s, m);
  ChatState before = s;
  chatPress(s, m, K_DOWN, 3);
  EXPECT_EQ(before.sel, s.sel);
  EXPECT_EQ(before.row, s.row);
  EXPECT_EQ(CHAT_ACTIONS, chatKey(s, m, K_ENTER));
  EXPECT_EQ(CHAT_PREV, chatKey(s, m, K_LEFT));
  EXPECT_EQ(CHAT_NEXT, chatKey(s, m, K_RIGHT));
  EXPECT_EQ(CHAT_EXIT, chatKey(s, m, K_BACK));
  EXPECT_EQ(before.sel, s.sel);
  for (int i = 3; i >= 0; i--) {
    chatPress(s, m, K_UP);
    EXPECT_EQ(i, s.sel);
  }
  chatPress(s, m, K_UP, 3);
  EXPECT_EQ(0, s.sel);
  EXPECT_EQ(0, s.row);

  ChatModel none = model("#hike", {});
  chatOpen(s, none);
  chatPress(s, none, K_UP);
  chatPress(s, none, K_DOWN);
  EXPECT_EQ(CHAT_NONE, chatKey(s, none, K_ENTER));
  EXPECT_EQ(CHAT_NEXT, chatKey(s, none, K_RIGHT));
  EXPECT_EQ(CHAT_EXIT, chatKey(s, none, K_BACK));
}

TEST(Chat, TallMessageScrollsLineByLineBothWays) {
  std::vector<ChatMsg> v = { msg("One"), msg(TEXT_160, "<AB>"), msg("Three") };
  ChatModel m = model("Ana", v);
  int lines = chatLineCount(v[1]);
  ChatState s;
  chatOpen(s, m);
  chatPress(s, m, K_UP);
  for (int row = LIST_ROWS - lines; row <= 0; row++) {
    EXPECT_EQ(1, s.sel);
    EXPECT_EQ(row, s.row);
    chatPress(s, m, K_UP);
  }
  EXPECT_EQ(0, s.sel);
  chatPress(s, m, K_DOWN);
  for (int row = 0; row >= LIST_ROWS - lines; row--) {
    EXPECT_EQ(1, s.sel);
    EXPECT_EQ(row, s.row);
    chatPress(s, m, K_DOWN);
  }
  EXPECT_EQ(2, s.sel);
}

TEST(Chat, OpensAtTheEndOfATallNewestMessage) {
  std::vector<ChatMsg> v = { msg("One"), msg(TEXT_160) };
  ChatModel m = model("Ana", v);
  ChatState s;
  chatOpen(s, m);
  EXPECT_EQ(1, s.sel);
  EXPECT_EQ(LIST_ROWS - chatLineCount(v[1]), s.row);
}

// Whatever is pressed: the selection is visible and no row is wasted
TEST(Chat, ViewIsAlwaysFilledAndShowsTheSelection) {
  std::vector<ChatMsg> v;
  for (int i = 0; i < 16; i++) v.push_back(msg(TEXT_160 + (i * 53) % 160, i % 3 ? "<AB>" : ""));
  ChatModel m = model("#hike", v);
  ChatState s;
  chatOpen(s, m);
  for (int step = 0; step < 400; step++) {
    chatPress(s, m, step < 200 ? K_UP : K_DOWN);
    int lines = chatLineCount(v[s.sel]);
    if (lines <= LIST_ROWS) {
      EXPECT_GE(s.row, 0);
      EXPECT_LE(s.row + lines, LIST_ROWS);
    } else {
      EXPECT_LE(s.row, 0);
      EXPECT_GE(s.row + lines, LIST_ROWS);
    }
    FramebufferDisplay d;
    renderChat(d, s, m);
    EXPECT_EQ(0, d.oob_writes);
    for (int r = 0; r < LIST_ROWS; r++) EXPECT_FALSE(rowBlank(d, r)) << step;
    if (step == 199) EXPECT_EQ(0, s.sel);
  }
  EXPECT_EQ(15, s.sel);
}

TEST(Chat, ClampKeepsTheSelectedMessage) {
  std::vector<ChatMsg> v = channelThread();
  ChatModel m = model("#hike", v);
  ChatState s;
  chatOpen(s, m);
  chatPress(s, m, K_UP, 2);
  EXPECT_EQ(2, s.sel);
  int row = s.row;

  v.push_back(msg("Ana: New", "<AB>"));         // added only
  m = model("#hike", v);
  chatClamp(s, m, 0, 1);
  EXPECT_EQ(2, s.sel);
  EXPECT_EQ(row, s.row);

  v.erase(v.begin());                           // oldest dropped, newest added
  v.push_back(msg("Ana: Newer", "<AB>"));
  m = model("#hike", v);
  chatClamp(s, m, 1, 1);
  EXPECT_EQ(1, s.sel);
  EXPECT_STREQ("Me: Parking now", v[s.sel].text);

  v.erase(v.begin(), v.begin() + 3);            // the selected one is gone
  m = model("#hike", v);
  chatClamp(s, m, 3, 0);
  EXPECT_EQ(0, s.sel);

  m = model("#hike", {});
  chatClamp(s, m, (uint8_t)v.size(), 0);
  EXPECT_EQ(0, s.sel);
  v = channelThread();                          // first messages in an empty chat
  m = model("#hike", v);
  chatClamp(s, m, 0, (uint8_t)v.size());
  EXPECT_EQ(4, s.sel);
}

TEST(Chat, ClampKeepsTheReadingPositionInATallMessage) {
  std::vector<ChatMsg> v = { msg("One"), msg(TEXT_160) };
  ChatModel m = model("Ana", v);
  ChatState s;
  chatOpen(s, m);
  chatPress(s, m, K_UP, 2);
  int row = s.row;
  v.erase(v.begin());
  v.push_back(msg("Three"));
  m = model("Ana", v);
  chatClamp(s, m, 1, 1);
  EXPECT_EQ(0, s.sel);
  EXPECT_EQ(row, s.row);
}

// ---- Keyboard ----

static void kbScene(const char* name, const KeyboardState& s, const char* target = "To #hike", const char* action = "send") {
  FramebufferDisplay d;
  renderKeyboard(d, s, target, action);
  snapshot(d, name);
}

static KbResult kbPress(KeyboardState& s, char key, int times = 1) {
  KbResult r = KB_NONE;
  while (times-- > 0) r = keyboardKey(s, key);
  return r;
}

static KeyboardState kbAt(uint8_t row, uint8_t col, const char* text = "", uint8_t layer = KB_LOWER) {
  KeyboardState s;
  keyboardOpen(s, text, 160);
  s.row = row;
  s.col = col;
  s.layer = layer;
  return s;
}

TEST(Keyboard, Snapshots) {
  kbScene("keyboard-empty", kbAt(0, 0));
  kbScene("keyboard-lower", kbAt(1, 4, "On my way"));
  kbScene("keyboard-upper", kbAt(1, 4, "On my way", KB_UPPER));
  kbScene("keyboard-symbols", kbAt(1, 4, "On my way", KB_SYMBOLS));
  kbScene("keyboard-two-lines", kbAt(2, 6, "Running late, be there by 5"));
  kbScene("keyboard-full", kbAt(0, 6, TEXT_160), "To Expedition Base Camp 01");
  const char* names[] = { "layer", "space", "del", "action" };
  const uint8_t cols[] = { 0, 3, 6, 9 };
  for (int k = 0; k < 4; k++) kbScene((std::string("keyboard-wide-") + names[k]).c_str(), kbAt(4, cols[k], "On my way"));
  kbScene("keyboard-save", kbAt(3, 9, "On my way"), "Quick reply", "save");
}

TEST(Keyboard, DiscardConfirm) {
  const struct { const char* name; uint8_t row; } cases[] = {
    { "keyboard-discard", 1 }, { "keyboard-discard-digit-selected", 3 }, { "keyboard-discard-space-selected", 4 } };
  for (auto& c : cases) {
    FramebufferDisplay d;
    renderKeyboard(d, kbAt(c.row, 4, "Running late, be there by 5"), "To #hike", "send");
    drawConfirm(d, { "Discard text?", false }, KB_CONFIRM_Y);
    snapshot(d, c.name);
  }
}

TEST(Keyboard, EdgesWrap) {
  KeyboardState s = kbAt(0, 0);
  kbPress(s, K_LEFT);
  EXPECT_EQ(9, s.col);
  kbPress(s, K_RIGHT);
  EXPECT_EQ(0, s.col);
  kbPress(s, K_UP);
  EXPECT_EQ(4, s.row);
  kbPress(s, K_DOWN);
  EXPECT_EQ(0, s.row);
  // Along the wide keys: four presses go all the way round, in both directions
  s = kbAt(4, 0, "x");
  std::vector<KbResult> right, left;
  for (int i = 0; i < 4; i++) {
    kbPress(s, K_RIGHT);
    KeyboardState probe = s;
    right.push_back(kbPress(probe, K_ENTER));
  }
  EXPECT_EQ((std::vector<KbResult>{ KB_NONE, KB_NONE, KB_SUBMIT, KB_NONE }), right);
  EXPECT_EQ(0, s.col);
  for (int i = 0; i < 4; i++) {
    kbPress(s, K_LEFT);
    KeyboardState probe = s;
    left.push_back(kbPress(probe, K_ENTER));
  }
  EXPECT_EQ((std::vector<KbResult>{ KB_SUBMIT, KB_NONE, KB_NONE, KB_NONE }), left);
}

TEST(Keyboard, DownToAWideKeyAndBackUpKeepsTheColumn) {
  for (uint8_t col = 0; col < 10; col++) {
    KeyboardState s = kbAt(3, col, "ab");
    kbPress(s, K_DOWN);
    EXPECT_EQ(4, s.row);
    KeyboardState hit = s;
    KbResult r = kbPress(hit, K_ENTER);
    if (col < 2) EXPECT_EQ(KB_UPPER, hit.layer);
    else if (col < 6) EXPECT_STREQ("ab ", hit.text);
    else if (col < 8) EXPECT_STREQ("a", hit.text);
    else EXPECT_EQ(KB_SUBMIT, r);
    kbPress(s, K_UP);
    EXPECT_EQ(3, s.row);
    EXPECT_EQ(col, s.col);
  }
}

TEST(Keyboard, TypingReachesEveryAsciiCharacter) {
  KeyboardState s = kbAt(4, 0);
  std::string typed;
  for (int layer = 0; layer < KB_LAYERS; layer++) {
    EXPECT_EQ(layer, s.layer);
    KeyboardState t = s;
    for (t.row = 0; t.row < 4; t.row++)
      for (t.col = 0; t.col < 10; t.col++) kbPress(t, K_ENTER);
    EXPECT_EQ(40, t.len);
    typed += t.text;
    kbPress(s, K_ENTER);   // the layer key
  }
  EXPECT_EQ(KB_LOWER, s.layer);
  EXPECT_EQ("qwertyuiopasdfghjkl'zxcvbnm,.?1234567890", typed.substr(0, 40));
  for (char c = '!'; c <= '~'; c++) EXPECT_NE(std::string::npos, typed.find(c)) << c;
}

TEST(Keyboard, DeleteAndLimits) {
  KeyboardState s = kbAt(4, 6);
  kbPress(s, K_ENTER);
  EXPECT_EQ(0, s.len);
  EXPECT_STREQ("", s.text);

  keyboardOpen(s, "abcdef", 4);   // too long: cut
  EXPECT_STREQ("abcd", s.text);
  kbPress(s, K_ENTER);            // q
  s.row = 4;
  s.col = 3;
  kbPress(s, K_ENTER);            // space
  EXPECT_STREQ("abcd", s.text);
  s.col = 6;
  kbPress(s, K_ENTER);
  EXPECT_STREQ("abc", s.text);
  s.row = s.col = 0;
  kbPress(s, K_ENTER, 5);
  EXPECT_STREQ("abcq", s.text);

  keyboardOpen(s, NULL, 255);
  EXPECT_EQ(160, s.max_len);
  kbPress(s, K_ENTER, 200);
  EXPECT_EQ(160, s.len);
  EXPECT_EQ(160u, strlen(s.text));
}

TEST(Keyboard, Utf8CharactersStayWhole) {
  KeyboardState s;
  keyboardOpen(s, "a\xC3\xB1\xF0\x9F\x91\x8D", 160);
  s.row = 4;
  s.col = 6;
  kbPress(s, K_ENTER);
  EXPECT_STREQ("a\xC3\xB1", s.text);
  kbPress(s, K_ENTER);
  EXPECT_STREQ("a", s.text);
  keyboardOpen(s, "a\xC3\xB1", 2);
  EXPECT_STREQ("a", s.text);
  EXPECT_EQ(1, s.len);
}

TEST(Keyboard, SubmitNeedsTextAndBackChangesNothing) {
  KeyboardState s = kbAt(4, 9);
  EXPECT_EQ(KB_NONE, kbPress(s, K_ENTER));
  s = kbAt(4, 9, "x");
  EXPECT_EQ(KB_SUBMIT, kbPress(s, K_ENTER));
  EXPECT_STREQ("x", s.text);
  for (uint8_t row = 0; row < 5; row++) {
    s = kbAt(row, 7, "hello", KB_SYMBOLS);
    KeyboardState before = s;
    EXPECT_EQ(KB_BACK, kbPress(s, K_BACK));
    EXPECT_EQ(0, memcmp(&before, &s, sizeof(s)));
  }
}

TEST(Keyboard, EveryStateStaysOnScreen) {
  for (const char* text : { "", "hello", TEXT_160 })
    for (uint8_t layer = 0; layer < KB_LAYERS; layer++)
      for (uint8_t row = 0; row < 5; row++)
        for (uint8_t col = 0; col < 10; col++) {
          FramebufferDisplay d;
          renderKeyboard(d, kbAt(row, col, text, layer), "To Expedition Base Camp 01", "send");
          EXPECT_EQ(0, d.oob_writes);
        }
}
