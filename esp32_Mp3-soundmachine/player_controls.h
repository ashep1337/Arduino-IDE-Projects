#pragma once
#include <stdint.h>

inline int nextVolumePercent(int current) {
  if (current >= 100) return 0;
  return current > 80 ? 100 : current + 20;
}

// Equal decibel increments keep the lower half usable. The audio library
// handles normalized volume 0 as hard mute before evaluating this curve.
inline float playerVolumeDb(float normalized) {
  if (normalized < 0.0f) normalized = 0.0f;
  if (normalized > 1.0f) normalized = 1.0f;
  return -40.0f + 40.0f * normalized;
}

// One press per stable falling edge; a held switch never repeats.
struct ButtonDebounce {
  bool rawPressed = false, pressed = false;
  uint32_t changedAt = 0;
  void begin(bool down, uint32_t now) { rawPressed = pressed = down; changedAt = now; }
  bool update(bool down, uint32_t now) {
    if (down != rawPressed) { rawPressed = down; changedAt = now; }
    if (down != pressed && uint32_t(now - changedAt) >= 25) {
      pressed = down;
      return pressed;
    }
    return false;
  }
};

// Smooth filtered noise: no individual raindrop, patter or splash impulses.
struct RainGenerator {
  uint32_t randomState = 0x6D2B79F5u;
  float fast = 0, mid = 0, intensity = 1, target = 1;
  int16_t sample() {
    randomState ^= randomState << 13;
    randomState ^= randomState >> 17;
    randomState ^= randomState << 5;
    const float noise = float(randomState >> 8) / 8388608.0f - 1.0f;
    fast += 0.27f * (noise - fast);
    mid += 0.065f * (noise - mid);
    if ((randomState & 0x7FFFu) == 0x2000u)
      target = 0.85f + 0.30f * float(randomState >> 24) / 255.0f;
    intensity += 0.00003f * (target - intensity);
    float value = intensity * (0.18f * noise + 0.68f * fast + 0.24f * mid) * 0.65f;
    if (value > 0.95f) value = 0.95f;
    if (value < -0.95f) value = -0.95f;
    return int16_t(value * 32767.0f);
  }
};
