// Text-VCD (choreo scene) parser and scene-clock tests.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#include <cmath>
#include <cstdio>
#include <string>

#include "scene.hpp"

namespace {
int g_fail = 0;
#define CHECK(cond, msg)                                        \
  do {                                                          \
    if (!(cond)) {                                              \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
      g_fail++;                                                 \
    }                                                           \
  } while (0)

const char* kScene =
    "// Choreo version 1\n"
    "mapname testroom\n"
    "fps 30\n"
    "event speak \"top\" { time 0 2 param \"COMBINE_PAIN0\" }\n"
    "actor \"Alyx\" {\n"
    "  channel \"default\" {\n"
    "    event speak \"hello\" { time 1 3 param \"COMBINE_PAIN0\" }\n"
    "    event gesture \"wave\" { time 0.5 1.5 param \"wave\" tags { tag 0.5 } }\n"
    "  }\n"
    "}\n";

void TestParse() {
  xs::demo::Scene scene;
  CHECK(xs::demo::ParseScene(kScene, scene), "parse text VCD");
  CHECK(scene.mapName == "testroom" && scene.fps == 30, "map and fps");
  CHECK(scene.actors.size() == 1 && scene.actors[0].name == "Alyx", "actor");
  CHECK(scene.actors[0].channels.size() == 1 && scene.actors[0].channels[0] == "default",
        "channel");
  CHECK(scene.events.size() == 3, "top-level and actor events");
  CHECK(scene.events[0].type == "speak" && scene.events[0].param == "COMBINE_PAIN0",
        "speak type/param");
  CHECK(scene.events[0].start == 0.f && scene.events[0].end == 2.f, "time range");
  bool actorEvent = false, gesture = false;
  for (const xs::demo::SceneEvent& e : scene.events) {
    if (e.type == "speak" && e.actor == "Alyx" && e.channel == "default") actorEvent = true;
    if (e.type == "gesture" && std::fabs(e.start - 0.5f) < 0.001f) gesture = true;
  }
  CHECK(actorEvent, "actor/channel event");
  CHECK(gesture, "gesture event with tags");
  CHECK(scene.duration >= 3.f, "scene duration");
}

void TestPlayer() {
  xs::demo::Scene scene;
  xs::demo::ParseScene(kScene, scene);
  xs::demo::ScenePlayer p;
  p.Start(scene, 100.0);
  CHECK(p.Running(), "scene running");
  auto t0 = p.Tick(100.2);
  CHECK(t0.size() == 1 && t0[0].type == "speak", "first speak at t=0");
  auto t1 = p.Tick(100.6);
  CHECK(t1.size() == 1 && t1[0].type == "gesture", "gesture at 0.5");
  auto t2 = p.Tick(101.1);
  CHECK(t2.size() == 1 && t2[0].type == "speak" && t2[0].actor == "Alyx", "second speak at 1.0");
  auto t3 = p.Tick(101.2);
  CHECK(t3.empty(), "events fire once");
  p.Tick(104.0);
  CHECK(!p.Running(), "scene finishes after its duration");
}

void PutB(std::vector<uint8_t>& b, uint8_t v) { b.push_back(v); }
void PutS(std::vector<uint8_t>& b, int16_t v) { b.push_back((uint8_t)(v & 0xFF)); b.push_back((uint8_t)((v >> 8) & 0xFF)); }
void PutI(std::vector<uint8_t>& b, uint32_t v) {
  for (int i = 0; i < 4; i++) b.push_back((uint8_t)(v >> (i * 8)));
}
void PutF(std::vector<uint8_t>& b, float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  PutI(b, v);
}
void PutBinEvent(std::vector<uint8_t>& b, uint8_t type, int16_t name, float start, float end,
                 int16_t param, int16_t param2) {
  PutB(b, type);
  PutS(b, name);
  PutF(b, start);
  PutF(b, end);
  PutS(b, param);
  PutS(b, param2);
  PutS(b, 0);
  PutB(b, 0);  // ramp count
  PutB(b, 0);  // flags
  PutF(b, 0);  // distance
  PutB(b, 0);  // rel tags
  PutB(b, 0);  // timing tags
  PutB(b, 0); PutB(b, 0);  // absolute tag types
  PutB(b, 0);  // using relative tag
  PutB(b, 0);  // flex tracks
  if (type == 5) { PutB(b, 0); PutS(b, 0); PutB(b, 0); }  // speak cc type/token/flags
}

void TestBinaryScene() {
  // pool: 0 "", 1 "line", 2 "COMBINE_PAIN0", 3 "Alyx", 4 "default", 5 "smile"
  std::vector<std::string> pool = {"", "line", "COMBINE_PAIN0", "Alyx", "default", "smile"};
  std::vector<uint8_t> b;
  b.push_back('b'); b.push_back('v'); b.push_back('c'); b.push_back('d');
  PutB(b, 4);
  PutI(b, 0);  // CRC
  PutB(b, 1);  // top events
  PutBinEvent(b, 5, 1, 0.f, 2.f, 2, 0);
  PutB(b, 1);  // actors
  PutS(b, 3);  // Alyx
  PutB(b, 1);  // channels
  PutS(b, 4);  // default
  PutB(b, 2);  // events
  PutBinEvent(b, 2, 5, 0.5f, 1.5f, 5, 0);  // expression "smile"
  PutBinEvent(b, 5, 1, 0.2f, 1.8f, 2, 0);  // speak line
  PutB(b, 1);  // channel active
  PutB(b, 1);  // actor active
  PutB(b, 0);  // scene ramp
  PutB(b, 0);  // ignore phonemes
  xs::demo::Scene scene;
  std::string err;
  CHECK(xs::demo::ParseSceneBinary(b, pool, scene, &err), "parse synthetic binary bvcd");
  CHECK(scene.actors.size() == 1 && scene.actors[0].name == "Alyx", "binary actor");
  CHECK(scene.events.size() == 3, "binary events");
  bool speak = false, expr = false;
  for (const auto& e : scene.events) {
    if (e.type == "speak" && e.param == "COMBINE_PAIN0") speak = true;
    if (e.type == "expression" && e.param == "smile") expr = true;
  }
  CHECK(speak && expr, "binary gesture/expression/speak names");
  xs::demo::ScenePlayer p;
  p.Start(scene, 0.0);
  p.Tick(0.6);
  const xs::demo::ActorState* a = nullptr;
  for (const auto& st : p.Actors()) if (st.name == "Alyx") a = &st;
  CHECK(a && a->speaking && a->expression == "smile", "binary events drive actor state");
  xs::demo::Scene bad;
  CHECK(!xs::demo::ParseSceneBinary({1, 2, 3}, pool, bad), "reject non-bvcd data");
}

void TestActorChoreoState() {
  const char* text =
      "mapname testroom\n"
      "actor \"Alyx\" {\n"
      " channel \"default\" {\n"
      "  event gesture \"wave\" { time 0 2 param \"wave\" }\n"
      "  event expression \"smile\" { time 0.5 1.5 param \"smile\" param2 \"0.7\" }\n"
      "  event phoneme \"ah\" { time 0.5 1.5 param \"ah\" param2 \"0.5\" }\n"
      " }\n"
      "}\n"
      "actor \"Barney\" {\n"
      " channel \"default\" { event speak \"line\" { time 0 1.5 param \"COMBINE_PAIN0\" } }\n"
      "}\n";
  xs::demo::Scene scene;
  CHECK(xs::demo::ParseScene(text, scene), "parse choreo state scene");
  xs::demo::ScenePlayer p;
  p.Start(scene, 10.0);
  p.Tick(10.1);
  const xs::demo::ActorState* alyx = nullptr;
  for (const auto& a : p.Actors()) if (a.name == "Alyx") alyx = &a;
  CHECK(alyx && alyx->gesture == "wave", "actor gesture active");
  CHECK(alyx && alyx->speaking == false, "actor not speaking");
  p.Tick(10.6);
  alyx = nullptr;
  for (const auto& a : p.Actors()) if (a.name == "Alyx") alyx = &a;
  CHECK(alyx && alyx->expression == "smile", "actor expression active");
  CHECK(alyx && alyx->flex.count("smile") && std::fabs(alyx->flex.at("smile") - 0.7f) < 0.01f, "expression flex weight");
  CHECK(alyx && alyx->flex.count("phoneme:ah") && std::fabs(alyx->flex.at("phoneme:ah") - 0.5f) < 0.01f, "phoneme flex weight");
  const xs::demo::ActorState* barney = nullptr;
  for (const auto& a : p.Actors()) if (a.name == "Barney") barney = &a;
  CHECK(barney && barney->speaking, "actor speaking state");
  p.Tick(12.2);
  alyx = nullptr;
  for (const auto& a : p.Actors()) if (a.name == "Alyx") alyx = &a;
  CHECK(alyx && alyx->gesture.empty() && alyx->expression.empty(), "expired actor state cleared");
}

void TestDialogueQueue() {
  xs::demo::DialogueQueue q;
  q.Enqueue({"Alyx", "COMBINE_PAIN0", 1.0f, 1, false}, 10.0);
  auto a = q.Tick(10.0);
  CHECK(q.Speaking("Alyx") && a.size() == 1 && a[0].speaker == "Alyx", "first line starts");
  q.Enqueue({"Alyx", "COMBINE_PAIN0", 1.0f, 1, false}, 10.1);
  auto b = q.Tick(10.1);
  CHECK(b.empty() && q.Queued("Alyx") == 1, "same speaker queues while speaking");
  q.Enqueue({"Barney", "COMBINE_PAIN0", 1.0f, 1, false}, 10.2);
  auto c = q.Tick(10.2);
  CHECK(c.size() == 1 && c[0].speaker == "Barney" && q.Speaking("Barney"), "different speaker overlaps");
  q.Enqueue({"Alyx", "COMBINE_PAIN0", 1.0f, 5, true}, 10.3);
  CHECK(q.Speaking("Alyx"), "higher-priority interrupt replaces the active line");
  q.Tick(10.4);  // consume the interrupt start event
  auto started = q.Tick(12.0);
  CHECK(started.size() == 1 && started[0].speaker == "Alyx" && started[0].priority == 1,
        "queued line starts after the active one");
  CHECK(q.Tick(12.1).empty(), "queue is empty after the queued line starts");
}

}  // namespace

int main() {
  TestParse();
  TestPlayer();
  TestBinaryScene();
  TestActorChoreoState();
  TestDialogueQueue();
  if (g_fail == 0) std::printf("scene tests passed\n");
  return g_fail == 0 ? 0 : 1;
}
