#include <gtest/gtest.h>

#include <helpers/UTF8Helpers.h>

TEST(UTF8Helpers, KeepsCompleteNameWithinLimit) {
  const char* name = "Example RPT 🔋🇵🇱";

  EXPECT_EQ(24u, mesh::validUtf8PrefixLength(name, 24));
}

TEST(UTF8Helpers, StopsBeforeCodePointCrossingLimit) {
  const char* name = "Example RPT 🔋🇵🇱";

  EXPECT_EQ(20u, mesh::validUtf8PrefixLength(name, 23));
}

TEST(UTF8Helpers, RejectsMalformedAndTruncatedSequences) {
  const char overlong[] = {'A', static_cast<char>(0xC0), static_cast<char>(0xAF), 0};
  const char surrogate[] = {'A', static_cast<char>(0xED), static_cast<char>(0xA0), static_cast<char>(0x80), 0};
  const char out_of_range[] = {'A', static_cast<char>(0xF4), static_cast<char>(0x90), static_cast<char>(0x80), static_cast<char>(0x80), 0};
  const char truncated[] = {'A', static_cast<char>(0xF0), static_cast<char>(0x9F), 0};

  EXPECT_EQ(1u, mesh::validUtf8PrefixLength(overlong, sizeof(overlong)));
  EXPECT_EQ(1u, mesh::validUtf8PrefixLength(surrogate, sizeof(surrogate)));
  EXPECT_EQ(1u, mesh::validUtf8PrefixLength(out_of_range, sizeof(out_of_range)));
  EXPECT_EQ(1u, mesh::validUtf8PrefixLength(truncated, sizeof(truncated)));
}

TEST(UTF8Helpers, RejectsUnexpectedContinuationByte) {
  const char invalid[] = {'A', static_cast<char>(0x80), 'B', 0};

  EXPECT_EQ(1u, mesh::validUtf8PrefixLength(invalid, sizeof(invalid)));
}

static bool validText(const char* bytes, size_t len) {
  return mesh::isValidUtf8TextAndPadding(reinterpret_cast<const uint8_t*>(bytes), len);
}

TEST(UTF8Helpers, AcceptsMessageTextWithPadding) {
  EXPECT_TRUE(validText("hello", 5));
  EXPECT_TRUE(validText("line1\r\n\tline2 \xF0\x9F\x94\x8B\0\0\0", 21));
  EXPECT_TRUE(validText("", 0));
}

TEST(UTF8Helpers, AcceptsExtendedAttemptByteAfterTerminator) {
  EXPECT_TRUE(validText("hi\0\x04\0\0", 6));    // see composeMsgPacket(), attempt > 3
  EXPECT_FALSE(validText("hi\0\x03\0\0", 6));   // attempts 0..3 are never sent this way
  EXPECT_FALSE(validText("hi\0\0\x04\0", 6));   // only valid right after the terminator
}

TEST(UTF8Helpers, RejectsBadMessageText) {
  EXPECT_FALSE(validText("a\x01z", 3));        // control character
  EXPECT_FALSE(validText("a\x80z", 3));        // stray continuation byte
  EXPECT_FALSE(validText("ab\xF0\x9F", 4));    // cut off mid character
}

int main(int argc, char **argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
