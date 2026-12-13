// xsource: tests of the moving brush entities (func_door, func_button,
// func_movelinear, func_brush) on a synthetic entity world (no game data).
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "xsource/brush_entities.hpp"

namespace {
int g_fail = 0;
#define CHECK(cond, msg)                                        \
  do {                                                          \
    if (!(cond)) {                                              \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
      g_fail++;                                                 \
    }                                                           \
  } while (0)

bool Near(float a, float b, float eps = 0.05f) { return std::fabs(a - b) <= eps; }

// counts the inputs it receives, by name
struct Counter : xs::io::Entity {
  using Entity::Entity;
  std::vector<std::string> got;
  bool AcceptInput(const std::string& input, int, int, const xs::io::Variant&, int) override {
    got.push_back(input);
    return true;
  }
  int Count(const std::string& n) const {
    int c = 0;
    for (const auto& g : got) c += g == n;
    return c;
  }
};

using KV = std::vector<std::pair<std::string, std::string>>;
}  // namespace

int main() {
  using namespace xs;
  io::BrushHost host;
  std::vector<std::string> sounds;
  host.modelBounds = [](int, Vec3& mn, Vec3& mx) {
    mn = Vec3(-33, -3, -65);  // a 64 x 4 x 128 slab (+1 of engine bloat on each side)
    mx = Vec3(33, 3, 65);
    return true;
  };
  host.emitSound = [&](int, const std::string& s, const Vec3&) { sounds.push_back(s); };

  io::EntityWorld w;
  io::RegisterBrushEntities(w, &host);
  w.Register("test_counter", [](io::EntityWorld& ww, int id, const std::string& c) -> std::unique_ptr<io::Entity> {
    return std::make_unique<Counter>(ww, id, c);
  });
  const int counter = w.Spawn("test_counter", {{"targetname", "count"}});
  const int door = w.Spawn("func_door", KV{{"targetname", "door1"}, {"model", "*1"}, {"origin", "100 0 0"},
                                           {"movedir", "-90 0 0"}, {"speed", "100"}, {"wait", "2"}, {"lip", "8"},
                                           {"noise1", "Doors.Move1"}, {"noise2", "Doors.FullOpen1"},
                                           {"OnFullyOpen", "count,Opened,,0,-1"}, {"OnFullyClosed", "count,Closed,,0,-1"}});
  const int button = w.Spawn("func_button", KV{{"model", "*2"}, {"origin", "0 0 0"}, {"spawnflags", "1024"},
                                               {"speed", "40"}, {"wait", "1"}, {"lip", "4"},
                                               {"OnPressed", "count,Pressed,,0,-1"}, {"OnIn", "count,In,,0,-1"},
                                               {"OnOut", "count,Out,,0,-1"}});
  const int mover = w.Spawn("func_movelinear", KV{{"targetname", "lift"}, {"model", "*3"}, {"origin", "0 0 0"},
                                                  {"movedir", "0 90 0"}, {"MoveDistance", "200"}, {"speed", "50"},
                                                  {"OnFullyOpen", "count,LiftTop,,0,-1"}});
  const int wall = w.Spawn("func_brush", KV{{"targetname", "wall"}, {"model", "*4"}, {"Solidity", "0"}});
  w.ActivateAll();
  auto* d = static_cast<io::BrushEntity*>(w.Get(door));
  auto* b = static_cast<io::BrushEntity*>(w.Get(button));
  auto* m = static_cast<io::BrushEntity*>(w.Get(mover));
  auto* br = static_cast<io::BrushEntity*>(w.Get(wall));
  auto* cnt = static_cast<Counter*>(w.Get(counter));
  CHECK(d && d->Model() == 1, "the door's model");
  CHECK(Near(d->Origin().z, 0.f), "the door starts closed");

  // the door: pos2 = pos1 + up * (128 - 8) = z 120 at 100 u/s (1.2 s)
  double t = 0.0;
  w.Input("door1", "Open", io::Variant::Void(), io::kNoEntity, io::kNoEntity);
  CHECK(!sounds.empty() && sounds.back() == "Doors.Move1", "noise1 when the door starts");
  auto run = [&](double until) {
    while (t < until - 1e-9) {
      t += 0.015;
      w.Update(t);
    }
  };
  run(0.6);
  CHECK(d->Moving() && d->Origin().z > 50.f && d->Origin().z < 70.f, "halfway at 0.6 s");
  run(1.25);
  CHECK(!d->Moving() && Near(d->Origin().z, 120.f), "open: up 120 (the extent less the lip)");
  CHECK(cnt->Count("Opened") == 1, "OnFullyOpen fired once");
  run(3.1);
  CHECK(!d->Moving(), "still open before the wait of 2 s is over");
  run(3.35);
  CHECK(d->Moving(), "the door returns after its wait of 2 s");
  run(4.7);
  CHECK(Near(d->Origin().z, 0.f) && cnt->Count("Closed") == 1, "closed again, OnFullyClosed");

  // the button: +use, in by 64 - 4 = 60 along x at 40 u/s (1.5 s), out after 1 s
  CHECK(b->PlayerUse(w.PlayerId()), "the button takes +use");
  CHECK(cnt->Count("Pressed") == 0, "OnPressed is queued (fires on the next update)");
  run(t + 0.03);
  CHECK(cnt->Count("Pressed") == 1, "OnPressed");
  run(t + 1.6);
  CHECK(Near(b->Origin().x, 60.f) && cnt->Count("In") == 1, "pressed in, OnIn");
  run(t + 2.7);
  CHECK(Near(b->Origin().x, 0.f) && cnt->Count("Out") == 1, "back out after the wait, OnOut");

  // the mover: SetPosition 0.5 = 100 along +y
  w.Input("lift", "SetPosition", io::Variant::Float(0.5f), io::kNoEntity, io::kNoEntity);
  run(t + 2.1);
  CHECK(Near(m->Origin().y, 100.f) && cnt->Count("LiftTop") == 0, "lift halfway, not fully open");
  w.Input("lift", "Open", io::Variant::Void(), io::kNoEntity, io::kNoEntity);
  run(t + 2.1);
  CHECK(Near(m->Origin().y, 200.f) && cnt->Count("LiftTop") == 1, "lift open, OnFullyOpen");

  // func_brush: Disable hides it and (Solidity 0) makes it passable
  CHECK(br->Drawn() && br->IsSolid(), "the wall starts on");
  w.Input("wall", "Disable", io::Variant::Void(), io::kNoEntity, io::kNoEntity);
  CHECK(!br->Drawn() && !br->IsSolid(), "disabled: hidden, not solid");
  w.Input("wall", "Toggle", io::Variant::Void(), io::kNoEntity, io::kNoEntity);
  CHECK(br->Drawn() && br->IsSolid(), "toggled back on");

  // the angle helpers: Source's AngleVectors
  const Vec3 up = io::AngleForward(Vec3(-90, 0, 0));
  CHECK(Near(up.z, 1.f, 1e-4f), "movedir -90 0 0 points up");
  const Vec3 y = io::AngleForward(Vec3(0, 90, 0));
  CHECK(Near(y.y, 1.f, 1e-4f), "movedir 0 90 0 points along +y");

  if (g_fail) {
    std::printf("%d failure(s)\n", g_fail);
    return 1;
  }
  std::printf("brush movers: all checks passed\n");
  return 0;
}
