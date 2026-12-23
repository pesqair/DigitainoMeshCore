// Fork settings kept in upstream's companion prefs file, and the carry-over from older fork builds.
#include <gtest/gtest.h>
#include <cstdio>
#include <cstring>
#include <string>

#include "helpers/CompanionNodePrefs.h"

// CommonRadioPrefs.cpp needs a board's target.h, and none of it is used here
bool CommonRadioPrefs::getByKey(const char*, char*, size_t) { return false; }
bool CommonRadioPrefs::setByKey(const char*, const char*) { return false; }

class ReplayStream : public Stream {
  std::string _text;
  size_t _pos = 0;
public:
  explicit ReplayStream(const std::string& text) : _text(text) { }
  int available() override { return (int)(_text.size() - _pos); }
  int read() override { return _pos < _text.size() ? _text[_pos++] : -1; }
  int peek() override { return _pos < _text.size() ? _text[_pos] : -1; }
};

class CaptureStream : public Stream {
  std::string _text;
  size_t emit(long long value) { return add(std::to_string(value)); }
  size_t add(const std::string& s) { _text += s; return s.size(); }
public:
  size_t write(uint8_t value) override { _text.push_back((char)value); return 1; }
  size_t write(const uint8_t* b, size_t n) override { _text.append((const char*)b, n); return n; }
  size_t print(unsigned char v, int = DEC) override { return emit(v); }
  size_t print(int v, int = DEC) override { return emit(v); }
  size_t print(unsigned int v, int = DEC) override { return emit(v); }
  size_t print(long v, int = DEC) override { return emit(v); }
  size_t print(unsigned long v, int = DEC) override { return emit(v); }
  size_t print(long long v, int = DEC) override { return emit(v); }
  size_t print(unsigned long long v, int = DEC) override { return emit(v); }
  size_t print(double v, int digits = 2) override { char b[40]; snprintf(b, sizeof(b), "%.*f", digits, v); return add(b); }
  const std::string& text() const { return _text; }
};

static NodePrefs loadFrom(const std::string& json) {
  NodePrefs p;
  ReplayStream in(json);
  EXPECT_TRUE(p.loadSerial(in));
  p.migrateLegacy();
  return p;
}

TEST(DigitainoPrefs, OldGmtBecomesTzOffset) {
  EXPECT_FLOAT_EQ(-5.0f, loadFrom("{name:\"n\",comp:{gmt:-5,ui_flags:3}}").tz_offset);
  EXPECT_FLOAT_EQ(0.0f, loadFrom("{comp:{gmt:0}}").tz_offset);
}

TEST(DigitainoPrefs, TzOffsetIsKeptWhenThereIsNoOldGmt) {
  EXPECT_FLOAT_EQ(5.5f, loadFrom("{comp:{tz_offset:5.5}}").tz_offset);
  EXPECT_FLOAT_EQ(5.5f, loadFrom("{comp:{tz_offset:5.5,gmt:99}}").tz_offset);   // out of range: ignored
}

TEST(DigitainoPrefs, OldForkFileKeepsUiAndWeatherSettings) {
  NodePrefs p = loadFrom("{name:\"n\",comp:{buzz_q:1,gmt:2,ui_flags:41,wx_bot:4660,wx_alerts:1,wx_loc:1,wx_station:77}}");
  EXPECT_EQ(1, p.buzzer_quiet);
  EXPECT_EQ(41, p.ui_flags);
  EXPECT_EQ(4660, p.wx_bot);
  EXPECT_EQ(1, p.wx_alerts);
  EXPECT_EQ(1, p.wx_loc_mode);
  EXPECT_EQ(77, p.wx_station);
}

TEST(DigitainoPrefs, SaveWritesTzOffsetAndNeverTheOldKey) {
  NodePrefs p = loadFrom("{comp:{gmt:-3,ui_flags:9,wx_station:12}}");
  CaptureStream out;
  ASSERT_TRUE(p.saveSerial(out));
  EXPECT_EQ(std::string::npos, out.text().find("gmt:"));

  NodePrefs again = loadFrom(out.text());
  EXPECT_FLOAT_EQ(-3.0f, again.tz_offset);
  EXPECT_EQ(9, again.ui_flags);
  EXPECT_EQ(12, again.wx_station);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
