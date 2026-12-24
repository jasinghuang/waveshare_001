#pragma once

#include <Arduino.h>
#include <Arduino_GFX_Library.h>
#include <esp_heap_caps.h>
#include <math.h>
#include <stdint.h>
#include <string.h>
#include "aa_fonts.h"
#include "ui_damage.h"
#ifdef ARDUINO
#include "round_display.h"
#endif
#include <initializer_list>

// ============================================================================
// AaCanvas — Big-Endian RGB565 PSRAM Anti-Aliased 2D Canvas Engine
// Retains drawing commands, repaints damaged tiles in internal RAM, then sends
// only those rectangles over the 80MHz QSPI display bus.
// ============================================================================
class AaCanvas {
public:
  static constexpr int W = 466;
  static constexpr int H = 466;
  static constexpr float DEG2RAD = 0.0174532925f;

  uint16_t *fb = nullptr;     // Big-Endian RGB565 framebuffer (PSRAM)
  uint16_t *fbRot = nullptr;  // Lazy-allocated 90/270 deg transpose buffer
  uint32_t transferredPixels = 0;
  bool retainedEnabled = true;
  uint32_t rasterUs=0, storeUs=0, repaintPixels=0;
  uint16_t commandCount=0;
  bool internalRaster=false;
  int clipX0 = 0, clipY0 = 0, clipX1 = W - 1, clipY1 = H - 1;

  bool begin() {
    if (!fb) {
      fb = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    resetClip();
    return fb != nullptr;
  }

  void invalidatePanel() { panelValid=false; }
  void invalidateScene() { sceneValid=false; invalidatePanel(); }
  void markDirty(UiRect rect) { pending.add(rect); }
  bool beginPreview(uint16_t *target) {
    if(!target || !ensureSceneBuffers()) return false;
    fb=target;
    previewRow=-1;
    deferred=true;
    return true;
  }
  bool previewRecorded() const { return previewRow>=0; }
  bool paintPreviewBand() {
    if(previewRow<0 || previewRow>=H) return false;
    constexpr int band=8;
    int bottom=min(H-1,previewRow+band-1);
    ensureScratch();
    paintBlock({0,(int16_t)previewRow,W-1,(int16_t)bottom},current());
    rasterTarget=nullptr;
    resetClip();
    previewRow=bottom+1;
    return previewRow==H;
  }

  void beginFrame(uint16_t identity) {
    rasterUs=storeUs=repaintPixels=0;
    recording=retainedEnabled && ensureSceneBuffers();
    frameIdentity=identity;
    if(recording) { current().count=current().used=0; overflow=false; }
    else { sceneValid=false;pending.full(); }
  }
  bool endFrame() {
    if(!recording) return true;
    recording=false;
    if(deferred) {
      deferred=false;
      previewRow=overflow?-1:0;
      return true;
    }
    if(overflow) { sceneValid=false;return false; }
    finishScene();return true;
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
    uint16_t *p = pixelAddress(x,y);
    if (a32 >= 32) {
      *p = bswap(fgLe);
    } else {
      uint16_t bgLe = bswap(*p);
      *p = bswap(blend565(bgLe, fgLe, a32));
    }
  }

  inline void blendPxFast(int x, int y, uint16_t fgLe, uint16_t fgBe, uint8_t a32) {
    uint16_t *p = pixelAddress(x,y);
    if (a32 >= 32) {
      *p = fgBe;
    } else if (a32 > 0) {
      *p = bswap(blend565(bswap(*p), fgLe, a32));
    }
  }

  void clear(uint16_t colLe) {
    if(recording) { frameColor=colLe;current().count=current().used=0;return; }
    sceneValid=false;pending.full();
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
    if(recording && emit(Rect,{(float)x,(float)y,(float)w,(float)h},colLe,a32,0,bounds(x,y,x+w-1,y+h-1),nullptr,nullptr,0)) return;
    int x0 = max(clipX0, x), y0 = max(clipY0, y);
    int x1 = min(clipX1, x + w - 1), y1 = min(clipY1, y + h - 1);
    if (x0 > x1 || y0 > y1 || a32 == 0) return;
    uint16_t be = bswap(colLe);
    if (a32 >= 32) {
      for (int yy = y0; yy <= y1; yy++) {
        uint16_t *row = pixelAddress(x0,yy);
        int cnt = x1 - x0 + 1;
        for (int i = 0; i < cnt; i++) row[i] = be;
      }
    } else {
      for (int yy = y0; yy <= y1; yy++) {
        uint16_t *row = pixelAddress(x0,yy);
        int cnt = x1 - x0 + 1;
        for (int i = 0; i < cnt; i++) row[i] = bswap(blend565(bswap(row[i]), colLe, a32));
      }
    }
  }

  void fillCircle(float cx, float cy, float r, uint16_t colLe, uint8_t alpha32 = 32) {
    if(recording && emit(Disc,{cx,cy,r},colLe,alpha32,0,bounds(cx-r-2,cy-r-2,cx+r+2,cy+r+2),nullptr,nullptr,0)) return;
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
    if(recording && emit(Ring,{cx,cy,r,thickness},colLe,alpha32,0,bounds(cx-r-thickness-2,cy-r-thickness-2,cx+r+thickness+2,cy+r+thickness+2),nullptr,nullptr,0)) return;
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
      if (dy2 > rOuter2) continue;
      float outerX = sqrtf(rOuter2 - dy2);
      float innerX = sqrtf(max(0.0f, rInner2 - dy2));
      int rowX0 = max(x0, (int)floorf(cx - outerX) - 1);
      int rowX1 = min(x1, (int)ceilf(cx + outerX) + 1);
      int holeX0 = (int)ceilf(cx - innerX) + 1, holeX1 = (int)floorf(cx + innerX) - 1;
      for (int x = rowX0; x <= rowX1; x++) {
        if (x >= holeX0 && x <= holeX1) { x = holeX1; continue; }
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
    if(recording && emit(RoundRect,{x,y,w,h,rad},colLe,alpha32,0,bounds(x-2,y-2,x+w+2,y+h+2),nullptr,nullptr,0)) return;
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
    if(recording && emit(RoundOutline,{x,y,w,h,rad,strokeW},colLe,alpha32,0,bounds(x-strokeW-2,y-strokeW-2,x+w+strokeW+2,y+h+strokeW+2),nullptr,nullptr,0)) return;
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
    if(recording && emit(Line,{x0,y0,x1,y1,w},colLe,alpha32,roundCap,bounds(min(x0,x1)-w-2,min(y0,y1)-w-2,max(x0,x1)+w+2,max(y0,y1)+w+2),nullptr,nullptr,0)) return;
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
      int rowX0 = bx0, rowX1 = bx1;
      if (fabsf(uy) > 0.001f) {
        float centerX = x0 + ry * ux / uy, radiusX = pad / fabsf(uy);
        rowX0 = max(rowX0, (int)floorf(centerX - radiusX));
        rowX1 = min(rowX1, (int)ceilf(centerX + radiusX));
      }
      for (int px = rowX0; px <= rowX1; px++) {
        float rx = (float)px - x0;
        float proj = rx * ux + ry * uy;
        float d;
        if (roundCap) {
          if (proj >= 0 && proj <= len) d = fabsf(rx * uy - ry * ux) - halfW;
          else {
            float t = proj < 0 ? 0 : len;
            float ex = rx - t * ux;
            float ey = ry - t * uy;
            d = sqrtf(ex * ex + ey * ey) - halfW;
          }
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
    if(recording && emit(Hand,{cx,cy,deg,backLen,frontLen,backW,frontW},colLe,alpha32,0,handBounds(cx,cy,deg,backLen,frontLen,max(backW,frontW)),nullptr,nullptr,0)) return;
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
      int rowX0 = bx0, rowX1 = bx1;
      if (fabsf(uy) > 0.001f) {
        float centerX = cx + ry * ux / uy, radiusX = maxW / fabsf(uy);
        rowX0 = max(rowX0, (int)floorf(centerX - radiusX));
        rowX1 = min(rowX1, (int)ceilf(centerX + radiusX));
      }
      for (int px = rowX0; px <= rowX1; px++) {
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
    if(recording && emit(Arc,{cx,cy,r,startDeg,endDeg,width},colLe,alpha32,roundCap,arcBounds(cx,cy,r,startDeg,endDeg,width),nullptr,nullptr,0)) return;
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

    float sux = cosf(startDeg * DEG2RAD), suy = sinf(startDeg * DEG2RAD);
    float eux = cosf(endDeg * DEG2RAD), euy = sinf(endDeg * DEG2RAD);
    float sx = cx + sux * r, sy = cy + suy * r;
    float ex = cx + eux * r, ey = cy + euy * r;

    int bx0 = max(clipX0, (int)floorf(cx - rOuter - 1.0f));
    int bx1 = min(clipX1, (int)ceilf(cx + rOuter + 1.0f));
    int by0 = max(clipY0, (int)floorf(cy - rOuter - 1.0f));
    int by1 = min(clipY1, (int)ceilf(cy + rOuter + 1.0f));
    uint16_t be = bswap(colLe);

    for (int y = by0; y <= by1; y++) {
      float dy = (float)y - cy;
      float dy2 = dy * dy;
      if (dy2 > rOuter2) continue;
      float outerX = sqrtf(rOuter2 - dy2);
      float innerX = sqrtf(max(0.0f, rInner2 - dy2));
      int rowX0 = max(bx0, (int)floorf(cx - outerX) - 1);
      int rowX1 = min(bx1, (int)ceilf(cx + outerX) + 1);
      int holeX0 = (int)ceilf(cx - innerX) + 1, holeX1 = (int)floorf(cx + innerX) - 1;
      for (int x = rowX0; x <= rowX1; x++) {
        if (x >= holeX0 && x <= holeX1) { x = holeX1; continue; }
        float dx = (float)x - cx;
        float d2 = dx * dx + dy2;
        if (d2 > rOuter2 || d2 < rInner2) continue;

        // Half-plane distances avoid a transcendental atan2 call for each arc pixel.
        float startDistance = -(sux * dy - suy * dx);
        float endDistance = -(dx * euy - dy * eux);
        float wedge = span <= 180.0f ? max(startDistance, endDistance) : min(startDistance, endDistance);
        float d;
        if (wedge <= 0 && roundCap) {
          d = fabsf(sqrtf(d2) - r) - halfW;
        } else if (roundCap) {
          // Only check end-cap circles near start/end angles
          float dStart = hypotf((float)x - sx, (float)y - sy) - halfW;
          float dEnd   = hypotf((float)x - ex, (float)y - ey) - halfW;
          d = min(dStart, dEnd);
        } else {
          float radDist = fabsf(sqrtf(d2) - r) - halfW;
          d = max(radDist, wedge);
        }

        if (d >= 0.75f) continue;
        uint8_t a = (d <= -0.75f) ? alpha32 : (uint8_t)(((0.75f - d) * (1.0f / 1.5f)) * alpha32 + 0.5f);
        if (a > 0) blendPxFast(x, y, colLe, be, a);
      }
    }
  }

  void fillTriangle(float x0, float y0, float x1, float y1, float x2, float y2, uint16_t colLe, uint8_t alpha32 = 32) {
    if(recording && emit(Triangle,{x0,y0,x1,y1,x2,y2},colLe,alpha32,0,bounds(min(x0,min(x1,x2))-3,min(y0,min(y1,y2))-3,max(x0,max(x1,x2))+3,max(y0,max(y1,y2))+3),nullptr,nullptr,0)) return;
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
    if(recording && emit(Curve,{(float)xStart,(float)xEnd,(float)botY},colLe,alpha32,0,bounds(xStart,0,xEnd,botY),yCurve,nullptr,curveHash(yCurve))) return;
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
    drawScrollFadeBand(topY, 1, bgCol);
    drawScrollFadeBand(botY - 1, -1, bgCol);
  }

  void drawScrollFadeBand(int edgeY, int step, uint16_t bgCol) {
    uint16_t be = bswap(bgCol);
    constexpr int FADE_H = 22;
    int farY = edgeY + (FADE_H - 1) * step;
    if(recording && emit(Fade,{(float)edgeY,(float)step},bgCol,32,0,
        bounds(clipX0,min(edgeY,farY),clipX1,max(edgeY,farY)),nullptr,nullptr,0)) return;
    for (int i = 0; i < FADE_H; i++) {
      int y = edgeY + i * step;
      if (y < clipY0 || y > clipY1) continue;
      uint8_t alpha = (uint8_t)(32 * (FADE_H - i) / FADE_H);
      const uint16_t *row = pixelAddress(clipX0,y);
      for (int x = clipX0; x <= clipX1; x++, row++)
        if (*row != be) blendPxFast(x,y,bgCol,be,alpha);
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
    if(recording && emit(Text,{(float)x,(float)cy,(float)align,(float)tracking},colLe,alpha32,0,
        textBounds(str,penX,baseY,font,tracking),&font,str,0)) return;
    uint16_t be = bswap(colLe);
    uint8_t coverage[16];
    for (int n=0;n<16;++n) coverage[n] = (n * alpha32 + 7u) / 15u;

    const char *p = str;
    while (*p) {
      uint16_t cp = nextUtf8(p);
      const AaGlyph *g = findGlyph(font, cp);
      if (!g) continue;
      if (g->boxW > 0 && g->boxH > 0) {
        int gx = penX + g->ofsX;
        int gy = baseY + g->ofsYTop;
        const uint8_t *bm = font.bitmap + g->bmOffset;
        int x0 = max(0, clipX0 - gx), x1 = min((int)g->boxW - 1, clipX1 - gx);
        int y0 = max(0, clipY0 - gy), y1 = min((int)g->boxH - 1, clipY1 - gy);
        for (int y = y0; y <= y1; ++y) {
          int idx = y * g->boxW + x0;
          for (int x = x0; x <= x1; ++x, ++idx) {
            uint8_t packed = bm[idx >> 1];
            uint8_t nib = (idx & 1) ? (packed & 15) : (packed >> 4);
            if (nib) blendPxFast(gx+x, gy+y, colLe, be, coverage[nib]);
          }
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


  void flush(RoundDisplay *panel,uint8_t rotation,bool mirror=false) {
    transferredPixels=0;
    if(!panel || !fb) return;
    uint8_t transform=(rotation&3)|(mirror?4:0);
    if(!panelValid || transform!=panelTransform) pending.full();
    if((rotation&1) || mirror) {
      if(!fbRot) fbRot=(uint16_t*)heap_caps_malloc(W*H*2,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
      if(!fbRot) return;
    }
    uint32_t errors=panel->transportErrors();
    pending.each([&](UiRect r){
      if(!(rotation&1) && !mirror) {
        panel->drawRegion(r.x0,r.y0,fb+r.y0*W+r.x0,W,r.x1-r.x0+1,r.y1-r.y0+1);
      } else {
        UiRect output;
        for(int y=r.y0;y<=r.y1;++y) for(int x=r.x0;x<=r.x1;++x) {
          int mx=mirror?W-1-x:x;
          int dx=(rotation&3)==1?W-1-y:(rotation&3)==3?y:mx;
          int dy=(rotation&3)==1?mx:(rotation&3)==3?W-1-mx:y;
          fbRot[dy*W+dx]=fb[y*W+x];
          include(output,dx,dy);
        }
        panel->drawRegion(output.x0,output.y0,fbRot+output.y0*W+output.x0,W,
                          output.x1-output.x0+1,output.y1-output.y0+1);
      }
      transferredPixels+=(r.x1-r.x0+1)*(r.y1-r.y0+1);
    });
    panelValid=panel->transportErrors()==errors;
    panelTransform=transform;pending.reset();
  }

private:
#ifndef ARDUINO
  friend struct LayoutAudit;
#endif
  enum Op:uint8_t { Rect,Disc,Ring,RoundRect,RoundOutline,Line,Hand,Arc,Triangle,Curve,Fade,Text };
  struct Command {
    float f[8]={};
    UiRect bound,clip;
    const void *ptr=nullptr;
    uint32_t stamp=0;
    uint16_t color=0,text=0;
    Op op=Rect;
    uint8_t alpha=32,flag=0;
  };
  struct Scene {
    Command commands[1024];
    char text[4096];
    uint16_t count=0,used=0;
  };
  Scene *lists[2]={};
  int slot=0;
  uint16_t frameIdentity=0,lastIdentity=65535,frameColor=0,lastColor=0;
  bool recording=false,overflow=false,sceneValid=false,panelValid=false;
  uint8_t panelTransform=255;
  UiDamage pending;
  uint16_t *scratch=nullptr,*rasterTarget=nullptr;
  int rasterY=0,previewRow=-1;
  bool deferred=false;
  bool ensureSceneBuffers() {
    for(auto &list:lists)
      if(!list) list=(Scene*)heap_caps_malloc(sizeof(Scene),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    return lists[0] && lists[1];
  }
  void ensureScratch() {
    if(!scratch) scratch=(uint16_t*)heap_caps_malloc(W*16*2,MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT);
    internalRaster=scratch!=nullptr;
  }
  Scene &current() { return *lists[slot]; }
  Scene &previous() { return *lists[slot^1]; }
  uint16_t *pixelAddress(int x,int y) { return rasterTarget?rasterTarget+(y-rasterY)*W+x:fb+y*W+x; }
  static void include(UiRect &r,int x,int y) {
    if(r.empty()) r={(int16_t)x,(int16_t)y,(int16_t)x,(int16_t)y};
    else {r.x0=min((int)r.x0,x);r.y0=min((int)r.y0,y);r.x1=max((int)r.x1,x);r.y1=max((int)r.y1,y);}
  }
  static UiRect bounds(float x0,float y0,float x1,float y1) {
    return UiRect{(int16_t)floorf(constrain(x0,-1.0f,466.0f)),(int16_t)floorf(constrain(y0,-1.0f,466.0f)),
                  (int16_t)ceilf(constrain(x1,-1.0f,466.0f)),(int16_t)ceilf(constrain(y1,-1.0f,466.0f))}.clipped({0,0,465,465});
  }
  static UiRect handBounds(float cx,float cy,float angle,float back,float front,float width) {
    float ux=cosf(angle*DEG2RAD),uy=sinf(angle*DEG2RAD),pad=width+3;
    return bounds(min(cx-ux*back,cx+ux*front)-pad,min(cy-uy*back,cy+uy*front)-pad,
                  max(cx-ux*back,cx+ux*front)+pad,max(cy-uy*back,cy+uy*front)+pad);
  }
  static UiRect arcBounds(float cx,float cy,float r,float start,float end,float width) {
    if(end-start<=0.15f || width<=0.1f) return {};
    float left=1e9f,top=1e9f,right=-1e9f,bottom=-1e9f;
    auto point=[&](float angle){float x=cx+r*cosf(angle*DEG2RAD),y=cy+r*sinf(angle*DEG2RAD);
      left=min(left,x);right=max(right,x);top=min(top,y);bottom=max(bottom,y);};
    point(start);point(end);
    for(int angle=(int)ceilf(start/90.0f)*90;angle<end;angle+=90) point(angle);
    float pad=width*0.5f+3;
    return bounds(left-pad,top-pad,right+pad,bottom+pad);
  }
  static uint32_t curveHash(const float *curve) {
    uint32_t hash=2166136261UL;
    for(int i=0;i<W;++i) {uint32_t bits;memcpy(&bits,curve+i,4);hash=(hash^bits)*16777619UL;}
    return hash;
  }
  static UiRect textBounds(const char *str,int penX,int baseY,const AaFont &font,int tracking) {
    UiRect rect;
    while(*str) {
      auto *g=findGlyph(font,nextUtf8(str)); if(!g) continue;
      if(g->boxW && g->boxH) {
        UiRect glyph=bounds(penX+g->ofsX,baseY+g->ofsYTop,
                            penX+g->ofsX+g->boxW-1,baseY+g->ofsYTop+g->boxH-1);
        if(!glyph.empty()) {include(rect,glyph.x0,glyph.y0);include(rect,glyph.x1,glyph.y1);}
      }
      penX+=g->advW+tracking;
    }
    return rect;
  }
  bool emit(Op op,std::initializer_list<float> args,uint16_t color,uint8_t alpha,uint8_t flag,
            UiRect bound,const void *ptr,const char *text,uint32_t stamp) {
    UiRect clip={(int16_t)clipX0,(int16_t)clipY0,(int16_t)clipX1,(int16_t)clipY1};
    bound=bound.clipped(clip);
    if(!alpha || bound.empty()) return true;
    Scene &s=current();
    size_t len=text?strlen(text)+1:0;
    if(s.count==1024 || s.used+len>sizeof(s.text)) {overflow=true;return true;}
    Command cmd={};cmd.op=op;cmd.color=color;cmd.alpha=alpha;cmd.flag=flag;
    cmd.bound=bound;cmd.clip=clip;cmd.ptr=ptr;cmd.stamp=stamp;
    int i=0;for(float value:args) cmd.f[i++]=value;
    if(text) {cmd.text=s.used;memcpy(s.text+s.used,text,len);s.used+=len;}
    s.commands[s.count++]=cmd;return true;
  }
  bool same(const Command &a,const Command &b) {
    return a.op==b.op && a.color==b.color && a.alpha==b.alpha && a.flag==b.flag &&
      a.ptr==b.ptr && a.stamp==b.stamp && !memcmp(a.f,b.f,sizeof(a.f)) &&
      !memcmp(&a.clip,&b.clip,sizeof(UiRect)) &&
      (a.op!=Text || !strcmp(current().text+a.text,previous().text+b.text));
  }
  bool arcDelta(const Command &a,const Command &b,UiDamage &damage) {
    if(a.op!=Arc || b.op!=Arc || a.color!=b.color || a.alpha!=b.alpha || a.flag!=b.flag ||
       memcmp(&a.clip,&b.clip,sizeof(UiRect))) return false;
    for(int j=0;j<8;++j) if(j!=4 && a.f[j]!=b.f[j]) return false;
    float start=min(a.f[4],b.f[4]),end=max(a.f[4],b.f[4]);
    // Include both antialiased end boundaries even for sub-pixel angular movement.
    UiRect r=arcBounds(a.f[0],a.f[1],a.f[2],start-0.01f,end+0.16f,a.f[5]);
    damage.add(r.clipped(a.clip));return true;
  }
  void replay(const Command &c) {
    const float *f=c.f;
    switch(c.op) {
      case Rect:fillRect(f[0],f[1],f[2],f[3],c.color,c.alpha);break;
      case Disc:fillCircle(f[0],f[1],f[2],c.color,c.alpha);break;
      case Ring:drawCircle(f[0],f[1],f[2],f[3],c.color,c.alpha);break;
      case RoundRect:fillRoundRect(f[0],f[1],f[2],f[3],f[4],c.color,c.alpha);break;
      case RoundOutline:drawRoundRect(f[0],f[1],f[2],f[3],f[4],f[5],c.color,c.alpha);break;
      case Line:drawThickLine(f[0],f[1],f[2],f[3],f[4],c.color,c.flag,c.alpha);break;
      case Hand:drawTaperedHand(f[0],f[1],f[2],f[3],f[4],f[5],f[6],c.color,c.alpha);break;
      case Arc:drawThickArc(f[0],f[1],f[2],f[3],f[4],f[5],c.color,c.flag,c.alpha);break;
      case Triangle:fillTriangle(f[0],f[1],f[2],f[3],f[4],f[5],c.color,c.alpha);break;
      case Curve:fillBelowCurve((const float*)c.ptr,f[0],f[1],f[2],c.color,c.alpha);break;
      case Fade:drawScrollFadeBand(f[0],f[1],c.color);break;
      case Text:drawText(current().text+c.text,f[0],f[1],*(const AaFont*)c.ptr,c.color,f[2],f[3],c.alpha);break;
    }
  }
  void paintBlock(UiRect block,const Scene &commands) {
    rasterTarget=scratch;rasterY=block.y0;
    uint32_t started=micros();
    setClip(block.x0,block.y0,block.x1,block.y1);
    fillRect(block.x0,block.y0,block.x1-block.x0+1,block.y1-block.y0+1,frameColor);
    for(int i=0;i<commands.count;++i) {
      const Command &c=commands.commands[i];
      if(!c.bound.intersects(block)) continue;
      UiRect clip=block.clipped(c.clip);
      setClip(clip.x0,clip.y0,clip.x1,clip.y1);
      replay(c);
    }
    rasterUs+=micros()-started;
    started=micros();
    if(scratch) for(int y=block.y0;y<=block.y1;++y)
      memcpy(fb+y*W+block.x0,scratch+(y-block.y0)*W+block.x0,(block.x1-block.x0+1)*2);
    storeUs+=micros()-started;
  }
  void finishScene() {
    UiDamage damage;
    Scene &now=current(),&old=previous();
    commandCount=now.count;
    if(!sceneValid || frameIdentity!=lastIdentity || frameColor!=lastColor) damage.full();
    else {
      for(int i=0;i<max(now.count,old.count);++i) {
        if(i<now.count && i<old.count) {
          if(same(now.commands[i],old.commands[i])) continue;
          if(arcDelta(now.commands[i],old.commands[i],damage)) continue;
        }
        if(i<now.count) damage.add(now.commands[i].bound);
        if(i<old.count) damage.add(old.commands[i].bound);
      }
    }
    ensureScratch();
    damage.each([&](UiRect rect){
      pending.add(rect);
      repaintPixels+=(rect.x1-rect.x0+1)*(rect.y1-rect.y0+1);
      for(int top=rect.y0;top<=rect.y1;top+=16)
        paintBlock({rect.x0,(int16_t)top,rect.x1,(int16_t)min((int)rect.y1,top+15)},now);
    });
    rasterTarget=nullptr;resetClip();sceneValid=true;lastIdentity=frameIdentity;lastColor=frameColor;slot^=1;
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
  SET_DEMO, SET_BRIGHT, SET_ROT, SET_SOUND, SET_HWCHECK, SET_TIME_PLUS, SET_REBOOT, SET_POWEROFF,
  SET_RECONNECT, SET_GPX, SET_OFFALERT, SET_REDLINE, SET_TEMPWARN, SET_SPEEDWARN,
  SET_HUD, SET_SLEEP, SET_ABOUT, SET_POWER_INFO, SET_GPS_INFO, SET_DATA_INFO
};
