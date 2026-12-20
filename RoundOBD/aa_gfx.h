#pragma once

#include <Arduino.h>
#include <Arduino_GFX_Library.h>
#include <esp_heap_caps.h>
#include <math.h>
#include <stdint.h>
#include <string.h>
#include "aa_fonts.h"

// ============================================================================
// AaCanvas — Zero-Tear Big-Endian RGB565 PSRAM Anti-Aliased 2D Canvas Engine
// Renders 466x466 frames with true SDF anti-aliasing & 4bpp FreeType fonts,
// then streams the entire frame in ONE atomic 80MHz QSPI DMA burst.
// ============================================================================
class AaCanvas {
public:
  static constexpr int W = 466;
  static constexpr int H = 466;
  static constexpr float DEG2RAD = 0.0174532925f;

  uint16_t *fb = nullptr;     // Big-Endian RGB565 framebuffer (PSRAM)
  uint16_t *fbRot = nullptr;  // Lazy-allocated 90/270 deg transpose buffer
  int clipX0 = 0, clipY0 = 0, clipX1 = W - 1, clipY1 = H - 1;

  bool begin() {
    if (!fb) {
      fb = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    resetClip();
    return fb != nullptr;
  }

  static inline uint16_t rgb(uint8_t r, uint8_t g, uint8_t b) {
    return ((uint16_t)(r & 0xF8) << 8) | ((uint16_t)(g & 0xFC) << 3) | (b >> 3);
  }

  static inline uint16_t bswap(uint16_t v) { return (uint16_t)((v >> 8) | (v << 8)); }

  // Fast 5-bit (0..32) SWAR RGB565 alpha blend (native little-endian inputs)
  static inline uint16_t blend565(uint16_t bg, uint16_t fg, uint8_t a32) {
    if (a32 == 0) return bg;
    if (a32 >= 32) return fg;
    uint32_t b = (bg | ((uint32_t)bg << 16)) & 0x07E0F81Fu;
    uint32_t f = (fg | ((uint32_t)fg << 16)) & 0x07E0F81Fu;
    uint32_t r = ((b * (32u - a32) + f * a32) >> 5) & 0x07E0F81Fu;
    return (uint16_t)(r | (r >> 16));
  }

  inline void setClip(int x0, int y0, int x1, int y1) {
    clipX0 = max(0, x0); clipY0 = max(0, y0);
    clipX1 = min(W - 1, x1); clipY1 = min(H - 1, y1);
  }

  inline void resetClip() { clipX0 = 0; clipY0 = 0; clipX1 = W - 1; clipY1 = H - 1; }

  inline void blendPx(int x, int y, uint16_t fgLe, uint8_t a32) {
    if (x < clipX0 || x > clipX1 || y < clipY0 || y > clipY1 || a32 == 0) return;
    uint16_t *p = &fb[y * W + x];
    if (a32 >= 32) {
      *p = bswap(fgLe);
    } else {
      uint16_t bgLe = bswap(*p);
      *p = bswap(blend565(bgLe, fgLe, a32));
    }
  }

  inline void blendPxFast(int x, int y, uint16_t fgLe, uint16_t fgBe, uint8_t a32) {
    uint16_t *p = &fb[y * W + x];
    if (a32 >= 32) {
      *p = fgBe;
    } else if (a32 > 0) {
      *p = bswap(blend565(bswap(*p), fgLe, a32));
    }
  }

  void clear(uint16_t colLe) {
    if (!fb) return;
    if (colLe == 0) {
      memset(fb, 0, (size_t)W * H * 2);
      return;
    }
    uint16_t be = bswap(colLe);
    uint32_t pair = ((uint32_t)be << 16) | be;
    uint32_t *p32 = (uint32_t *)fb;
    size_t n = ((size_t)W * H) / 2;
    for (size_t i = 0; i < n; i++) p32[i] = pair;
  }

  void fillRect(int x, int y, int w, int h, uint16_t colLe, uint8_t a32 = 32) {
    int x0 = max(clipX0, x), y0 = max(clipY0, y);
    int x1 = min(clipX1, x + w - 1), y1 = min(clipY1, y + h - 1);
    if (x0 > x1 || y0 > y1 || a32 == 0) return;
    uint16_t be = bswap(colLe);
    if (a32 >= 32) {
      for (int yy = y0; yy <= y1; yy++) {
        uint16_t *row = &fb[yy * W + x0];
        int cnt = x1 - x0 + 1;
        for (int i = 0; i < cnt; i++) row[i] = be;
      }
    } else {
      for (int yy = y0; yy <= y1; yy++) {
        uint16_t *row = &fb[yy * W + x0];
        int cnt = x1 - x0 + 1;
        for (int i = 0; i < cnt; i++) row[i] = bswap(blend565(bswap(row[i]), colLe, a32));
      }
    }
  }

  void fillCircle(float cx, float cy, float r, uint16_t colLe, uint8_t alpha32 = 32) {
    if (r <= 0.1f || alpha32 == 0) return;
    int x0 = max(clipX0, (int)floorf(cx - r - 1.5f));
    int x1 = min(clipX1, (int)ceilf(cx + r + 1.5f));
    int y0 = max(clipY0, (int)floorf(cy - r - 1.5f));
    int y1 = min(clipY1, (int)ceilf(cy + r + 1.5f));
    uint16_t be = bswap(colLe);
    float rIn = max(0.0f, r - 0.8f);
    float rOut = r + 0.8f;
    float rIn2 = rIn * rIn;
    float rOut2 = rOut * rOut;
    for (int y = y0; y <= y1; y++) {
      float dy = (float)y - cy;
      float dy2 = dy * dy;
      for (int x = x0; x <= x1; x++) {
        float dx = (float)x - cx;
        float d2 = dx * dx + dy2;
        if (d2 >= rOut2) continue;
        if (d2 <= rIn2) {
          blendPxFast(x, y, colLe, be, alpha32);
        } else {
          float cov = (rOut - sqrtf(d2)) * (1.0f / 1.6f);
          uint8_t a = (uint8_t)(cov * alpha32 + 0.5f);
          if (a > 0) blendPxFast(x, y, colLe, be, a);
        }
      }
    }
  }

  void drawCircle(float cx, float cy, float r, float thickness, uint16_t colLe, uint8_t alpha32 = 32) {
    if (r <= 0.5f || thickness <= 0.1f || alpha32 == 0) return;
    float halfW = thickness * 0.5f;
    float rOuter = r + halfW + 0.8f;
    float rInner = max(0.0f, r - halfW - 0.8f);
    float rOuter2 = rOuter * rOuter;
    float rInner2 = rInner * rInner;
    int x0 = max(clipX0, (int)floorf(cx - rOuter - 1.0f));
    int x1 = min(clipX1, (int)ceilf(cx + rOuter + 1.0f));
    int y0 = max(clipY0, (int)floorf(cy - rOuter - 1.0f));
    int y1 = min(clipY1, (int)ceilf(cy + rOuter + 1.0f));
    uint16_t be = bswap(colLe);
    for (int y = y0; y <= y1; y++) {
      float dy = (float)y - cy;
      float dy2 = dy * dy;
      for (int x = x0; x <= x1; x++) {
        float dx = (float)x - cx;
        float d2 = dx * dx + dy2;
        if (d2 > rOuter2 || d2 < rInner2) continue;
        float dist = fabsf(sqrtf(d2) - r) - halfW;
        if (dist >= 0.8f) continue;
        uint8_t a = (dist <= -0.8f) ? alpha32 : (uint8_t)(((0.8f - dist) * (1.0f / 1.6f)) * alpha32 + 0.5f);
        if (a > 0) blendPxFast(x, y, colLe, be, a);
      }
    }
  }

  void fillRoundRect(float x, float y, float w, float h, float rad, uint16_t colLe, uint8_t alpha32 = 32) {
    if (w <= 0 || h <= 0 || alpha32 == 0) return;
    rad = min(rad, min(w * 0.5f, h * 0.5f));
    float cx = x + w * 0.5f, cy = y + h * 0.5f;
    float bx = w * 0.5f - rad, by = h * 0.5f - rad;
    int x0 = max(clipX0, (int)floorf(x - 1.0f));
    int x1 = min(clipX1, (int)ceilf(x + w + 1.0f));
    int y0 = max(clipY0, (int)floorf(y - 1.0f));
    int y1 = min(clipY1, (int)ceilf(y + h + 1.0f));
    uint16_t be = bswap(colLe);
    for (int yy = y0; yy <= y1; yy++) {
      float qy = fabsf((float)yy - cy) - by;
      float qyPos = qy > 0.0f ? qy : 0.0f;
      for (int xx = x0; xx <= x1; xx++) {
        float qx = fabsf((float)xx - cx) - bx;
        float qxPos = qx > 0.0f ? qx : 0.0f;
        float d;
        if (qx > 0.0f || qy > 0.0f) d = sqrtf(qxPos * qxPos + qyPos * qyPos) - rad;
        else d = max(qx, qy) - rad;
        if (d >= 0.75f) continue;
        uint8_t a = (d <= -0.75f) ? alpha32 : (uint8_t)(((0.75f - d) * (1.0f / 1.5f)) * alpha32 + 0.5f);
        if (a > 0) blendPxFast(xx, yy, colLe, be, a);
      }
    }
  }

  void drawRoundRect(float x, float y, float w, float h, float rad, float strokeW, uint16_t colLe, uint8_t alpha32 = 32) {
    if (w <= 0 || h <= 0 || strokeW <= 0.1f || alpha32 == 0) return;
    rad = min(rad, min(w * 0.5f, h * 0.5f));
    float cx = x + w * 0.5f, cy = y + h * 0.5f;
    float bx = w * 0.5f - rad, by = h * 0.5f - rad;
    float halfW = strokeW * 0.5f;
    int x0 = max(clipX0, (int)floorf(x - halfW - 1.5f));
    int x1 = min(clipX1, (int)ceilf(x + w + halfW + 1.5f));
    int y0 = max(clipY0, (int)floorf(y - halfW - 1.5f));
    int y1 = min(clipY1, (int)ceilf(y + h + halfW + 1.5f));
    uint16_t be = bswap(colLe);
    for (int yy = y0; yy <= y1; yy++) {
      float qy = fabsf((float)yy - cy) - by;
      float qyPos = qy > 0.0f ? qy : 0.0f;
      for (int xx = x0; xx <= x1; xx++) {
        float qx = fabsf((float)xx - cx) - bx;
        float qxPos = qx > 0.0f ? qx : 0.0f;
        float sdf;
        if (qx > 0.0f || qy > 0.0f) sdf = sqrtf(qxPos * qxPos + qyPos * qyPos) - rad;
        else sdf = max(qx, qy) - rad;
        float d = fabsf(sdf) - halfW;
        if (d >= 0.75f) continue;
        uint8_t a = (d <= -0.75f) ? alpha32 : (uint8_t)(((0.75f - d) * (1.0f / 1.5f)) * alpha32 + 0.5f);
        if (a > 0) blendPxFast(xx, yy, colLe, be, a);
      }
    }
  }

  void drawThickLine(float x0, float y0, float x1, float y1, float w, uint16_t colLe, bool roundCap = true, uint8_t alpha32 = 32) {
    if (w <= 0.1f || alpha32 == 0) return;
    float halfW = w * 0.5f;
    float dx = x1 - x0, dy = y1 - y0;
    float len2 = dx * dx + dy * dy;
    if (len2 < 0.0001f) {
      fillCircle(x0, y0, halfW, colLe, alpha32);
      return;
    }
    float invLen = 1.0f / sqrtf(len2);
    float ux = dx * invLen, uy = dy * invLen;
    float len = len2 * invLen;

    float pad = halfW + 1.5f;
    int bx0 = max(clipX0, (int)floorf(min(x0, x1) - pad));
    int bx1 = min(clipX1, (int)ceilf(max(x0, x1) + pad));
    int by0 = max(clipY0, (int)floorf(min(y0, y1) - pad));
    int by1 = min(clipY1, (int)ceilf(max(y0, y1) + pad));
    uint16_t be = bswap(colLe);

    for (int py = by0; py <= by1; py++) {
      float ry = (float)py - y0;
      for (int px = bx0; px <= bx1; px++) {
        float rx = (float)px - x0;
        float proj = rx * ux + ry * uy;
        float d;
        if (roundCap) {
          float t = constrain(proj, 0.0f, len);
          float ex = rx - t * ux;
          float ey = ry - t * uy;
          d = sqrtf(ex * ex + ey * ey) - halfW;
        } else {
          float perp = fabsf(rx * (-uy) + ry * ux) - halfW;
          float along = max(-proj, proj - len);
          d = max(perp, along);
        }
        if (d >= 0.75f) continue;
        uint8_t a = (d <= -0.75f) ? alpha32 : (uint8_t)(((0.75f - d) * (1.0f / 1.5f)) * alpha32 + 0.5f);
        if (a > 0) blendPxFast(px, py, colLe, be, a);
      }
    }
  }

  // Anti-aliased tapered motorsport needle / Braun clock hand
  void drawTaperedHand(float cx, float cy, float deg, float backLen, float frontLen,
                       float backW, float frontW, uint16_t colLe, uint8_t alpha32 = 32) {
    float rad = deg * DEG2RAD;
    float ux = cosf(rad), uy = sinf(rad);
    float maxW = max(backW, frontW) * 0.5f + 2.0f;
    float xA = cx - ux * backLen, yA = cy - uy * backLen;
    float xB = cx + ux * frontLen, yB = cy + uy * frontLen;
    int bx0 = max(clipX0, (int)floorf(min(xA, xB) - maxW));
    int bx1 = min(clipX1, (int)ceilf(max(xA, xB) + maxW));
    int by0 = max(clipY0, (int)floorf(min(yA, yB) - maxW));
    int by1 = min(clipY1, (int)ceilf(max(yA, yB) + maxW));
    float totalLen = backLen + frontLen;
    float invTotal = (totalLen > 0.01f) ? (1.0f / totalLen) : 0.0f;
    uint16_t be = bswap(colLe);

    for (int py = by0; py <= by1; py++) {
      float ry = (float)py - cy;
      for (int px = bx0; px <= bx1; px++) {
        float rx = (float)px - cx;
        float along = rx * ux + ry * uy;
        float endDist = max(-backLen - along, along - frontLen);
        if (endDist >= 0.8f) continue;
        float t = constrain((along + backLen) * invTotal, 0.0f, 1.0f);
        float hw = (backW + (frontW - backW) * t) * 0.5f;
        float perp = fabsf(rx * (-uy) + ry * ux) - hw;
        float d = max(perp, endDist);
        if (d >= 0.75f) continue;
        uint8_t a = (d <= -0.75f) ? alpha32 : (uint8_t)(((0.75f - d) * (1.0f / 1.5f)) * alpha32 + 0.5f);
        if (a > 0) blendPxFast(px, py, colLe, be, a);
      }
    }
  }

  // Exact SDF Anti-Aliased Thick Arc (smooth 11-18px RPM bars, 7px Chrono ring, 24h IKEA ring)
  void drawThickArc(float cx, float cy, float r, float startDeg, float endDeg,
                    float width, uint16_t colLe, bool roundCap = true, uint8_t alpha32 = 32) {
    float span = endDeg - startDeg;
    if (span <= 0.15f || width <= 0.1f || alpha32 == 0) return;
    if (span >= 359.5f) {
      drawCircle(cx, cy, r, width, colLe, alpha32);
      return;
    }

    float halfW = width * 0.5f;
    float rOuter = r + halfW + 1.0f;
    float rInner = max(0.0f, r - halfW - 1.0f);
    float rOuter2 = rOuter * rOuter;
    float rInner2 = rInner * rInner;

    // Normalize startDeg into [0, 360)
    float s0 = fmodf(startDeg, 360.0f);
    if (s0 < 0.0f) s0 += 360.0f;

    float sx = cx + cosf(startDeg * DEG2RAD) * r;
    float sy = cy + sinf(startDeg * DEG2RAD) * r;
    float ex = cx + cosf(endDeg * DEG2RAD) * r;
    float ey = cy + sinf(endDeg * DEG2RAD) * r;

    int bx0 = max(clipX0, (int)floorf(cx - rOuter - 1.0f));
    int bx1 = min(clipX1, (int)ceilf(cx + rOuter + 1.0f));
    int by0 = max(clipY0, (int)floorf(cy - rOuter - 1.0f));
    int by1 = min(clipY1, (int)ceilf(cy + rOuter + 1.0f));
    uint16_t be = bswap(colLe);
    float radPerDeg = DEG2RAD * r;

    for (int y = by0; y <= by1; y++) {
      float dy = (float)y - cy;
      float dy2 = dy * dy;
      for (int x = bx0; x <= bx1; x++) {
        float dx = (float)x - cx;
        float d2 = dx * dx + dy2;
        if (d2 > rOuter2 || d2 < rInner2) continue;

        float ang = atan2f(dy, dx) * 57.2957795f;
        if (ang < 0.0f) ang += 360.0f;
        float rel = ang - s0;
        if (rel < 0.0f) rel += 360.0f;

        float d;
        if (rel <= span) {
          d = fabsf(sqrtf(d2) - r) - halfW;
        } else if (roundCap) {
          // Only check end-cap circles near start/end angles
          float dStart = hypotf((float)x - sx, (float)y - sy) - halfW;
          float dEnd   = hypotf((float)x - ex, (float)y - ey) - halfW;
          d = min(dStart, dEnd);
        } else {
          float angGap = min(rel - span, 360.0f - rel);
          float arcDist = angGap * radPerDeg;
          float radDist = fabsf(sqrtf(d2) - r) - halfW;
          d = max(radDist, arcDist);
        }

        if (d >= 0.75f) continue;
        uint8_t a = (d <= -0.75f) ? alpha32 : (uint8_t)(((0.75f - d) * (1.0f / 1.5f)) * alpha32 + 0.5f);
        if (a > 0) blendPxFast(x, y, colLe, be, a);
      }
    }
  }

  void fillTriangle(float x0, float y0, float x1, float y1, float x2, float y2, uint16_t colLe, uint8_t alpha32 = 32) {
    int bx0 = max(clipX0, (int)floorf(min(x0, min(x1, x2)) - 1.0f));
    int bx1 = min(clipX1, (int)ceilf(max(x0, max(x1, x2)) + 1.0f));
    int by0 = max(clipY0, (int)floorf(min(y0, min(y1, y2)) - 1.0f));
    int by1 = min(clipY1, (int)ceilf(max(y0, max(y1, y2)) + 1.0f));
    float area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0);
    if (fabsf(area) < 0.1f) return;
    float sgn = (area > 0.0f) ? 1.0f : -1.0f;
    float l0 = hypotf(x1 - x0, y1 - y0), l1 = hypotf(x2 - x1, y2 - y1), l2 = hypotf(x0 - x2, y0 - y2);
    if (l0 < 0.01f || l1 < 0.01f || l2 < 0.01f) return;
    uint16_t be = bswap(colLe);
    for (int y = by0; y <= by1; y++) {
      for (int x = bx0; x <= bx1; x++) {
        float e0 = (((float)x - x0) * (y1 - y0) - ((float)y - y0) * (x1 - x0)) * sgn / l0;
        float e1 = (((float)x - x1) * (y2 - y1) - ((float)y - y1) * (x2 - x1)) * sgn / l1;
        float e2 = (((float)x - x2) * (y0 - y2) - ((float)y - y2) * (x0 - x2)) * sgn / l2;
        float d = max(e0, max(e1, e2));
        if (d >= 0.75f) continue;
        uint8_t a = (d <= -0.75f) ? alpha32 : (uint8_t)(((0.75f - d) * (1.0f / 1.5f)) * alpha32 + 0.5f);
        if (a > 0) blendPxFast(x, y, colLe, be, a);
      }
    }
  }

  // Smooth AA vertical scanline fill below a height curve yCurve[0..W-1] down to botY
  void fillBelowCurve(const float *yCurve, int xStart, int xEnd, int botY, uint16_t colLe, uint8_t alpha32 = 32) {
    int xs = max(clipX0, xStart), xe = min(clipX1, xEnd);
    int yb = min(clipY1, botY);
    uint16_t be = bswap(colLe);
    for (int x = xs; x <= xe; x++) {
      float yf = yCurve[x];
      int yi = (int)floorf(yf);
      float frac = 1.0f - (yf - (float)yi);
      if (yi >= clipY0 && yi <= yb) {
        uint8_t a = (uint8_t)(frac * alpha32 + 0.5f);
        if (a > 0) blendPxFast(x, yi, colLe, be, a);
      }
      int yStart = max(clipY0, yi + 1);
      for (int y = yStart; y <= yb; y++) {
        blendPxFast(x, y, colLe, be, alpha32);
      }
    }
  }

  // Smooth top/bottom fade gradient for scrollable lists
  void drawScrollFade(int topY, int botY, uint16_t bgCol) {
    uint16_t be = bswap(bgCol);
    constexpr int FADE_H = 22;
    for (int i = 0; i < FADE_H; i++) {
      uint8_t aTop = (uint8_t)(32 * (FADE_H - i) / FADE_H);
      int yt = topY + i;
      if (yt >= clipY0 && yt <= clipY1) {
        for (int x = clipX0; x <= clipX1; x++) blendPxFast(x, yt, bgCol, be, aTop);
      }
      int yb = botY - 1 - i;
      if (yb >= clipY0 && yb <= clipY1) {
        for (int x = clipX0; x <= clipX1; x++) blendPxFast(x, yb, bgCol, be, aTop);
      }
    }
  }

  // --------------------------------------------------------------------------
  // 4BPP ANTI-ALIASED UTF-8 TEXT RENDERER
  // --------------------------------------------------------------------------
  static uint16_t nextUtf8(const char *&p) {
    uint8_t c = (uint8_t)*p++;
    if (c < 0x80) return c;
    if ((c & 0xE0) == 0xC0 && p[0]) {
      uint16_t cp = ((uint16_t)(c & 0x1F) << 6) | ((uint8_t)p[0] & 0x3F);
      p += 1;
      return cp;
    }
    if ((c & 0xF0) == 0xE0 && p[0] && p[1]) {
      uint16_t cp = ((uint16_t)(c & 0x0F) << 12) | (((uint16_t)((uint8_t)p[0] & 0x3F)) << 6) | ((uint8_t)p[1] & 0x3F);
      p += 2;
      return cp;
    }
    return '?';
  }

  static const AaGlyph *findGlyph(const AaFont &f, uint16_t cp) {
    int lo = 0, hi = (int)f.glyphCount - 1;
    while (lo <= hi) {
      int mid = (lo + hi) >> 1;
      uint16_t gcp = f.glyphs[mid].codepoint;
      if (gcp == cp) return &f.glyphs[mid];
      if (gcp < cp) lo = mid + 1;
      else hi = mid - 1;
    }
    return nullptr;
  }

  int measureText(const char *str, const AaFont &font, int tracking = 0) const {
    if (!str || !*str) return 0;
    const char *p = str;
    int w = 0, count = 0;
    while (*p) {
      uint16_t cp = nextUtf8(p);
      const AaGlyph *g = findGlyph(font, cp);
      if (g) {
        w += g->advW;
        count++;
      }
    }
    if (count > 1) w += tracking * (count - 1);
    return w;
  }

  // align: -1 = left, 0 = center, 1 = right; cy is vertical optical center
  void drawText(const char *str, int x, int cy, const AaFont &font, uint16_t colLe,
                int align = 0, int tracking = 0, uint8_t alpha32 = 32) {
    if (!str || !*str || alpha32 == 0) return;
    int totalW = (align != -1) ? measureText(str, font, tracking) : 0;
    int penX = (align == 0) ? (x - totalW / 2) : ((align == 1) ? (x - totalW) : x);
    int baseY = cy - font.midOfs;
    uint16_t be = bswap(colLe);

    const char *p = str;
    while (*p) {
      uint16_t cp = nextUtf8(p);
      const AaGlyph *g = findGlyph(font, cp);
      if (!g) continue;
      if (g->boxW > 0 && g->boxH > 0) {
        int gx = penX + g->ofsX;
        int gy = baseY + g->ofsYTop;
        const uint8_t *bm = font.bitmap + g->bmOffset;
        int totalPx = (int)g->boxW * g->boxH;
        for (int idx = 0; idx < totalPx; idx++) {
          uint8_t byteVal = bm[idx >> 1];
          uint8_t nib = (idx & 1) ? (byteVal & 0x0F) : (byteVal >> 4);
          if (nib == 0) continue;
          int px = gx + (idx % g->boxW);
          int py = gy + (idx / g->boxW);
          if (px < clipX0 || px > clipX1 || py < clipY0 || py > clipY1) continue;
          // Map 4-bit 0..15 cleanly to 0..alpha32
          uint8_t a = (uint8_t)(((uint32_t)nib * alpha32 + 7u) / 15u);
          if (a > 0) blendPxFast(px, py, colLe, be, a);
        }
      }
      penX += g->advW + tracking;
    }
  }

  void drawTextOutlined(const char *str, int x, int cy, const AaFont &font,
                        uint16_t fgLe, uint16_t haloLe, int align = 0) {
    static const int8_t kOx[8] = {-2, 0, 2, -2, 2, -2, 0, 2};
    static const int8_t kOy[8] = {-2, -2, -2, 0, 0, 2, 2, 2};
    for (int i = 0; i < 8; i++) {
      drawText(str, x + kOx[i], cy + kOy[i], font, haloLe, align, 0, 26);
    }
    drawText(str, x, cy, font, fgLe, align, 0, 32);
  }

  // Atomic single-burst full-frame QSPI flush (ZERO tearing!)
  void flush(Arduino_CO5300 *panel, uint8_t rotation) {
    if (!fb || !panel) return;
    uint8_t rot = rotation & 3;
    if (rot == 0 || rot == 2) {
      // 0 deg & 180 deg use hardware MADCTL flip -> zero CPU rotation overhead
      panel->draw16bitBeRGBBitmap(0, 0, fb, W, H);
      return;
    }
    if (!fbRot) {
      fbRot = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
      if (!fbRot) {
        panel->draw16bitBeRGBBitmap(0, 0, fb, W, H);
        return;
      }
    }
    if (rot == 1) {
      // 90 deg CW
      for (int y = 0; y < H; y++) {
        const uint16_t *src = &fb[y * W];
        int dx = (H - 1) - y;
        for (int x = 0; x < W; x++) fbRot[x * W + dx] = src[x];
      }
    } else {
      // 270 deg CW
      for (int y = 0; y < H; y++) {
        const uint16_t *src = &fb[y * W];
        for (int x = 0; x < W; x++) fbRot[((W - 1) - x) * W + y] = src[x];
      }
    }
    panel->draw16bitBeRGBBitmap(0, 0, fbRot, W, H);
  }
};

enum ScreenId : uint8_t {
  SCR_CLOCK = 0,
  SCR_DIGITAL,
  SCR_ANALOG,
  SCR_RPM,
  SCR_DRAG,
  SCR_CHRONO,
  SCR_GMETER,
  SCR_OBD,
  SCR_HIKE_NAV,
  SCR_HIKE_ALT,
  SCR_HIKE_SOS,
  SCR_SETUP,
};

struct HikeSample {
  float x, y, alt, walkedM, remainM, gainM;
  const char *nextName;
  float nextDistM;
};

enum SetItemId : uint8_t {
  SET_MODE = 0, SET_BLE, SET_HIKE_THEME, SET_SKIN, SET_RPM, SET_DRIVE,
  SET_DEMO, SET_BRIGHT, SET_ROT, SET_SOUND, SET_HWCHECK, SET_TIME_PLUS, SET_REBOOT, SET_POWEROFF
};
