#pragma once
#include "aa_gfx.h"

// Cache both pages once per gesture so animation costs only row copies.
class SwipeFrames {
public:
  uint16_t *from = nullptr, *to = nullptr;
  bool active = false, settling = false, vertical = false;
  int offset = 0, direction = 0, startOffset = 0, endOffset = 0;
  uint32_t startedMs = 0;
  int presentedOffset = 0;

  bool begin(const uint16_t *pixels, bool vertically = false) {
    constexpr size_t bytes = AaCanvas::W * AaCanvas::H * 2;
    if (!from) from = (uint16_t *)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!to) to = (uint16_t *)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!from || !to) return false;
    memcpy(from, pixels, bytes);
    active = true;
    settling = false;
    vertical = vertically;
    offset = direction = startOffset = endOffset = 0;
    presentedOffset = 0;
    return true;
  }

  void release(bool commit, uint32_t now) {
    startOffset = offset;
    endOffset = commit ? (offset < 0 ? -AaCanvas::W : AaCanvas::W) : 0;
    startedMs = now;
    settling = true;
  }

  void advance(uint32_t now) {
    if (settling) {
      float t = min(1.0f, (now - startedMs) / 220.0f);
      float eased = 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
      offset = (int)roundf(startOffset + (endOffset - startOffset) * eased);
      if (t >= 1) active = settling = false;
    }
  }

  void compose(uint16_t *pixels, uint32_t now) {
    advance(now);
    int n = min(AaCanvas::W, abs(offset));
    for (int y = 0; y < AaCanvas::H; ++y) {
      uint16_t *dst = pixels + y * AaCanvas::W;
      const uint16_t *a = from + y * AaCanvas::W;
      const uint16_t *b = to + y * AaCanvas::W;
      if (offset < 0) {
        memcpy(dst, a + n, (AaCanvas::W - n) * 2);
        memcpy(dst + AaCanvas::W - n, b, n * 2);
      } else {
        memcpy(dst, b + AaCanvas::W - n, n * 2);
        memcpy(dst + n, a, (AaCanvas::W - n) * 2);
      }
    }
  }
};
