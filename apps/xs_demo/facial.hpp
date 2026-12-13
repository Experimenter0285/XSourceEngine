// xs_demo: model-side facial/choreo state. Scene ActorState (gesture,
// expression, phoneme weights, sequence, speaking) is mapped onto the loaded
// NPC model's flex-controller names and sequence slot. The renderer's model
// layer consumes FacialState; this module owns the mapping and filtering.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#pragma once
#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include "scene.hpp"

namespace xs::demo {

struct FacialState {
  std::map<std::string, float> flex;  // flex controller -> 0..1
  std::string gesture;
  std::string expression;
  std::string sequence;
  bool speaking = false;
};

class FacialController {
 public:
  // the controller names the model actually has; an empty list accepts all
  // (a model without parsed flex data still keeps the authored state for
  // diagnostics and a later renderer).
  void SetControllers(std::vector<std::string> names) { controllers_ = std::move(names); }
  const std::vector<std::string>& Controllers() const { return controllers_; }

  void Apply(const ActorState& actor) {
    state_ = FacialState{};
    state_.gesture = actor.gesture;
    state_.expression = actor.expression;
    state_.sequence = actor.sequence;
    state_.speaking = actor.speaking;
    for (const auto& [name, value] : actor.flex) {
      if (!controllers_.empty() &&
          std::find(controllers_.begin(), controllers_.end(), name) == controllers_.end())
        continue;
      state_.flex[name] = std::clamp(value, 0.f, 1.f);
    }
  }
  const FacialState& State() const { return state_; }
  float Flex(const std::string& name) const {
    auto it = state_.flex.find(name);
    return it == state_.flex.end() ? 0.f : it->second;
  }

 private:
  std::vector<std::string> controllers_;
  FacialState state_;
};

}  // namespace xs::demo
