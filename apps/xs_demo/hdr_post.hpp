// xsource demo: the HDR controls of a map (env_tonemap_controller) and the
// per-frame HDR / bloom bookkeeping of Source's client (viewpostprocess.cpp:
// GetExposureRange, GetBloomAmount, DoPreBloomTonemapping). Facts checked against
// SDK 2013 (game/server/env_tonemap_controller.cpp, game/client/
// c_env_tonemap_controller.cpp, viewpostprocess.cpp); the code is ours.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>

#include "xsource/entity_io.hpp"
#include "xsource/hdr_tonemap.hpp"

namespace xs::demo {

// the client's g_bUseCustomAutoExposureMin/Max, g_bUseCustomBloomScale and
// their values: the map maker's overrides of the mat_autoexposure_* and
// mat_bloomscale cvars, copied from the controller whose data changed last
struct TonemapOverride {
  bool useMin = false, useMax = false, useBloom = false;
  float minExp = 0.f, maxExp = 0.f, bloom = 0.f, bloomMin = 0.f;
};

// env_tonemap_controller. Its inputs: SetAutoExposureMin / Max, UseDefault-
// AutoExposure, SetBloomScale, UseDefaultBloomScale, SetTonemapRate (the cvar
// mat_hdr_manual_tonemap_rate), SetTonemapScale and BlendTonemapScale (the cvar
// mat_hdr_tonemapscale, which the integer-HDR path only displays), and
// SetBloomScaleRange, which never worked in Source (its sscanf takes the
// format and the input in swapped places, so it always reports a syntax error).
class EnvTonemapController : public io::Entity {
 public:
  using SetCvar = std::function<void(const std::string& name, float value)>;
  EnvTonemapController(io::EntityWorld& w, int id, const std::string& cls, TonemapOverride* out, SetCvar setCvar)
      : io::Entity(w, id, cls), out_(out), setCvar_(std::move(setCvar)) {}

  bool AcceptInput(const std::string& input, int, int, const io::Variant& value, int) override {
    auto is = [&](const char* n) { return input.size() == std::char_traits<char>::length(n) &&
                                          std::equal(input.begin(), input.end(), n, [](char a, char b) {
                                            return std::tolower((unsigned char)a) == std::tolower((unsigned char)b);
                                          }); };
    if (is("SetAutoExposureMin")) {
      minExp_ = value.AsFloat();
      useMin_ = true;
    } else if (is("SetAutoExposureMax")) {
      maxExp_ = value.AsFloat();
      useMax_ = true;
    } else if (is("UseDefaultAutoExposure")) {
      useMin_ = useMax_ = false;
    } else if (is("SetBloomScale")) {
      bloom_ = bloomMin_ = value.AsFloat();
      useBloom_ = true;
    } else if (is("UseDefaultBloomScale")) {
      useBloom_ = false;
    } else if (is("SetBloomScaleRange")) {
      std::printf("[hdr] %s received SetBloomScaleRange input without 2 arguments. Syntax: <max bloom> <min bloom>\n",
                  ClassName().c_str());
      return true;
    } else if (is("SetTonemapRate")) {
      if (setCvar_) setCvar_("mat_hdr_manual_tonemap_rate", value.AsFloat());
      return true;
    } else if (is("SetTonemapScale")) {
      if (setCvar_) setCvar_("mat_hdr_tonemapscale", value.AsFloat());
      return true;
    } else if (is("BlendTonemapScale")) {
      // "<target> <seconds>": mat_hdr_tonemapscale is display-only in the
      // integer path, the blend lands on the target
      float target = 1.f, secs = 0.f;
      if (std::sscanf(value.s.c_str(), "%f %f", &target, &secs) == 2 && setCvar_)
        setCvar_("mat_hdr_tonemapscale", target);
      return true;
    } else {
      return false;
    }
    Publish();
    return true;
  }

 private:
  // C_EnvTonemapController::OnDataChanged: all of this controller's fields
  void Publish() {
    if (!out_) return;
    out_->useMin = useMin_;
    out_->useMax = useMax_;
    out_->useBloom = useBloom_;
    out_->minExp = minExp_;
    out_->maxExp = maxExp_;
    out_->bloom = bloom_;
    out_->bloomMin = bloomMin_;
  }

  TonemapOverride* out_;
  SetCvar setCvar_;
  bool useMin_ = false, useMax_ = false, useBloom_ = false;
  float minExp_ = 0.f, maxExp_ = 0.f, bloom_ = 0.f, bloomMin_ = 0.f;
};

inline void RegisterTonemapController(io::EntityWorld& world, TonemapOverride* out,
                                      EnvTonemapController::SetCvar setCvar) {
  world.Register("env_tonemap_controller",
                 [out, setCvar](io::EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<io::Entity> {
                   return std::make_unique<EnvTonemapController>(w, id, c, out, setCvar);
                 });
}

// GetExposureRange: the controller's limits when set (and > 0), else the
// cvars; mat_hdr_uncapexposure opens 0..20; the max is never under the min
inline void ExposureRange(const TonemapOverride& o, float cvarMin, float cvarMax, bool uncap, float& lo, float& hi) {
  lo = o.useMin && o.minExp > 0.f ? o.minExp : cvarMin;
  hi = o.useMax && o.maxExp > 0.f ? o.maxExp : cvarMax;
  if (uncap) {
    hi = 20.f;
    lo = 0.f;
  }
  if (lo > hi) hi = lo;
}

}  // namespace xs::demo
