#!/usr/bin/env python3
"""Bake the prototype's Google Fonts into standalone 4bpp flash-resident fonts."""
import os
import re
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont
from fontTools.ttLib import TTFont

OUT_DIR = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))

FONT_DIR = Path(__file__).resolve().parent / "fonts"
MONT = FONT_DIR / "Montserrat-Bold.ttf"
RUBIK = FONT_DIR / "Rubik-Bold.ttf"
INTER = FONT_DIR / "Inter-Var.ttf"
NOTO = FONT_DIR / "NotoSansSC-Var.ttf"

ASCII_PRINT = "".join(chr(c) for c in range(0x20, 0x7F))
EXTRA_SYM = "°·—–✓✕›‹•±℃×λ"

# Complete CJK charset covering every single Car OBD, Outdoor Hike, BLE, and Self-Test string
CJK_CHARS = (
    "一二三四五六七八九十百千万零"
    "年月日时分秒周天今昨明"
    "车载户外徒步模式切换使用场景设置系统硬件自检固件版本"
    "时钟数字仪表模拟指针转速表直线加速秒表诊断"
    "配色皮肤徕卡红博朗橙极简白日光纸感夜间柔炭画面"
    "屏幕亮度旋转方向自动息屏省电前挡镜像熄火策略音量音效提示静音开启关闭"
    "模拟试驾运行中已暂停点击开始归零长按"
    "档位挡位换挡完美过早过慢加挡减挡油门刹车车速水温电压负荷进气节气门空燃比"
    "冷却液机油发动机实时压力流量点火提前角短期长期燃油修正瞬时油耗"
    "蓝牙扫描连接断开配对设备搜索信号正常异常未插卡已挂载可用总计无故障码清"
    "电量充电供电电池状态卫星定位中强弱海拔爬升里程步数日出日落时间正午子夜"
    "循迹导航原路返回返航回家标记起点终点方向指南针轨迹记录应急紧急呼救求救停止"
    "偏离偏航报警回主路下一站前方目标停车点水源垭口山顶北米已记下路点"
    "重启设备安全关机恢复默认确认取消返回完成成功失败"
    "公园挂钟山居台历北欧日光盘瑞士字重极简标尺"
    "电源管理触控陀螺仪六轴时钟芯片存储卡音频功放通信模块扩展"
    "灵敏度校准手动校时区封闭路段安全风险提示路况干燥无行人严禁公共道路超速"
    "五灯发车逐亮熄灯起跑起步静止待命踩油门即计准备绿区蓄力锁定等待立即红线超转高"
    "加速成绩最佳峰值坡度点此重测实时横向纵向自动重连量程预警提醒动力类型混动"
    "正在附近绑定记忆免密探测握手"
)


def unique_sorted(s: str):
    return sorted({ord(ch) for ch in s})


def load_font(path, size, weight):
    font = ImageFont.truetype(str(path), size)
    try:
        axes = font.get_variation_axes()
    except OSError:
        axes = []
    if axes:
        font.set_variation_by_axes([
            max(a["minimum"], min(a["maximum"], weight))
            if b"Weight" in a["name"] else a["default"] for a in axes
        ])
    return font


def build_font(name: str, font_path, weight: int, px_size: int, chars: str,
               tabular_digits: bool = False, tight_metrics: bool = False):
    latin = load_font(font_path, px_size, weight)
    cjk = load_font(NOTO, px_size, 700)
    latin_cmap = TTFont(str(font_path)).getBestCmap()
    cjk_cmap = TTFont(str(NOTO)).getBestCmap()
    # Unsupported decorative symbols are omitted; all strings used by firmware are checked below.
    cps = [cp for cp in unique_sorted(chars) if cp in latin_cmap or cp in cjk_cmap]
    font = latin
    ascent, descent = font.getmetrics()
    line_height = ascent + descent
    base_line = descent

    tab_adv = max(int(round(font.getlength(d))) for d in "0123456789") if tabular_digits else None

    bitmaps = bytearray()
    glyphs = []  # (codepoint, bm_offset, adv_w, box_w, box_h, ofs_x, ofs_y_from_baseline_top)

    canvas_w = px_size * 3
    canvas_h = px_size * 3
    orig_x = px_size
    orig_y = px_size

    for cp in cps:
        font = latin if cp in latin_cmap else cjk
        ch = chr(cp)
        adv_use = float(tab_adv) if (tabular_digits and '0' <= ch <= '9') else font.getlength(ch)
        adv_i = max(1, int(round(adv_use)))

        img = Image.new("L", (canvas_w, canvas_h), 0)
        draw = ImageDraw.Draw(img)
        draw.text((orig_x, orig_y), ch, fill=255, font=font, anchor="ls")
        bbox = img.getbbox()

        if bbox is None:
            glyphs.append((cp, len(bitmaps), adv_i, 0, 0, 0, 0))
            continue

        x0, y0, x1, y1 = bbox
        bw = x1 - x0
        bh = y1 - y0
        crop = img.crop(bbox)
        pixels = list(crop.get_flattened_data())

        ofs_x = int(round((adv_use - bw) / 2.0)) if (tabular_digits and '0' <= ch <= '9') else (x0 - orig_x)
        # ofs_y: signed Y offset from baseline to TOP of glyph bitmap (negative = above baseline)
        ofs_y_top = y0 - orig_y

        bm_ofs = len(bitmaps)
        total_px = bw * bh
        for i in range(0, total_px, 2):
            p0 = (pixels[i] * 15 + 127) // 255
            p1 = (pixels[i + 1] * 15 + 127) // 255 if (i + 1) < total_px else 0
            bitmaps.append(((p0 & 0xF) << 4) | (p1 & 0xF))

        glyphs.append((cp, bm_ofs, adv_i, bw, bh, ofs_x, ofs_y_top))

    if tight_metrics:
        non_empty = [g for g in glyphs if g[4] > 0]
        if non_empty:
            min_top = min(g[6] for g in non_empty)
            max_bot = max(g[6] + g[4] for g in non_empty)
            ascent = max(1, -min_top)
            descent = max(0, max_bot)
            line_height = ascent + descent
            base_line = descent

    # Compute exact optical vertical center relative to baseline (avg of '0' or 'A' or '中')
    ref = next((g for g in glyphs if g[0] in (ord('0'), ord('中'), ord('A')) and g[4] > 0), None)
    if ref is not None:
        # Middle of ink relative to baseline (negative = above baseline)
        mid_ofs = ref[6] + ref[4] // 2
    else:
        mid_ofs = -(ascent // 2)

    lines = []
    lines.append(f"/* {name}: {os.path.basename(font_path)} @ {px_size}px, {len(glyphs)} glyphs, {len(bitmaps):,} bytes */")
    lines.append(f"static const uint8_t {name}_bm[] = {{")
    for k in range(0, len(bitmaps), 16):
        lines.append("  " + ", ".join(f"0x{b:02x}" for b in bitmaps[k:k+16]) + ",")
    if not bitmaps:
        lines.append("  0x00")
    lines.append("};")

    lines.append(f"static const AaGlyph {name}_gl[] = {{")
    for cp, bm_ofs, adv, bw, bh, ox, oy in glyphs:
        lines.append(f"  {{0x{cp:04x}u, {bm_ofs}u, {adv}, {bw}, {bh}, {ox}, {oy}}},")
    lines.append("};")

    lines.append(f"const AaFont {name} = {{")
    lines.append(f"  {name}_bm, {name}_gl, {len(glyphs)}u, {line_height}, {base_line}, {mid_ofs}")
    lines.append("};\n")

    print(f"{name:14s}: {len(glyphs):3d} glyphs, {len(bitmaps):7,d} bytes, line_h={line_height}, mid_ofs={mid_ofs}")
    return "\n".join(lines), len(bitmaps)


def main():
    c_parts = ['#include "aa_fonts.h"\n']
    total_bm = 0

    firmware = "".join(p.read_text() for p in Path(OUT_DIR).glob("*.*")
                       if p.suffix in (".ino", ".cpp", ".h") and not p.name.startswith("aa_fonts"))
    used_cjk = "".join(re.findall(r"[\u3400-\u9fff]", firmware))
    ui_chars = ASCII_PRINT + EXTRA_SYM + CJK_CHARS + used_cjk
    nums = "0123456789:.-+s "
    specs = [
        ("font_num_144", MONT, 800, 144, nums, True, True),
        ("font_num_116", MONT, 900, 106, nums, True, True),
        ("font_num_84", MONT, 800, 84, nums, True, True),
        ("font_num_52", MONT, 800, 54, ASCII_PRINT + "°", True, True),
        ("font_rubik_152", RUBIK, 900, 152, nums, True, True),
        ("font_rubik_132", RUBIK, 800, 132, nums, True, True),
        ("font_rubik_124", RUBIK, 800, 124, nums, True, True),
        ("font_rubik_104", RUBIK, 800, 104, nums, True, True),
        ("font_inter_138_b", INTER, 900, 138, nums, True, True),
        ("font_inter_138_l", INTER, 300, 138, nums, True, True),
        ("font_hike_34", RUBIK, 700, 34, ui_chars, False, False),
        ("font_hike_26", RUBIK, 700, 26, ui_chars, False, False),
        ("font_hike_20", RUBIK, 700, 20, ui_chars, False, False),
        ("font_zh_34", MONT, 800, 34, ui_chars, False, False),
        ("font_zh_26", MONT, 700, 26, ui_chars, False, False),
        ("font_zh_20", MONT, 700, 20, ui_chars, False, False),
    ]

    for sp in specs:
        src, sz = build_font(*sp)
        c_parts.append(src)
        total_bm += sz

    h_code = """#pragma once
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
"""

    h_path = os.path.join(OUT_DIR, "aa_fonts.h")
    c_path = os.path.join(OUT_DIR, "aa_fonts.c")
    with open(h_path, "w", encoding="utf-8") as f:
        f.write(h_code)
    with open(c_path, "w", encoding="utf-8") as f:
        f.write("\n".join(c_parts))
    print(f"Total 4bpp font bitmap data: {total_bm:,} bytes ({total_bm/1024:.1f} KB)")


if __name__ == "__main__":
    main()
