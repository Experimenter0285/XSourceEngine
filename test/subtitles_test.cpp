// Close-caption/sentence parsing and subtitle queue tests.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#include <cstdio>
#include <string>
#include <vector>

#include "subtitles.hpp"

namespace {
int g_fail = 0;
#define CHECK(cond, msg)                                        \
  do {                                                          \
    if (!(cond)) {                                              \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
      g_fail++;                                                 \
    }                                                           \
  } while (0)

std::vector<uint8_t> Utf16Le(const std::string& s) {
  std::vector<uint8_t> b = {0xFF, 0xFE};
  for (char c : s) {
    b.push_back((uint8_t)c);
    b.push_back(0);
  }
  return b;
}

void TestCaptionTable() {
  const std::string text =
      "\"lang\"\n{\n\"Language\" \"English\"\n\"Tokens\"\n{\n"
      "\"NPC_Combine.Pain\" \"<clr:255,0,0>Pain<cr>and <I>hurt<cr>\"\n"
      "\"plain\" \"  plain text  \"\n}\n}\n";
  std::vector<uint8_t> bytes = Utf16Le(text);
  xs::demo::CloseCaptionTable cc;
  CHECK(cc.Load(bytes), "load UTF-16 closecaption table");
  CHECK(cc.Size() == 2, "two caption tokens");
  CHECK(cc.Get("NPC_Combine.Pain") == "Pain\nand hurt", "color/style tags and <cr> resolved");
  CHECK(cc.Get("plain") == "plain text", "caption whitespace trimmed");
  CHECK(cc.Get("missing").empty(), "missing token is empty");

  std::vector<uint8_t> utf8(text.begin(), text.end());
  xs::demo::CloseCaptionTable cc2;
  CHECK(cc2.Load(utf8), "load UTF-8 closecaption table");
  CHECK(cc2.Get("NPC_Combine.Pain") == "Pain\nand hurt", "UTF-8 caption text");
}

void TestSentenceTable() {
  const std::string text =
      "// comment\n"
      "COMBINE_PAIN0 npc/combine_soldier/pain1 {Len 0.30 closecaption NPC_Combine.Pain}\n"
      "NO_CAPTION common/null.wav {Len 0.5}\n";
  xs::demo::SentenceTable st;
  CHECK(st.Load(std::vector<uint8_t>(text.begin(), text.end())), "load sentences.txt");
  CHECK(st.Size() == 2, "two sentence entries");
  const xs::demo::SentenceEntry* e = st.Find("COMBINE_PAIN0");
  CHECK(e && e->caption == "NPC_Combine.Pain", "sentence caption token");
  CHECK(e && e->length > 0.29f && e->length < 0.31f, "sentence Len");
  CHECK(st.CaptionFor("NO_CAPTION").empty(), "sentence without closecaption");
  CHECK(st.SoundFor("COMBINE_PAIN0") == "npc/combine_soldier/pain1", "sentence wave path");
  CHECK(st.SoundFor("NO_CAPTION") == "common/null.wav", "sentence .wav path");
}

void TestCaptionQueue() {
  xs::demo::CaptionQueue q;
  CHECK(!q.Visible(0.0), "empty caption queue hidden");
  q.Show("Pain", 10.0, 2.0);
  CHECK(q.Visible(10.5) && q.Text() == "Pain", "caption visible during its window");
  CHECK(!q.Visible(12.1), "caption expires");
  q.Show("A", 20.0, 5.0);
  q.Show("B", 20.5, 5.0);
  CHECK(q.Text() == "B", "new caption replaces the old one");
  q.Clear();
  CHECK(!q.Visible(21.0), "clear hides the caption");
}

void TestActionCaptionLanguages() {
  CHECK(xs::demo::ActionCaption("english", "fire") == "[gunshot]", "English action caption");
  CHECK(xs::demo::ActionCaption("russian", "fire") == "*выстрел*", "Russian action caption");
  CHECK(xs::demo::ActionCaption("german", "reload") == "[Nachladen]", "German action caption");
  CHECK(xs::demo::ActionCaption("japanese", "switch") == "[武器切り替え]", "Japanese action caption");
  CHECK(xs::demo::ActionCaption("unknown-language", "fire") == "[gunshot]",
        "unknown language falls back to English");
}

}  // namespace

int main() {
  TestCaptionTable();
  TestSentenceTable();
  TestCaptionQueue();
  TestActionCaptionLanguages();
  if (g_fail == 0) std::printf("subtitle tests passed\n");
  return g_fail == 0 ? 0 : 1;
}
