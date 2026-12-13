// xsource: SDL2 platform implementation (P2)
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include "xsource/build_config.hpp"
#include "xsource/platform.hpp"

#include <algorithm>
#include <cmath>

#include <SDL.h>
#include <SDL_vulkan.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace xs::platform {

static SDL_Window* g_window = nullptr;
static SDL_GLContext g_context = nullptr;

bool CreateWindow(const char* title, int width, int height, int& outW, int& outH) {
  if (SDL_Init(SDL_INIT_VIDEO) != 0) {
    SDL_Log("SDL_Init failed: %s", SDL_GetError());
    return false;
  }
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
  // The legacy build is the OpenGL 2.0 version of the engine: every shader
  // there is GLSL 1.10 and no VAO/FBO entry points are required. The full
  // build asks for a 3.3 core context (the 330 shader path) and retries once
  // without the core profile (drivers that only expose compatibility contexts).
  const bool legacy = xs::build::kLegacy;
  const char* prof = std::getenv("XS_GL_PROFILE");
  const bool wantCompat = prof && std::strcmp(prof, "compat") == 0;
  const int major = legacy ? 2 : 3;
  const int minor = legacy ? 0 : 3;
  const int profile = (legacy || wantCompat) ? 0 : SDL_GL_CONTEXT_PROFILE_CORE;
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, profile);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, major);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, minor);
  const int attempts = (legacy || wantCompat) ? 1 : 2;
  for (int attempt = 0; attempt < attempts; attempt++) {
    if (attempt == 1) {
      // the same 3.3 request without the core-profile bit
      SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, 0);
    }
    g_window = SDL_CreateWindow(title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                width, height, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE);
    if (!g_window) continue;
    g_context = SDL_GL_CreateContext(g_window);
    if (g_context) {
      // vsync on by default; can be disabled by env later
      SDL_GL_SetSwapInterval(1);
      outW = width;
      outH = height;
      // hide cursor capture handled by the app
      return true;
    }
    SDL_DestroyWindow(g_window);
    g_window = nullptr;
  }
  std::fprintf(stderr, "SDL_GL_CreateContext failed: %s\n", SDL_GetError());
  if (!legacy)
    std::fprintf(stderr,
                 "the full build needs OpenGL 3.3; use the legacy build for OpenGL 2.0 hardware\n");
  SDL_Quit();
  return false;
}

void* GlProcAddress(const char* name) { return (void*)SDL_GL_GetProcAddress(name); }

bool SetWindowIcon(const uint8_t* rgba, int w, int h) {
  if (!g_window || !rgba || w <= 0 || h <= 0) return false;
  // RGBA32 is SDL's byte order R,G,B,A on every platform (its alias differs
  // between endiannesses; the format constant does not)
  SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormatFrom(
      const_cast<uint8_t*>(rgba), w, h, 32, w * 4, SDL_PIXELFORMAT_RGBA32);
  if (!surface) return false;
  SDL_SetWindowIcon(g_window, surface);
  SDL_FreeSurface(surface);  // SDL_SetWindowIcon copies the icon
  return true;
}

bool CreateWindowVulkan(const char* title, int width, int height, int& outW, int& outH) {
  if (SDL_Init(SDL_INIT_VIDEO) != 0) {
    SDL_Log("SDL_Init failed: %s", SDL_GetError());
    return false;
  }
  g_window = SDL_CreateWindow(title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, width,
                              height, SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE);
  if (!g_window) {
    std::fprintf(stderr, "SDL_CreateWindow (Vulkan) failed: %s\n", SDL_GetError());
    SDL_Quit();
    return false;
  }
  outW = width;
  outH = height;
  return true;
}

std::vector<std::string> VulkanInstanceExtensions() {
  std::vector<std::string> out;
  if (!g_window) return out;
  unsigned int count = 0;
  if (!SDL_Vulkan_GetInstanceExtensions(g_window, &count, nullptr)) return out;
  std::vector<const char*> names(count);
  if (!SDL_Vulkan_GetInstanceExtensions(g_window, &count, names.data())) return out;
  for (const char* n : names) out.emplace_back(n);
  return out;
}

bool CreateVulkanSurface(void* vkInstance, void** outSurface) {
  if (!g_window || !outSurface) return false;
  return SDL_Vulkan_CreateSurface(g_window, (VkInstance)vkInstance,
                                  (VkSurfaceKHR*)outSurface) == SDL_TRUE;
}

void WindowSize(int& w, int& h) {
  w = h = 0;
  if (g_window) SDL_GetWindowSize(g_window, &w, &h);
}

void SwapBuffers() {
  // an OpenGL window swaps its back buffer; a Vulkan window presents in its renderer
  if (g_window && g_context) SDL_GL_SwapWindow(g_window);
}

void PollEvents(FrameEvents& ev) {
  ev.keyCount = 0;
  ev.text.clear();
  // the left button's held state persists across frames (a drag spans many);
  // the events of this frame update it below
  static bool s_leftDown = false;
  ev.leftDown = s_leftDown;
  SDL_Event e;
  while (SDL_PollEvent(&e)) {
    switch (e.type) {
      case SDL_QUIT: ev.quit = true; break;
      case SDL_WINDOWEVENT:
        if (e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
          ev.resized = true;
          ev.width = e.window.data1;
          ev.height = e.window.data2;
        } else if (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
          ev.focusGained = true;
        } else if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
          ev.focusLost = true;
        }
        break;
      case SDL_MOUSEMOTION:
        // the absolute position always (the menu cursor), the delta for the game
        ev.cursorX = e.motion.x;
        ev.cursorY = e.motion.y;
        if (ev.mouseCaptured) {
          ev.mouseX += e.motion.xrel;
          ev.mouseY += e.motion.yrel;
        }
        break;
      case SDL_KEYDOWN:
      case SDL_KEYUP:
        if (ev.keyCount < (int)(sizeof(ev.keys) / sizeof(ev.keys[0])))
          ev.keys[ev.keyCount++] = {e.key.keysym.sym, e.type == SDL_KEYDOWN};
        break;
      case SDL_TEXTINPUT:
        ev.text += e.text.text;
        break;
      case SDL_MOUSEWHEEL:
        // the wheel as the MWHEELUP/MWHEELDOWN keys (335/336): a press and a release
        if (e.wheel.y != 0 && ev.keyCount + 2 <= (int)(sizeof(ev.keys) / sizeof(ev.keys[0]))) {
          const int k = e.wheel.y > 0 ? 335 : 336;
          ev.keys[ev.keyCount++] = {k, true};
          ev.keys[ev.keyCount++] = {k, false};
        }
        break;
      case SDL_MOUSEBUTTONDOWN:
        // every button is also a key for the binds: MOUSE1..MOUSE5 = 330..334
        if (e.button.button >= 1 && e.button.button <= 5 &&
            ev.keyCount < (int)(sizeof(ev.keys) / sizeof(ev.keys[0]))) {
          static const int kMap[6] = {0, 330, 332, 331, 333, 334};  // left, middle, right
          ev.keys[ev.keyCount++] = {kMap[e.button.button], true};
        }
        if (e.button.button == SDL_BUTTON_LEFT) {
          ev.leftPressed = true;
          ev.leftDown = true;
          ev.cursorX = e.button.x;
          ev.cursorY = e.button.y;
        }
        break;
      case SDL_MOUSEBUTTONUP:
        if (e.button.button >= 1 && e.button.button <= 5 &&
            ev.keyCount < (int)(sizeof(ev.keys) / sizeof(ev.keys[0]))) {
          static const int kMap[6] = {0, 330, 332, 331, 333, 334};
          ev.keys[ev.keyCount++] = {kMap[e.button.button], false};
        }
        if (e.button.button == SDL_BUTTON_LEFT) ev.leftDown = false;
        break;
      default: break;
    }
  }
  s_leftDown = ev.leftDown;
  // a frame without motion events still knows where the cursor is
  if (ev.cursorX < 0 && g_window) {
    int mx = 0, my = 0;
    SDL_GetMouseState(&mx, &my);
    ev.cursorX = mx;
    ev.cursorY = my;
  }
}

void SetMouseCapture(bool capture) {
  if (!g_window) return;
  static bool g_capture = false;
  if (capture == g_capture) return;
  SDL_SetRelativeMouseMode(capture ? SDL_TRUE : SDL_FALSE);
  g_capture = capture;
}

double TimeSeconds() {
  static std::chrono::high_resolution_clock::time_point t0 =
      std::chrono::high_resolution_clock::now();
  auto now = std::chrono::high_resolution_clock::now();
  return std::chrono::duration<double>(now - t0).count();
}

bool SetFullscreen(bool on) {
  if (!g_window) return false;
  return SDL_SetWindowFullscreen(g_window, on ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0) == 0;
}

bool SetWindowSize(int w, int h) {
  if (!g_window) return false;
  SDL_SetWindowSize(g_window, w, h);
  return true;
}

bool SetVsync(bool on) { return SDL_GL_SetSwapInterval(on ? 1 : 0) == 0; }

bool SetClipboardText(const std::string& text) { return SDL_SetClipboardText(text.c_str()) == 0; }

std::string GetClipboardText() {
  char* t = SDL_GetClipboardText();
  std::string out = t ? t : "";
  SDL_free(t);
  return out;
}

bool CtrlDown() { return (SDL_GetModState() & KMOD_CTRL) != 0; }
bool ShiftDown() { return (SDL_GetModState() & KMOD_SHIFT) != 0; }

bool SetGammaRamp(float gamma) {
  if (!g_window) return false;
  Uint16 ramp[256];
  const float e = gamma / 2.2f;
  for (int i = 0; i < 256; i++) {
    const float v = std::pow((float)i / 255.f, e);
    ramp[i] = (Uint16)std::lround(std::clamp(v, 0.f, 1.f) * 65535.f);
  }
  return SDL_SetWindowGammaRamp(g_window, ramp, ramp, ramp) == 0;
}

static SDL_AudioDeviceID g_audio = 0;
static AudioCallback g_audioCb = nullptr;
static void* g_audioUser = nullptr;
static int g_audioRate = 0;

static void AudioThunk(void*, Uint8* stream, int len) {
  const int frames = len / (int)(sizeof(float) * 2);
  if (g_audioCb) {
    g_audioCb((float*)stream, frames, g_audioUser);
  } else {
    SDL_memset(stream, 0, (size_t)len);
  }
}

bool AudioOpen(int sampleRate, AudioCallback cb, void* user, std::string* err) {
  if (!SDL_WasInit(SDL_INIT_AUDIO) && SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
    if (err) *err = SDL_GetError();
    return false;
  }
  SDL_AudioSpec want{}, have{};
  want.freq = sampleRate;
  want.format = AUDIO_F32SYS;
  want.channels = 2;
  want.samples = 1024;
  want.callback = AudioThunk;
  g_audioCb = cb;
  g_audioUser = user;
  g_audio = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
  if (!g_audio) {
    if (err) *err = SDL_GetError();
    return false;
  }
  g_audioRate = have.freq;
  SDL_PauseAudioDevice(g_audio, 0);
  return true;
}

void AudioClose() {
  if (g_audio) SDL_CloseAudioDevice(g_audio);
  g_audio = 0;
  g_audioCb = nullptr;
}

int AudioRate() { return g_audioRate; }

void ShutdownWindow() {
  AudioClose();
  if (g_context) SDL_GL_DeleteContext(g_context);
  if (g_window) SDL_DestroyWindow(g_window);
  SDL_Quit();
  g_window = nullptr;
  g_context = nullptr;
}

} // namespace xs::platform
