# -*- coding: utf-8 -*-
"""生成"断网关机助手"图标 app.ico（纯 Python + zlib，无第三方依赖）。
设计：蓝色渐变圆角方底 + 白色电源符号（呼应"关机"核心功能），超采样抗锯齿。
同时输出 app_preview.png 便于预览。"""
import struct, zlib, math, os

OUT_DIR = os.path.dirname(os.path.abspath(__file__))
ICO_PATH = os.path.join(OUT_DIR, "app.ico")
PREVIEW_PATH = os.path.join(OUT_DIR, "app_preview.png")


def clamp(v, a=0.0, b=1.0):
    return max(a, min(b, v))


def lerp(a, b, t):
    return a + (b - a) * t


def sd_round_rect(px, py, hx, hy, r):
    qx = abs(px) - (hx - r)
    qy = abs(py) - (hy - r)
    return math.hypot(max(qx, 0.0), max(qy, 0.0)) + min(max(qx, qy), 0.0) - r


def sd_circle(px, py, r):
    return math.hypot(px, py) - r


def seg_dist(px, py, ax, ay, bx, by):
    dx, dy = bx - ax, by - ay
    t = clamp(((px - ax) * dx + (py - ay) * dy) / (dx * dx + dy * dy))
    return math.hypot(px - (ax + t * dx), py - (ay + t * dy))


def render(size, ss=4):
    """在 [-1,1] 归一化坐标下用 SDF + 超采样渲染单个尺寸。"""
    img = []
    gap_half = math.radians(32)      # 电源符号顶部缺口半角
    R = 0.47                          # 圆环半径
    RING = 0.12                       # 圆环线宽
    for oy in range(size):
        row = []
        for ox in range(size):
            r_acc = g_acc = b_acc = 0.0
            cnt = 0
            a_acc = 0.0
            for sy in range(ss):
                for sx in range(ss):
                    x = (ox + (sx + 0.5) / ss) / size * 2.0 - 1.0
                    y = (oy + (sy + 0.5) / ss) / size * 2.0 - 1.0
                    # 圆角方底
                    d_bg = sd_round_rect(x, y, 0.90, 0.90, 0.245)
                    if d_bg > 0.0:
                        continue
                    # 对角渐变：左上亮蓝 -> 右下深蓝
                    t = clamp((x + y + 1.8) / 3.6)
                    cr = lerp(0x5B, 0x1E, t)
                    cg = lerp(0xA9, 0x5B, t)
                    cb = lerp(0xFF, 0xD8, t)
                    # 顶部内侧高光（玻璃质感）
                    if y < -0.55 and d_bg < -0.03:
                        hi = 0.13 * clamp((-y - 0.55) / 0.35)
                        cr += hi * 255
                        cg += hi * 255
                        cb += hi * 255
                    # 电源符号：圆环（顶部留缺口）
                    d_ring = abs(sd_circle(x, y, R)) - RING / 2.0
                    on_ring = d_ring < 0.0
                    if on_ring:
                        ang = math.atan2(-y, x)          # 数学坐标，顶部≈pi/2
                        da = abs(ang - math.pi / 2.0)
                        da = min(da, 2 * math.pi - da)
                        if da < gap_half:
                            on_ring = False
                    # 电源符号：中轴竖线
                    d_line = seg_dist(x, y, 0.0, -0.88, 0.0, -0.13) - RING / 2.0
                    on_line = d_line < 0.0
                    if on_ring or on_line:
                        cr = cg = cb = 252.0
                    r_acc += cr
                    g_acc += cg
                    b_acc += cb
                    a_acc += 255.0
                    cnt += 1
            if cnt:
                n = ss * ss
                row.append((int(clamp(r_acc / cnt, 0, 255)),
                            int(clamp(g_acc / cnt, 0, 255)),
                            int(clamp(b_acc / cnt, 0, 255)),
                            int(a_acc / n)))
            else:
                row.append((0, 0, 0, 0))
        img.append(row)
    return img


def png_chunk(tag, data):
    c = tag + data
    return struct.pack(">I", len(data)) + c + struct.pack(">I", zlib.crc32(c) & 0xFFFFFFFF)


def img_png(img):
    size = len(img)
    raw = b"".join(b"\x00" + bytes(v for px in row for v in px) for row in img)
    ihdr = struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)
    return (b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR", ihdr) +
            png_chunk(b"IDAT", zlib.compress(raw, 9)) + png_chunk(b"IEND", b""))


def main():
    # 必须从大到小：rc.exe 编译 ICO 时只取第一个尺寸作为图标资源，
    # 若小的在前（16x16）窗口图标会发虚；256 在前则资源是大图，Windows 自动缩放。
    sizes = [256, 128, 64, 48, 32, 16]
    entries = []
    datas = []
    data_offset = 6 + 16 * len(sizes)   # ICONDIR(6) + 所有 ICONDIRENTRY(16*N)
    for s in sizes:
        data = img_png(render(s))
        datas.append(data)
        dim = 0 if s >= 256 else s
        entries.append(struct.pack("<BBBBHHII", dim, dim, 0, 0, 1, 32,
                                   len(data), data_offset))
        data_offset += len(data)
    hdr = struct.pack("<HHH", 0, 1, len(entries))
    open(ICO_PATH, "wb").write(hdr + b"".join(entries) + b"".join(datas))
    open(PREVIEW_PATH, "wb").write(img_png(render(256, ss=4)))
    print("ICO written:", ICO_PATH, os.path.getsize(ICO_PATH), "bytes,", len(sizes), "sizes")
    print("Preview:", PREVIEW_PATH)


if __name__ == "__main__":
    main()
