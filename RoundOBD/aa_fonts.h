#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
  uint16_t codepoint;
  uint32_t bmOffset;
  uint8_t  advW;
  uint8_t  boxW;
  uint8_t  boxH;
  int8_t   ofsX;
  int16_t  ofsYTop;   // signed Y from baseline to top of bitmap (negative = above baseline)
} AaGlyph;

typedef struct {
  const uint8_t *bitmap;
  const AaGlyph *glyphs;  // sorted ascending by codepoint for O(log N) binary search
  uint16_t glyphCount;
  uint16_t lineHeight;
  int16_t  baseLine;
  int16_t  midOfs;        // ink vertical center relative to baseline (negative)
} AaFont;

extern const AaFont font_num_144;
extern const AaFont font_num_116;
extern const AaFont font_num_84;
extern const AaFont font_num_52;
extern const AaFont font_rubik_152;
extern const AaFont font_rubik_132;
extern const AaFont font_rubik_124;
extern const AaFont font_rubik_104;
extern const AaFont font_inter_138_b;
extern const AaFont font_inter_138_l;
extern const AaFont font_hike_34;
extern const AaFont font_hike_26;
extern const AaFont font_hike_20;
extern const AaFont font_zh_34;
extern const AaFont font_zh_26;
extern const AaFont font_zh_20;

#ifdef __cplusplus
}
#endif
