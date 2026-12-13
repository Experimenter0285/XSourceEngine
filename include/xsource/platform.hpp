// xsource: platform layer (SDL2 window + OpenGL context + events)
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace xs::platform {

struct KeyEvent {
  int key = 0;        // X-ish keycodes sufficient for demo: 'a'..'z', digits
  bool down = false;
};

// creates a hidden-less visible window with an OpenGL context
bool CreateWindow(const char* title, int width, int height, int& outW, int& outH);

// the window icon: RGBA8, top-down (the game's own resource/game.ico). SDL
// copies the pixels, so the buffer may be freed after the call.
bool SetWindowIcon(const uint8_t* rgba, int w, int h);

// native proc loader for the renderer (SDL_GL_GetProcAddress)
void* GlProcAddress(const char* name);

void SwapBuffers();

// polls events; fills relative mouse motion (if captured) and key events
struct FrameEvents {
  int mouseX = 0, mouseY = 0; // relative
  bool mouseCaptured = false;
  int cursorX = -1, cursorY = -1;  // absolute position in the window
  bool leftPressed = false;        // left button went down this frame
  bool leftDown = false;           // left button state at the end of the frame
  bool quit = false;
  bool resized = false;
  int width = 0, height = 0;
  KeyEvent keys[64];
  int keyCount = 0;
  std::string text;  // characters typed this frame (UTF-8), for the console
  // SDL_WINDOWEVENT_FOCUS_GAINED / _LOST this frame (snd_mute_losefocus)
  bool focusGained = false, focusLost = false;
};
void PollEvents(FrameEvents& ev);
void SetMouseCapture(bool capture);

double TimeSeconds();

// a window for the Vulkan renderer (no OpenGL context): its surface comes from
// CreateVulkanSurface, and the instance extensions it needs from VulkanInstanceExtensions
bool CreateWindowVulkan(const char* title, int width, int height, int& outW, int& outH);
std::vector<std::string> VulkanInstanceExtensions();
// vkInstance is a VkInstance; *outSurface receives a VkSurfaceKHR
bool CreateVulkanSurface(void* vkInstance, void** outSurface);
// the window's size in pixels (the swapchain extent follows it)
void WindowSize(int& w, int& h);

// window mode, size and vertical sync
bool SetFullscreen(bool on);       // desktop fullscreen, or back to the windowed size
bool SetWindowSize(int w, int h);  // the windowed size (applied at once)
bool SetVsync(bool on);
// the display's gamma ramp (Source SetHardwareGammaRamp): out = in^(gamma / 2.2);
// 2.2 restores the identity ramp. Source applies it in fullscreen only.
bool SetGammaRamp(float gamma);
// the system clipboard (UTF-8 text) and the modifier keys held right now
bool SetClipboardText(const std::string& text);
std::string GetClipboardText();
bool CtrlDown();
bool ShiftDown();

// audio output. The callback fills `frames` interleaved stereo float frames at the
// rate AudioRate() returns; `user` is passed through. Returns false with *err when
// there is no output device.
using AudioCallback = void (*)(float* out, int frames, void* user);
bool AudioOpen(int sampleRate, AudioCallback cb, void* user, std::string* err);
void AudioClose();
int AudioRate();

void ShutdownWindow();

} // namespace xs::platform
