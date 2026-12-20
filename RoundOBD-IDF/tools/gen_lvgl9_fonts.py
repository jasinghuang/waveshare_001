#!/usr/bin/env python3
"""Generate exact 4bpp anti-aliased LVGL 9 C fonts from the EXACT Google Fonts
used in obd-prototype/index.html: Rubik, Montserrat, Inter, and Noto Sans SC.

Merges Latin/digits from Rubik/Montserrat with CJK from NotoSansSC Bold so
every screen on the physical 1.75" AMOLED matches the browser preview 1:1.
"""
import os
from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
FONT_DIR = os.path.join(HERE, "fonts")
OUT_DIR = os.path.abspath(os.path.join(HERE, "..", "main"))

F_RUBIK = os.path.join(FONT_DIR, "Rubik-Bold.ttf")
F_MONT  = os.path.join(FONT_DIR, "Montserrat-Bold.ttf")
F_INTER = os.path.join(FONT_DIR, "Inter-Var.ttf")
F_NOTO  = os.path.join(FONT_DIR, "NotoSansSC-Var.ttf")

ASCII_PRINT = "".join(chr(c) for c in range(0x20, 0x7F))
EXTRA_SYM = "°·—–✓✕›‹•±℃×λ"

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
    "令低去当或执条查演现瓶看请辆送和慢站台"
)


def load_var_font(path: str, px: int, weight: int, opsz: int = None):
    f = ImageFont.truetype(path, px)
    axes = f.get_variation_axes()
    if axes:
        vals = []
        for a in axes:
            aname = a["name"].decode()
            if "Weight" in aname:
                vals.append(max(a["minimum"], min(a["maximum"], weight)))
            elif "Optical" in aname:
                v = opsz if opsz is not None else min(a["maximum"], max(a["minimum"], px))
                vals.append(v)
            else:
                vals.append(a["default"])
        f.set_variation_by_axes(vals)
    return f


def unique_sorted(s: str):
    return sorted({ord(ch) for ch in s})


def gen_lvgl9_font(name: str, latin_path: str, latin_w: int, cjk_path: str, cjk_w: int,
                   px: int, chars: str, tabular_digits: bool = False, tight_metrics: bool = False):
    f_lat = load_var_font(latin_path, px, latin_w)
    f_cjk = load_var_font(cjk_path, px, cjk_w) if cjk_path else None

    ascent, descent = f_lat.getmetrics()
    if f_cjk:
        ca, cd = f_cjk.getmetrics()
        ascent = max(ascent, ca)
        descent = max(descent, cd)
    line_height = ascent + descent
    base_line = descent

    cps = unique_sorted(chars)
    tab_adv = max(int(round(f_lat.getlength(d))) for d in "0123456789") if tabular_digits else None

    glyph_bitmaps = bytearray()
    glyph_dscs = [(0, 0, 0, 0, 0, 0)]  # glyph 0 reserved
    mapped_cps = []

    canvas_w = px * 3
    canvas_h = px * 3
    orig_x = px
    orig_y = px

    for cp in cps:
        ch = chr(cp)
        is_cjk = (cp >= 0x2E80) or (ch in "℃×λ")
        f = f_cjk if (is_cjk and f_cjk is not None) else f_lat

        adv_px = f.getlength(ch)
        adv_use = float(tab_adv) if (tabular_digits and '0' <= ch <= '9') else adv_px

        img = Image.new("L", (canvas_w, canvas_h), 0)
        draw = ImageDraw.Draw(img)
        draw.text((orig_x, orig_y), ch, fill=255, font=f, anchor="ls")
        bbox = img.getbbox()

        if bbox is None:
            glyph_dscs.append((len(glyph_bitmaps), int(round(adv_use * 16.0)), 0, 0, 0, 0))
            mapped_cps.append(cp)
            continue

        x0, y0, x1, y1 = bbox
        bw, bh = x1 - x0, y1 - y0
        crop = img.crop(bbox)
        pixels = list(crop.getdata())

        ofs_x = int(round((adv_use - bw) / 2.0)) if (tabular_digits and '0' <= ch <= '9') else (x0 - orig_x)
        # LVGL ofs_y: signed distance UPWARD from baseline to bottom of glyph bitmap
        ofs_y = orig_y - y1

        bm_idx = len(glyph_bitmaps)
        total_px = bw * bh
        for i in range(0, total_px, 2):
            p0 = (pixels[i] * 15 + 127) // 255
            p1 = (pixels[i + 1] * 15 + 127) // 255 if (i + 1) < total_px else 0
            glyph_bitmaps.append(((p0 & 0xF) << 4) | (p1 & 0xF))

        glyph_dscs.append((bm_idx, int(round(adv_use * 16.0)), bw, bh, ofs_x, ofs_y))
        mapped_cps.append(cp)

    if tight_metrics:
        non_empty = [g for g in glyph_dscs[1:] if g[3] > 0]
        if non_empty:
            max_top = max(g[3] + g[5] for g in non_empty)
            min_bot = min(g[5] for g in non_empty)
            base_line = max(0, -min_bot) + 2
            line_height = max_top + base_line + 2

    # Build LVGL 9 cmaps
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
            cmaps.append(("SPARSE_TINY", start_cp, span, gid_start, [c - start_cp for c in sub]))
        i = j

    lines = []
    lines.append(f"/* ===== {name} @ {px}px (4bpp AA, {len(mapped_cps)} glyphs, {len(glyph_bitmaps):,} bytes) ===== */")
    lines.append(f"static LV_ATTRIBUTE_LARGE_CONST const uint8_t {name}_bitmap[] = {{")
    for k in range(0, len(glyph_bitmaps), 16):
        lines.append("    " + ", ".join(f"0x{b:02x}" for b in glyph_bitmaps[k:k+16]) + ",")
    if not glyph_bitmaps:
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
                lines.append("    " + ", ".join(f"0x{v:04x}" for v in rels[k:k+16]) + ",")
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

    lines.append(f"static const lv_font_fmt_txt_dsc_t {name}_dsc = {{")
    lines.append(f"    .glyph_bitmap = {name}_bitmap,")
    lines.append(f"    .glyph_dsc = {name}_glyph_dsc,")
    lines.append(f"    .cmaps = {name}_cmaps,")
    lines.append("    .kern_dsc = NULL,")
    lines.append("    .kern_scale = 0,")
    lines.append(f"    .cmap_num = {len(cmaps)},")
    lines.append("    .bpp = 4,")
    lines.append("    .kern_classes = 0,")
    lines.append("    .bitmap_format = 0,")
    lines.append("    .stride = 0")
    lines.append("};\n")

    lines.append(f"const lv_font_t {name} = {{")
    lines.append("    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,")
    lines.append("    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,")
    lines.append("    .release_glyph = NULL,")
    lines.append(f"    .line_height = {line_height},")
    lines.append(f"    .base_line = {base_line},")
    lines.append("    .subpx = LV_FONT_SUBPX_NONE,")
    lines.append("    .underline_position = -2,")
    lines.append("    .underline_thickness = 2,")
    lines.append(f"    .dsc = &{name}_dsc,")
    lines.append("    .fallback = NULL,")
    lines.append("    .user_data = NULL")
    lines.append("};\n")

    print(f"{name:18s}: {len(mapped_cps):3d} glyphs, {len(glyph_bitmaps):7,d} B, line_h={line_height}, base={base_line}")
    return "\n".join(lines), len(glyph_bitmaps)


def main():
    c_parts = ['#include "ui_fonts.h"\n']
    total = 0

    specs = [
        # Exact prototype hero fonts (Rubik 900, Montserrat 800, Inter 900/300)
        ("font_rubik_148",   F_RUBIK, 900, None,   0, 148, "0123456789 ", True, True),
        ("font_mont_136",    F_MONT,  800, None,   0, 136, "0123456789:- ", True, True),
        ("font_inter_132_b", F_INTER, 900, None,   0, 132, "0123456789 ", True, True),
        ("font_inter_132_l", F_INTER, 300, None,   0, 132, "0123456789 ", True, True),
        ("font_rubik_112",   F_RUBIK, 800, None,   0, 112, "0123456789:.- ", True, True),
        ("font_mont_84",     F_MONT,  800, None,   0,  84, "0123456789:.+-sm ", True, True),
        ("font_rubik_54",    F_RUBIK, 800, None,   0,  54, "0123456789:.+-/%°ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz ", True, True),
        # Merged Montserrat/Rubik Bold + NotoSansSC Bold UI fonts (identical to browser CSS stack!)
        ("font_ui_34",       F_MONT,  800, F_NOTO, 700, 34, ASCII_PRINT + EXTRA_SYM + CJK_CHARS, False, False),
        ("font_ui_26",       F_MONT,  700, F_NOTO, 700, 26, ASCII_PRINT + EXTRA_SYM + CJK_CHARS, False, False),
        ("font_ui_20",       F_MONT,  700, F_NOTO, 600, 20, ASCII_PRINT + EXTRA_SYM + CJK_CHARS, False, False),
    ]

    for sp in specs:
        src, sz = gen_lvgl9_font(*sp)
        c_parts.append(src)
        total += sz

    h_code = """#pragma once
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

LV_FONT_DECLARE(font_rubik_148);
LV_FONT_DECLARE(font_mont_136);
LV_FONT_DECLARE(font_inter_132_b);
LV_FONT_DECLARE(font_inter_132_l);
LV_FONT_DECLARE(font_rubik_112);
LV_FONT_DECLARE(font_mont_84);
LV_FONT_DECLARE(font_rubik_54);
LV_FONT_DECLARE(font_ui_34);
LV_FONT_DECLARE(font_ui_26);
LV_FONT_DECLARE(font_ui_20);

#ifdef __cplusplus
}
#endif
"""

    os.makedirs(OUT_DIR, exist_ok=True)
    with open(os.path.join(OUT_DIR, "ui_fonts.h"), "w", encoding="utf-8") as f:
        f.write(h_code)
    with open(os.path.join(OUT_DIR, "ui_fonts.c"), "w", encoding="utf-8") as f:
        f.write("\n".join(c_parts))
    print(f"Total 4bpp LVGL 9 font bitmaps: {total:,} bytes ({total/1024:.1f} KB)")


if __name__ == "__main__":
    main()
