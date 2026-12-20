#!/usr/bin/env python3
"""Generate 4bpp anti-aliased LVGL 8.4 C fonts from macOS TTF/TTC fonts.

Produces RoundOBD/ui_fonts.h and RoundOBD/ui_fonts.c offline with zero external
Node/npm dependencies. Uses Pillow/FreeType 8-bit grayscale rasterization
quantized cleanly to 4bpp (16 alpha levels) packed MSB-first per LVGL 8.4 spec.
"""
import os
from PIL import Image, ImageDraw, ImageFont

OUT_DIR = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))

DIN_BOLD = "/System/Library/Fonts/Supplemental/DIN Alternate Bold.ttf"
HIRAGINO_W6 = "/System/Library/Fonts/Hiragino Sans GB.ttc"  # index 2 = W6 Bold
HIRAGINO_W3 = "/System/Library/Fonts/Hiragino Sans GB.ttc"  # index 0 = W3 Regular

ASCII_PRINT = "".join(chr(c) for c in range(0x20, 0x7F))
EXTRA_SYM = "°·—–✓✕›‹•±℃"

# Curated CJK charset covering Car OBD, Outdoor Hike, Setup, Hardware Self-Test,
# BLE pairing, clocks, drag mode, SOS, and dates.
CJK_CHARS = (
    "一二三四五六七八九十百千万零"
    "年月日时分秒周天今昨明"
    "车载户外徒步模式切换设置系统硬件自检"
    "时钟数字仪表模拟指针转速表直线加速秒表诊断"
    "配色皮肤徕卡红博朗橙极简白日光纸感夜间柔炭"
    "屏幕亮度旋转方向自动息屏熄火策略音量音效静音开启关闭"
    "模拟试驾运行中已暂停点击开始归零长按"
    "档位换挡完美过早过慢加挡减挡油门刹车车速水温电压负荷进气节气门"
    "蓝牙扫描连接断开配对设备搜索信号正常异常未插卡已挂载可用总计"
    "电量充电供电电池状态卫星定位搜索中信号强弱海拔爬升里程步数日落时间"
    "循迹导航原路返回回家标记起点终点方向指南针轨迹记录应急呼救求救"
    "重启设备安全关机恢复默认确认取消返回完成成功失败"
    "公园挂钟山居台历北欧日光盘瑞士字重极简标尺"
    "电源管理触控陀螺仪六轴时钟芯片存储卡音频功放通信模块"
    "灵敏度校准归零手动校时区封闭路段安全风险提示"
)


def unique_sorted(s: str):
    return sorted({ord(ch) for ch in s})


def render_font_c(name: str, font_path: str, face_idx: int, px_size: int, chars: str,
                  tabular_digits: bool = False, tight_metrics: bool = False):
    font = ImageFont.truetype(font_path, px_size, index=face_idx)
    ascent, descent = font.getmetrics()
    # Keep tight, balanced vertical metrics
    line_height = ascent + descent
    base_line = descent

    cps = unique_sorted(chars)

    # Optional tabular advance for digits 0-9 so fast-changing speed/clock never jitters horizontally
    tab_adv = None
    if tabular_digits:
        tab_adv = max(int(round(font.getlength(d))) for d in "0123456789")

    glyph_bitmaps = bytearray()
    glyph_dscs = []

    # Glyph ID 0 is reserved by LVGL
    glyph_dscs.append((0, 0, 0, 0, 0, 0))

    # Build sparse or contiguous cmaps (split into contiguous runs + sparse blocks)
    # Using LV_FONT_FMT_TXT_CMAP_SPARSE_TINY when codepoints are sparse (e.g. CJK)
    # and FORMAT0_TINY for contiguous ASCII. Even simpler: split into chunks <= 65535 span!
    mapped_cps = []

    canvas_w = px_size * 3
    canvas_h = px_size * 3
    orig_x = px_size
    orig_y = px_size

    for cp in cps:
        ch = chr(cp)
        adv_px = font.getlength(ch)
        if tabular_digits and '0' <= ch <= '9':
            adv_use = float(tab_adv)
        else:
            adv_use = adv_px

        img = Image.new("L", (canvas_w, canvas_h), 0)
        draw = ImageDraw.Draw(img)
        # Anchor 'ls' = left, baseline -> baseline is at y = orig_y
        draw.text((orig_x, orig_y), ch, fill=255, font=font, anchor="ls")
        bbox = img.getbbox()

        if bbox is None:
            # Whitespace glyph (e.g., space)
            bm_idx = len(glyph_bitmaps)
            adv_w_fp = int(round(adv_use * 16.0))
            glyph_dscs.append((bm_idx, adv_w_fp, 0, 0, 0, 0))
            mapped_cps.append(cp)
            continue

        x0, y0, x1, y1 = bbox
        box_w = x1 - x0
        box_h = y1 - y0
        crop = img.crop(bbox)
        pixels = list(crop.getdata())

        # Center tabular digits horizontally inside their fixed cell
        ofs_x = x0 - orig_x
        if tabular_digits and '0' <= ch <= '9':
            ofs_x = int(round((adv_use - box_w) / 2.0))

        # LVGL 8.4: gpos.y = pos_p->y + (line_height - base_line) - box_h - ofs_y
        # With baseline at orig_y, glyph bottom relative to baseline (upward positive):
        # ofs_y = orig_y - y1
        ofs_y = orig_y - y1

        bm_idx = len(glyph_bitmaps)
        # Pack 4bpp (2 pixels per byte, MSB first, contiguous across glyph rows per LVGL spec)
        total_px = box_w * box_h
        for i in range(0, total_px, 2):
            p0 = (pixels[i] * 15 + 127) // 255
            p1 = (pixels[i + 1] * 15 + 127) // 255 if (i + 1) < total_px else 0
            glyph_bitmaps.append(((p0 & 0xF) << 4) | (p1 & 0xF))

        adv_w_fp = int(round(adv_use * 16.0))
        glyph_dscs.append((bm_idx, adv_w_fp, box_w, box_h, ofs_x, ofs_y))
        mapped_cps.append(cp)

    if tight_metrics:
        non_empty = [g for g in glyph_dscs[1:] if g[3] > 0]
        if non_empty:
            max_top = max(g[3] + g[5] for g in non_empty)
            min_bot = min(g[5] for g in non_empty)
            base_line = max(0, -min_bot) + 2
            line_height = max_top + base_line + 2

    # Partition mapped_cps into cmaps where (cp - range_start) fits in uint16_t (< 65535)
    cmaps = []
    i = 0
    while i < len(mapped_cps):
        start_cp = mapped_cps[i]
        gid_start = i + 1
        j = i
        while j < len(mapped_cps) and (mapped_cps[j] - start_cp) <= 65534:
            j += 1
        sub = mapped_cps[i:j]
        span = sub[-1] - start_cp + 1
        if span == len(sub):
            cmaps.append(("FORMAT0_TINY", start_cp, span, gid_start, None))
        else:
            rels = [c - start_cp for c in sub]
            cmaps.append(("SPARSE_TINY", start_cp, span, gid_start, rels))
        i = j

    # Emit C source for this font
    lines = []
    lines.append(f"/* ===== {name} ({os.path.basename(font_path)} @ {px_size}px, 4bpp AA, {len(mapped_cps)} glyphs, {len(glyph_bitmaps)} bytes) ===== */")
    lines.append(f"static LV_ATTRIBUTE_LARGE_CONST const uint8_t {name}_bitmap[] = {{")
    for k in range(0, len(glyph_bitmaps), 16):
        chunk = ", ".join(f"0x{b:02x}" for b in glyph_bitmaps[k:k+16])
        lines.append(f"    {chunk},")
    if len(glyph_bitmaps) == 0:
        lines.append("    0x00")
    lines.append("};\n")

    lines.append(f"static const lv_font_fmt_txt_glyph_dsc_t {name}_glyph_dsc[] = {{")
    for bm_idx, adv_w, bw, bh, ox, oy in glyph_dscs:
        lines.append(f"    {{.bitmap_index = {bm_idx}, .adv_w = {adv_w}, .box_w = {bw}, .box_h = {bh}, .ofs_x = {ox}, .ofs_y = {oy}}},")
    lines.append("};\n")

    for ci, (ctype, rstart, rlen, gstart, rels) in enumerate(cmaps):
        if rels is not None:
            lines.append(f"static const uint16_t {name}_unicode_list_{ci}[] = {{")
            for k in range(0, len(rels), 16):
                chunk = ", ".join(f"0x{v:04x}" for v in rels[k:k+16])
                lines.append(f"    {chunk},")
            lines.append("};\n")

    lines.append(f"static const lv_font_fmt_txt_cmap_t {name}_cmaps[] = {{")
    for ci, (ctype, rstart, rlen, gstart, rels) in enumerate(cmaps):
        ulist = f"{name}_unicode_list_{ci}" if rels is not None else "NULL"
        llen = len(rels) if rels is not None else 0
        lines.append(
            f"    {{.range_start = {rstart}, .range_length = {rlen}, .glyph_id_start = {gstart}, "
            f".unicode_list = {ulist}, .glyph_id_ofs_list = NULL, .list_length = {llen}, "
            f".type = LV_FONT_FMT_TXT_CMAP_{ctype}}},"
        )
    lines.append("};\n")

    lines.append(f"static lv_font_fmt_txt_glyph_cache_t {name}_cache;")
    lines.append(f"static const lv_font_fmt_txt_dsc_t {name}_dsc = {{")
    lines.append(f"    .glyph_bitmap = {name}_bitmap,")
    lines.append(f"    .glyph_dsc = {name}_glyph_dsc,")
    lines.append(f"    .cmaps = {name}_cmaps,")
    lines.append(f"    .kern_dsc = NULL,")
    lines.append(f"    .kern_scale = 0,")
    lines.append(f"    .cmap_num = {len(cmaps)},")
    lines.append(f"    .bpp = 4,")
    lines.append(f"    .kern_classes = 0,")
    lines.append(f"    .bitmap_format = 0,")
    lines.append(f"    .cache = &{name}_cache")
    lines.append("};\n")

    lines.append(f"const lv_font_t {name} = {{")
    lines.append("    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,")
    lines.append("    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,")
    lines.append(f"    .line_height = {line_height},")
    lines.append(f"    .base_line = {base_line},")
    lines.append("    .subpx = LV_FONT_SUBPX_NONE,")
    lines.append("    .underline_position = -2,")
    lines.append("    .underline_thickness = 2,")
    lines.append(f"    .dsc = &{name}_dsc")
    lines.append("};\n")

    print(f"Generated {name}: {len(mapped_cps)} glyphs, {len(glyph_bitmaps):,} bytes bitmap, line_h={line_height}, base={base_line}")
    return "\n".join(lines)


def main():
    c_parts = [
        '#include "ui_fonts.h"\n',
        '#ifndef LV_ATTRIBUTE_LARGE_CONST',
        '#define LV_ATTRIBUTE_LARGE_CONST',
        '#endif\n',
    ]

    # 1. Hero 144px DIN Bold tabular numerals (tight optical bounds: ~106px ink height = 10mm!)
    c_parts.append(render_font_c("font_din_144", DIN_BOLD, 0, 144, "0123456789:.- ", tabular_digits=True, tight_metrics=True))

    # 2. Secondary 68px DIN Bold (gear badge G1..G6, RPM hero, sub-clocks)
    c_parts.append(render_font_c("font_din_68", DIN_BOLD, 0, 68, "0123456789:.-+%/°ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz ", tabular_digits=True, tight_metrics=True))

    # 3. Primary 28px Bold UI Chinese + ASCII (list titles, big buttons, status)
    c_parts.append(render_font_c("font_ui_28", HIRAGINO_W6, 2, 28, ASCII_PRINT + EXTRA_SYM + CJK_CHARS, tabular_digits=False))

    # 4. Minimum 22px Bold UI Chinese + ASCII (secondary tags, units — hard physical floor >= 2.1mm)
    c_parts.append(render_font_c("font_ui_22", HIRAGINO_W6, 2, 22, ASCII_PRINT + EXTRA_SYM + CJK_CHARS, tabular_digits=False))

    h_code = """#pragma once
#include <lvgl.h>

#ifdef __cplusplus
extern "C" {
#endif

LV_FONT_DECLARE(font_din_144);
LV_FONT_DECLARE(font_din_68);
LV_FONT_DECLARE(font_ui_28);
LV_FONT_DECLARE(font_ui_22);

#ifdef __cplusplus
}
#endif
"""

    h_path = os.path.join(OUT_DIR, "ui_fonts.h")
    c_path = os.path.join(OUT_DIR, "ui_fonts.c")
    with open(h_path, "w", encoding="utf-8") as f:
        f.write(h_code)
    with open(c_path, "w", encoding="utf-8") as f:
        f.write("\n".join(c_parts))
    print(f"Wrote {h_path} and {c_path} ({os.path.getsize(c_path):,} bytes)")


if __name__ == "__main__":
    main()
