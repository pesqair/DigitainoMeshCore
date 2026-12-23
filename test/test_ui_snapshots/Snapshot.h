#pragma once

// Shared by the test files in this folder.

#include <gtest/gtest.h>
#include <stdlib.h>
#include <filesystem>
#include <string>
#include <helpers/ui/UIScreen.h>
#include "FramebufferDisplay.h"

// PNGs go to $UI_SNAPSHOT_DIR, or .pio/ui-snapshots (pio runs tests from the repo root)
static inline void snapshot(const FramebufferDisplay& d, const char* name) {
  const char* env = getenv("UI_SNAPSHOT_DIR");
  std::filesystem::path dir = env && *env ? env : ".pio/ui-snapshots";
  std::filesystem::create_directories(dir);
  EXPECT_TRUE(d.writePng((dir / (std::string(name) + ".png")).string())) << name;
  EXPECT_EQ(0, d.oob_writes) << name;
}

static constexpr char K_UP = (char)KEY_UP, K_DOWN = (char)KEY_DOWN, K_LEFT = (char)KEY_LEFT, K_RIGHT = (char)KEY_RIGHT;
static constexpr char K_ENTER = (char)KEY_ENTER, K_BACK = (char)KEY_CANCEL;
