// xsource: the video page offers Vulkan only when the build and the machine can
// create it; an OpenGL-only machine cannot even select Vulkan by accident.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include <cstdio>
#include <string>
#include <vector>

#include "settings.hpp"

namespace {

int g_fail = 0;
#define CHECK(cond, msg)                                        \
  do {                                                          \
    if (!(cond)) {                                              \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
      g_fail++;                                                 \
    }                                                           \
  } while (0)

const xs::demo::SettingRow* RendererRow(const std::vector<xs::demo::SettingRow>& rows) {
  for (const auto& row : rows)
    if (row.cvar == "r_api") return &row;
  return nullptr;
}

}  // namespace

int main() {
  using xs::demo::SettingsPage;
  const std::vector<xs::demo::SettingRow> glRows = SettingsPage("video", false);
  const xs::demo::SettingRow* glOnly = RendererRow(glRows);
  CHECK(glOnly != nullptr, "the video page has a renderer row");
  if (glOnly) {
    CHECK(glOnly->values.size() == 1, "OpenGL-only machines get one renderer choice");
    CHECK(glOnly->values[0] == "opengl", "the only choice is OpenGL");
    CHECK(glOnly->names.size() == glOnly->values.size(), "every value has a label");
  }

  const std::vector<xs::demo::SettingRow> fullRows = SettingsPage("video", true);
  const xs::demo::SettingRow* full = RendererRow(fullRows);
  CHECK(full != nullptr, "the full video page has a renderer row");
  if (full) {
    CHECK(full->values.size() == 2, "Vulkan-capable machines get two choices");
    CHECK(full->values[0] == "opengl" && full->values[1] == "vulkan",
          "the choices are OpenGL then Vulkan");
    CHECK(full->names.size() == 2 && full->names[1] == "VULKAN", "Vulkan has a label");
  }

  // A single-item row cannot leave OpenGL when Left or Right is pressed.
  if (glOnly) {
    xs::demo::CVars cvars;
    cvars.Register("r_api", "opengl", "", xs::demo::kCvarArchive);
    xs::demo::ApplyRow(*glOnly, cvars, 1, nullptr);
    CHECK(cvars.Find("r_api") && cvars.Find("r_api")->value == "opengl",
          "Right on the OpenGL-only row keeps OpenGL");
    xs::demo::ApplyRow(*glOnly, cvars, -1, nullptr);
    CHECK(cvars.Find("r_api") && cvars.Find("r_api")->value == "opengl",
          "Left on the OpenGL-only row keeps OpenGL");
  }

  const std::vector<xs::demo::SettingRow> audioRows = SettingsPage("audio", true);
  const xs::demo::SettingRow* cc = nullptr;
  for (const auto& row : audioRows)
    if (row.cvar == "cc_subtitles") cc = &row;
  CHECK(cc != nullptr, "the audio page has the subtitle mode");
  if (cc) {
    CHECK(cc->values.size() == 3 && cc->values[0] == "0" && cc->values[2] == "2",
          "subtitle choices are off/sound/subtitles");
    CHECK(cc->names.size() == 3 && cc->names[0] == "OFF", "subtitle labels are present");
  }

  if (g_fail) {
    std::printf("%d settings checks failed\n", g_fail);
    return 1;
  }
  return 0;
}
