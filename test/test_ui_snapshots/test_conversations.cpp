// Which messages belong together, and who a reply goes to. main() is in
// test_ui_snapshots.cpp.

#include <gtest/gtest.h>
#include <string.h>
#include <vector>
#include "Conversations.h"

static const uint8_t ANA[32] = { 0xA1, 1 }, SAM1[32] = { 0x51, 1 }, SAM2[32] = { 0x51, 2 }, LONG1[32] = { 0x77, 1 };
static const uint8_t HIKE[32] = { 0x11 }, RESCUE[32] = { 0x22 };

// A log like the one in UITask: `size` entries, the oldest is overwritten
struct FakeLog {
  size_t size = CONV_MAX;
  std::vector<ConvEntry> v;   // oldest first
  uint32_t serial = 0;

  uint32_t add(const ConvId& id, bool unread = true) {
    if (v.size() == size) v.erase(v.begin());
    v.push_back({ id, ++serial, 1000 + serial, unread });
    return serial;
  }
  ConvLog log() {
    return { (uint8_t)v.size(), [](void* c, uint8_t pos) -> const ConvEntry* {
      auto& v = ((FakeLog*)c)->v;
      EXPECT_LT(pos, v.size());
      return &v[v.size() - 1 - pos];
    }, this };
  }
  std::vector<Conversation> list() {
    Conversation out[CONV_MAX];
    uint8_t n = convList(log(), out);
    return std::vector<Conversation>(out, out + n);
  }
  std::vector<uint32_t> serials(const ConvId& id) {
    uint8_t pos[CONV_MAX];
    uint8_t n = convMessages(log(), id, pos);
    std::vector<uint32_t> r;
    for (uint8_t i = 0; i < n; i++) r.push_back(log().at(this, pos[i])->serial);
    return r;
  }
};

static ConvId hike() { return convChannel(3, HIKE, "#hike"); }
static ConvId ana() { return convPerson(ANA, "Ana"); }

TEST(Conversations, Same) {
  EXPECT_TRUE(convSame(hike(), convChannel(3, HIKE, "renamed")));
  EXPECT_FALSE(convSame(hike(), convChannel(4, HIKE, "#hike")));
  EXPECT_FALSE(convSame(hike(), convChannel(3, RESCUE, "#hike")));   // another channel now has the slot
  EXPECT_TRUE(convSame(convChannel(0, NULL, "a"), convChannel(0, NULL, "b")));
  EXPECT_FALSE(convSame(hike(), convPerson(HIKE, "#hike")));

  EXPECT_TRUE(convSame(ana(), convPerson(ANA, "Ana (new name)")));
  EXPECT_FALSE(convSame(convPerson(SAM1, "Sam"), convPerson(SAM2, "Sam")));
  EXPECT_FALSE(convSame(convPerson(SAM1, "Sam"), convPerson(NULL, "Sam")));
  EXPECT_TRUE(convSame(convPerson(NULL, "Sam"), convPerson(NULL, "Sam")));
  EXPECT_FALSE(convSame(convPerson(NULL, "Sam"), convPerson(NULL, "Ana")));
}

TEST(Conversations, LongNamesAreCutButStayApart) {
  const char* name = "Expedition Base Camp Number One";
  ConvId id = convPerson(LONG1, name);
  EXPECT_EQ((size_t)CONV_NAME_LEN - 1, strlen(id.name));
  EXPECT_FALSE(convSame(id, convPerson(ANA, name)));
}

TEST(Conversations, GroupsAndOrdersByNewest) {
  FakeLog l;
  EXPECT_TRUE(l.list().empty());
  l.add(hike());
  l.add(ana());
  l.add(convPerson(SAM1, "Sam"));
  l.add(convPerson(SAM2, "Sam"));
  l.add(hike(), false);          // sent
  uint32_t last = l.add(convPerson(SAM1, "Sam"));

  auto c = l.list();
  ASSERT_EQ(4u, c.size());
  EXPECT_TRUE(convSame(c[0].id, convPerson(SAM1, "Sam")));
  EXPECT_TRUE(convSame(c[1].id, hike()));
  EXPECT_TRUE(convSame(c[2].id, convPerson(SAM2, "Sam")));
  EXPECT_TRUE(convSame(c[3].id, ana()));
  EXPECT_EQ(2, c[0].unread);
  EXPECT_EQ(1, c[1].unread);
  EXPECT_EQ(1, c[2].unread);
  EXPECT_EQ(1000 + last, c[0].timestamp);
  EXPECT_EQ(5, convUnread(l.log()));

  EXPECT_EQ((std::vector<uint32_t>{ 3, 6 }), l.serials(convPerson(SAM1, "Sam")));
  EXPECT_EQ((std::vector<uint32_t>{ 4 }), l.serials(convPerson(SAM2, "Sam")));
  EXPECT_EQ((std::vector<uint32_t>{ 1, 5 }), l.serials(hike()));
}

TEST(Conversations, SentOnly) {
  FakeLog l;
  l.add(ana(), false);
  auto c = l.list();
  ASSERT_EQ(1u, c.size());
  EXPECT_EQ(0, c[0].unread);
  EXPECT_EQ(0, convUnread(l.log()));
  EXPECT_EQ(1u, l.serials(ana()).size());
}

TEST(Conversations, EveryMessageInItsOwnConversation) {
  FakeLog l;
  for (int i = 0; i < 40; i++) l.add(convChannel(i, HIKE, NULL));
  auto c = l.list();
  ASSERT_EQ((size_t)CONV_MAX, c.size());
  for (int i = 0; i < CONV_MAX; i++) EXPECT_EQ(39 - i, c[i].id.channel_idx);
}

TEST(Conversations, Step) {
  FakeLog l;
  l.add(convPerson(SAM1, "Sam"));
  l.add(convPerson(SAM2, "Sam"));
  l.add(hike());
  auto c = l.list();
  ConvId id = hike();
  EXPECT_FALSE(convStep(c.data(), c.size(), id, -1));
  EXPECT_TRUE(convSame(id, hike()));
  EXPECT_TRUE(convStep(c.data(), c.size(), id, 1));
  EXPECT_TRUE(convSame(id, convPerson(SAM2, "")));
  EXPECT_TRUE(convStep(c.data(), c.size(), id, 1));
  EXPECT_TRUE(convSame(id, convPerson(SAM1, "")));
  EXPECT_FALSE(convStep(c.data(), c.size(), id, 1));
  EXPECT_TRUE(convStep(c.data(), c.size(), id, -1));
  EXPECT_TRUE(convSame(id, convPerson(SAM2, "")));

  id = ana();   // no longer in the log
  EXPECT_TRUE(convStep(c.data(), c.size(), id, 1));
  EXPECT_TRUE(convSame(id, hike()));
  EXPECT_FALSE(convStep(NULL, 0, id, 1));
}

// The selection is kept as a ConvId: its row moves, who it is does not
TEST(Conversations, SelectionSurvivesNewMessages) {
  FakeLog l;
  l.add(ana());
  l.add(hike());
  auto c = l.list();
  ConvId selected = c[1].id;
  l.add(convPerson(SAM1, "Sam"));
  c = l.list();
  EXPECT_EQ(2, convFind(c.data(), c.size(), selected));
  EXPECT_TRUE(convSame(ana(), c[2].id));
  for (int i = 0; i < CONV_MAX; i++) l.add(hike());
  c = l.list();
  EXPECT_EQ(-1, convFind(c.data(), c.size(), selected));
}

TEST(Conversations, SerialsSurviveWrapping) {
  FakeLog l;
  for (int i = 0; i < CONV_MAX; i++) l.add(i % 2 ? hike() : ana());
  EXPECT_EQ(CONV_MAX - 1, convFindSerial(l.log(), 1));
  EXPECT_EQ(CONV_MAX - 2, convFindSerial(l.log(), 2));
  l.add(hike());
  EXPECT_EQ(-1, convFindSerial(l.log(), 1));             // gone, and not mistaken for another
  EXPECT_EQ(CONV_MAX - 1, convFindSerial(l.log(), 2));   // same message, other position
  EXPECT_EQ(-1, convFindSerial(l.log(), 0));
}

TEST(Conversations, Track) {
  FakeLog l;
  ConvTracker t = {};
  auto track = [&](const ConvId& id) {
    uint8_t pos[CONV_MAX];
    uint8_t n = convMessages(l.log(), id, pos);
    return convTrack(t, l.log(), pos, n);
  };
  l.add(hike());
  l.add(ana());
  l.add(hike());
  ConvChange c = track(hike());
  EXPECT_EQ(0, c.removed_front);
  EXPECT_EQ(2, c.added_end);
  c = track(hike());
  EXPECT_EQ(0, c.removed_front);
  EXPECT_EQ(0, c.added_end);

  l.add(ana());                    // of another conversation
  c = track(hike());
  EXPECT_EQ(0, c.added_end);

  while (l.v.size() < l.size) l.add(ana());
  l.add(hike());                   // the oldest one, of this conversation, is dropped
  c = track(hike());
  EXPECT_EQ(1, c.removed_front);
  EXPECT_EQ(1, c.added_end);
  EXPECT_EQ(2, t.count);

  for (size_t i = 0; i < l.size; i++) l.add(hike());   // everything replaced at once
  c = track(hike());
  EXPECT_EQ(2, c.removed_front);
  EXPECT_EQ(CONV_MAX, c.added_end);

  for (size_t i = 0; i < l.size; i++) l.add(ana());    // and nothing left
  c = track(hike());
  EXPECT_EQ(CONV_MAX, c.removed_front);
  EXPECT_EQ(0, c.added_end);
  EXPECT_EQ(0, t.count);
}

TEST(Conversations, ChannelSender) {
  char name[CONV_NAME_LEN];
  ASSERT_TRUE(convChannelSender("Ana: Hello: there", name, sizeof(name)));
  EXPECT_STREQ("Ana", name);
  ASSERT_TRUE(convChannelSender("12345678901234567890123: x", name, sizeof(name)));
  EXPECT_EQ(23u, strlen(name));
  EXPECT_FALSE(convChannelSender("123456789012345678901234: x", name, sizeof(name)));
  EXPECT_FALSE(convChannelSender("no sender", name, sizeof(name)));
  EXPECT_FALSE(convChannelSender("12:30 at the gate", name, sizeof(name)));
  EXPECT_FALSE(convChannelSender(": x", name, sizeof(name)));
  EXPECT_FALSE(convChannelSender("", name, sizeof(name)));
}
