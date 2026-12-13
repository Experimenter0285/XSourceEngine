// Model-side facial mapping tests: ActorState flex/phoneme/gesture values are
// filtered through the model's flex-controller names and clamped.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#include <cmath>
#include <cstdio>

#include "facial.hpp"

namespace {
int g_fail = 0;
#define CHECK(cond, msg)                                        \
  do {                                                          \
    if (!(cond)) {                                              \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
      g_fail++;                                                 \
    }                                                           \
  } while (0)

void TestFacialMapping() {
  xs::demo::ActorState actor;
  actor.name = "Alyx";
  actor.gesture = "wave";
  actor.expression = "smile";
  actor.sequence = "idle_talk";
  actor.speaking = true;
  actor.flex["smile"] = 0.7f;
  actor.flex["phoneme:ah"] = 1.4f;  // clamped to 1
  actor.flex["unknown"] = 0.5f;

  xs::demo::FacialController face;
  face.SetControllers({"smile", "phoneme:ah"});
  face.Apply(actor);
  CHECK(face.State().gesture == "wave", "gesture mapped");
  CHECK(face.State().expression == "smile", "expression mapped");
  CHECK(face.State().sequence == "idle_talk", "sequence mapped");
  CHECK(face.State().speaking, "speaking mapped");
  CHECK(std::fabs(face.Flex("smile") - 0.7f) < 0.01f, "flex weight mapped");
  CHECK(std::fabs(face.Flex("phoneme:ah") - 1.f) < 0.01f, "flex weight clamped");
  CHECK(face.Flex("unknown") == 0.f, "unknown controller filtered");
  CHECK(face.Controllers().size() == 2, "controller list retained");

  xs::demo::FacialController all;
  all.Apply(actor);
  CHECK(all.Flex("unknown") == 0.5f, "empty controller list accepts all");
}

}  // namespace

int main() {
  TestFacialMapping();
  if (g_fail == 0) std::printf("facial tests passed\n");
  return g_fail == 0 ? 0 : 1;
}
