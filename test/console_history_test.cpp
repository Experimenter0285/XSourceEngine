// The console's history: submitted lines are kept, Up walks back through them,
// Down forward (ending on an empty line), typing leaves the walk.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#include <cstdio>
#include <cstdlib>
#include <string>

#include "../apps/xs_demo/console.hpp"

namespace {
int failures = 0;
void Check(bool ok, const char* what) {
  std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) failures++;
}
}  // namespace

int main() {
  xs::demo::Console c;
  c.input = "map d1_town_01";
  c.SubmitLine();
  c.input = "sv_gravity 600";
  c.SubmitLine();
  c.input = "noclip";
  c.SubmitLine();
  Check(c.input.empty() && !c.InHistory(), "a submitted line clears the entry");
  c.HistoryPrev();
  Check(c.input == "noclip" && c.InHistory(), "Up brings back the last line");
  c.HistoryPrev();
  c.HistoryPrev();
  Check(c.input == "map d1_town_01", "Up walks back to the first line");
  c.HistoryPrev();
  Check(c.input == "map d1_town_01", "Up at the oldest line stays there");
  c.HistoryNext();
  Check(c.input == "sv_gravity 600", "Down walks forward");
  c.HistoryNext();
  c.HistoryNext();
  Check(c.input.empty() && !c.InHistory(), "Down past the newest line gives an empty entry");
  c.HistoryPrev();
  c.Type("x");
  Check(!c.InHistory(), "typing leaves the history walk");
  // Ctrl+A then typing replaces the entry; Ctrl+V pastes (lines joined with "; ")
  xs::demo::Console e;
  e.input = "old text";
  e.SelectAll();
  e.Type("n");
  Check(e.input == "n" && !e.inputSelected, "typing over a selected entry replaces it");
  e.input = "bind v ";
  e.Paste("noclip");
  Check(e.input == "bind v noclip", "a paste goes to the end of the entry");
  e.SelectAll();
  e.Paste("echo a\necho b\n");
  Check(e.input == "echo a; echo b", "a pasted line break becomes a command separator");
  e.SelectAll();
  e.Backspace();
  Check(e.input.empty(), "backspace on a selected entry clears it");
  // the history is kept in a file across runs
  const char* path = "xs_console_history_test.txt";
  c.SaveHistory(path);
  xs::demo::Console d;
  d.LoadHistory(path);
  Check(d.history.size() == 3 && d.history.back() == "noclip" && d.history.front() == "map d1_town_01",
        "the history comes back from its file in order");
  d.HistoryPrev();
  Check(d.input == "noclip", "the last command of the previous run is one Up away");
  std::remove(path);
  std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
  return failures ? 1 : 0;
}
