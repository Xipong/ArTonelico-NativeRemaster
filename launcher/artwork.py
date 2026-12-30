"""Draw the background and icon into AGENT_OUT_DIR. Not part of runtime or build.

Designed in 1120 x 660 logical coordinates. Render with NumPy 2.6.0 and Pillow
13.0.0; the approved JPEG and ICO are checked in, so building needs neither.
"""
from PIL import Image, ImageDraw
import math as m
import random
import numpy as np
import os
from pathlib import Path
out = Path(os.environ['AGENT_OUT_DIR'])
S = 2
W, H = (1120 * S, 660 * S)
A = (W, H)
random.seed(168)
R = random.uniform
sin = m.sin
cos = m.cos
pi = m.pi
rng = np.random.default_rng(411)
y, x = np.ogrid[:H, :W]
x = x.astype('f') / S
y = y.astype('f') / S

def noise(s, t=0):
    return np.array(Image.fromarray(rng.standard_normal((int(660 / (t or s)) + 1, int(1120 / s) + 1), dtype='f')).resize(A, Image.Resampling.BICUBIC))

def fractal_noise(s, n, sc=1):
    return sum((noise(s / 2 ** k, s / 2 ** k * sc) * 0.55 ** k for k in range(n)))

def C(h):
    return np.array(list(bytes.fromhex(h)), dtype='f')

def mix(a, b, t):
    return a + (b - a) * t.clip(0, 1)[..., None]

def pal(a, b, t):
    return mix(C(a), C(b), t)

def canvas(z):
    return Image.fromarray(z.clip(0, 255).astype('uint8'))

def pts(p):
    return [(round(a * S), round(b * S)) for a, b in p]

def line(p, c, w=0.5):
    d.line(pts(p), '#' + c, max(1, round(w * S)))

def poly(p, c):
    d.polygon(pts(p), '#' + c)

def dot(x, y, r, c, h=None):
    h = h or r
    d.ellipse(pts([(x - r, y - h), (x + r, y + h)]), '#' + c)

def arc(a, b, r, c, w=0.5, u=0, v=360, h=None):
    h = h or r
    d.arc(pts([(a - r, b - h), (a + r, b + h)]), u, v, '#' + c, round(w * S))

def column(a, b, w, h, c):
    poly([(a, b), (a + w, b), (a + w, b + h), (a, b + h)], c)


# Afternoon light above the cloud sea
l = np.hypot((x - 681) * 0.74, y - 366)
v = fractal_noise(74, 7, 0.22)
z = pal('0a183c', '21639d', (560 - l + v * 6) / 300)
z = mix(z, C('64cbe4'), (275 - l + v * 4) / 172)
z = mix(z, C('ffffe3'), (132 - l + v * 6) / 103)
z += np.maximum(0, (v - 1.0) * 12)[..., None] * (y / 270).clip(0, 1)[..., None]
z += np.maximum(0, (np.sin(np.arctan2(y - 339, x - 684) * 88) + np.sin(np.arctan2(y - 339, x - 684) * 52)) * 3)[..., None]
im = canvas(z)
d = ImageDraw.Draw(im, 'RGBA')
del z
for i in range(510):
    a = R(0, 1120)
    b = R(0, 310)
    r = R(0.13, 0.75)
    dot(a, b, r, 'fff9da' + random.choice(['5c', 'aa', 'dc']))
    if i % 44 == 0:
        for dx, dy in [(0, 3), (2, 0)]:
            line([(a - dx, b - dy), (a + dx, b + dy)], 'fff7cdb5')
for i in range(13):
    a = R(610, 1180)
    b = R(0, 232)
    line([(a, b), (a - 151, b + 43)], 'cbeaff42')
    dot(a - 151, b + 43, 0.85, 'fff9c6cb')


# astrolabe
X, Y = (805, 261)
for r, u, j in [(219, 0, 360), (224, 185, 332), (238, 198, 339), (257, 186, 270), (193, 215, 390), (191, 278, 359), (160, 240, 318), (278, 240, 313)]:
    arc(X, Y, r, 'fff2bda6', 0.5, u, j)
for i in range(360):
    t = i * pi / 180
    a, b = (cos(t), sin(t))
    if i % 30 == 0:
        q, w = (X + a * 219, Y + b * 219)
        poly([(q + a * 11, w + b * 11), (q + b * 4, w - a * 4), (q - a * 11, w - b * 11), (q - b * 4, w + a * 4)], 'ffe4a3')
        dot(q, w, 2, '28508b')
        arc(q, w, 8, 'ffedc3')
    elif i % 2 == 0:
        r = 223 + (8 if i % 10 == 0 else 0)
        line([(X + a * 219, Y + b * 219), (X + a * r, Y + b * r)], 'fffbd8a0')
for r in [236, 258]:
    for i in range(100):
        t = R(2.95, 6.42)
        dot(X + r * cos(t), Y + r * sin(t), R(0.25, 0.9), 'fff8cbaf')


# distantly orbiting land
for a, b, g in [(544, 295, 0.38), (976, 244, 0.24), (1032, 193, 0.115), (568, 246, 0.075), (639, 238, 0.048), (1094, 264, 0.56)]:
    for j in range(68):
        o = R(-85, 85)
        h = 1 - abs(o) / 85
        w = R(1, 12) * g
        k = a + o * g
        p = b - R(1, 98) * g * h ** 2
        column(k, p, w, b - p + R(1, 110) * h * g, '598bb3' if j % 3 else '91d2dd')
        column(k, p, w * 0.22, b - p, 'ffe7b0')
    for j in range(3):
        arc(a, b + j * g * 9, g * (101 - j * 9), 'fffcdb', h=11 * g)

def clouds(base, banks, palette, amp):
    global im, d
    t = y - base + np.zeros_like(x)
    for a, b, w, h in banks:
        t = np.maximum(t, (1 - np.hypot((x - a) / w, (y - b) / h)) * h)
    n = fractal_noise(47 * amp, 7, 0.73) * 11 * amp
    t = t + n
    sun = (1 - np.hypot((x - 665) * 0.75, y - 360) / 390).clip(0, 1)
    light = (t * 0.6 + t[:, (np.arange(W) + round(11 * S * amp)).clip(0, W - 1)] * 0.4 - n * 0.15) / amp
    tone = np.array(im, dtype='f')
    cc = pal(palette[0], palette[1], (light - 1) / 5)
    cc = mix(cc, C(palette[2]), (light - 10) / 14)
    cc = mix(cc, C(palette[3]), (light - 29) / 26)
    cc += sun[..., None] * np.array([49, 32, 12], dtype='f')
    cc += np.maximum(0, n * 0.52)[..., None]
    im = canvas(mix(tone, cc, (t + 0.35) * 2))
    d = ImageDraw.Draw(im, 'RGBA')
clouds(359, [(512, 341, 150, 71), (406, 301, 71, 77), (1080, 324, 113, 55), (982, 362, 99, 63), (851, 375, 161, 56), (1124, 309, 83, 100)], ['fffedd', 'fad8b4', '92bfd5', '6899c1'], 0.72)

def cable(a, b, c, e, h, col, w=0.5):
    line([(a + (c - a) * t, b + (e - b) * t + h * 4 * t * (1 - t)) for t in (i / 90 for i in range(91))], col, w)
for k in range(4):
    cable(430, 290 + k * 4, 825, 225, 129 + k * 5, '62799d')
for k in range(5):
    cable(789, 185 + k, 1160, 210 - k * 9, 141 + k * 2, '56749a')


# Tower of the Hymn, observatories, shadow polygons, inhabited lit galleries
night = '152747'
navy = '233858'
mauve = '4d5876'
stone = '8aa4b6'
gold = 'dd9960'
lit = 'ffebbc'
ice = 'b3ffff'

def shaft(a, b, w, h, tint=navy):
    column(a - w * 0.5, b, w, h, tint)
    column(a - w * 0.5, b, w * 0.3, h, stone)
    column(a - w * 0.5, b, w * 0.11, h, lit)
    column(a + w * 0.22, b, w * 0.16, h, night)
    for k in range(int(w / 2)):
        q = a + R(-0.47, 0.45) * w
        r = b + R(0, h)
        column(q, r, R(0.25, 1.3), R(0, b + h - r), random.choice([night, stone, night, mauve, gold]) + '99')
    for k in range(int(w * h / 160)):
        q = a + R(-0.36, 0.41) * w
        r = b + R(0, h)
        column(q, r, 0.6, R(0.6, 2.4), random.choice([lit, ice, gold]))

def ridge(a, b, w, h, c=navy):
    poly([(a - w, b), (a + w, b), (a + w * 0.63, b + h * 0.5), (a + w * 0.3, b + h), (a - w * 0.29, b + h), (a - w * 0.8, b + h * 0.4)], c)
    for i in range(int(w)):
        f = R(-1, 1)
        u = a + f * w
        v = a + f * w * 0.32
        g = R(0.1, 1) * h
        line([(u, b), (u * 0.73 + v * 0.27, b + g * 0.4), (v, b + g)], random.choice([night, navy, mauve, stone if f < 0 else night]), R(0.5, 2))
    line([(a - w, b), (a - w * 0.8, b + h * 0.4), (a - w * 0.29, b + h)], lit, 1.5)

def ring(a, b, w, h):
    for j, c in enumerate([night, stone, navy, night, gold, lit]):
        dot(a, b + h * (1 - j / 5), w, c, w * 0.081)
    dot(a, b, w * 0.94, mauve, w * 0.067)
    for j in range(int(w * 0.84)):
        f = R(-1, 1)
        q = a + f * w
        r = b + w * 0.081 * (1 - f * f) ** 0.5
        column(q, r + 1, R(0.3, 1.5), R(0.5, h), random.choice([night, gold, ice, lit, navy]))

def spire(a, b, w, h):
    shaft(a, b - h * 0.72, w, h * 0.72)
    poly([(a - w * 0.52, b - h * 0.65), (a, b - h), (a + w * 0.52, b - h * 0.65)], night)
    line([(a - w * 0.52, b - h * 0.65), (a, b - h)], lit, 1)
    ring(a, b - h * 0.58, w * 0.66, 1.5)

def city(a, b, w, h):
    for j in range(int(w * 0.7)):
        o = R(-1, 1)
        q = a + o * w
        g = h * R(0.12, 1) * (1 - abs(o) * 0.7)
        k = R(1.5, 8)
        if j % 5:
            shaft(q, b - g, k, g + 2)
        else:
            spire(q, b, k, g * 1.52)
for a, b, w, h in [(589, 411, 58, 43), (1030, 390, 49, 60), (957, 375, 25, 23)]:
    ridge(a, b, w, 101)
    city(a, b, w, h)
    ring(a, b, w * 1.14, 4)
clouds(421, [(1106, 446, 130, 113), (926, 458, 101, 64), (520, 404, 120, 54), (651, 449, 199, 62), (366, 347, 106, 108)], ['ffefbb', 'eeb99c', '8d92bb', '476995'], 1)
for j in range(6):
    cable(807, 197 + j * 4, 1160, 362 + j * 5, 128 + j * 4, navy, 1)
    cable(805, 224 + j * 2, 418, 423 + j * 3, 98 + j * 2, mauve)
shaft(X, 116, 17, 456)
spire(X, 194, 12, 168)
spire(X - 10, 187, 4, 91)
spire(X + 7, 215, 4, 127)
for j in range(5):
    ring(X, 131 + j * 7, 12 + j * 2, 2)
for i in [-1, 1]:
    for j in range(3):
        a = X + i * (45 + j * 15)
        q = 178 + j * 26
        poly([(a, q), (a + i * 5, q + 65), (X + i * 17, q + 139), (X + i * 22, q + 98)], navy)
        line([(a, q), (a + i * 4, q + 62), (X + i * 18, q + 131)], gold, 1.2)
        spire(a, q + 61, 4, 99 - j * 5)
        ring(a, q + 35, 9, 2)
        cable(a, q + 6, X, 99 + j * 9, 33, lit)
for b, w, h in [(174, 30, 51), (224, 53, 79), (278, 42, 45), (316, 86, 134), (369, 111, 204)]:
    ridge(X, b, w, h)
    ring(X, b, w + 4, 4)
    shaft(X, b + int(h * 0.6), w * 0.6, h * 0.5)
    for i in [-1, 1]:
        for j in range(4):
            a = X + i * (w * 0.64 + j * 2)
            line([(a, b + 4), (a, b + h * 0.37), (X + i * w * 0.24, b + h)], gold if j == 2 else navy, 1.3)
    if w >= 53:
        city(X, b, w * 0.86, 41 if b != 369 else 55)
    ring(X, b, w + 5, 4)
    ring(X, b + 10, w * 0.84, 2)


# Crenellated brass foundations, glass pendulum
for j in range(2):
    c = night if not j else stone
    for t in range(20):
        a = X - 99 + 10 * t
        w = (a - X) / 100
        line([(a + j, 381), (a + j - w * 12, 419), (a - w * 44 + j, 496)], c, 3 if not j else 0.5)
for i in range(720):
    w = R(-1, 1)
    u = R(0, 83)
    a = X + (95 - 0.5 * u) * w
    b = 388 + u
    column(a, b, R(0.2, 1.3), R(0.25, 5), random.choice([gold, ice, lit, navy, night, navy, mauve]) + 'c0')
for j in range(7):
    b = 371 + j * 2
    arc(X, b, 114 - j * 2, [lit, night, '2c4b62', gold, 'ffdba1', night, '72c4de'][j], 2, 0, 180, 10)
for j in range(67):
    a = R(-1, 1)
    q = X + a * 110
    r = 373 + 10 * (1 - a * a) ** 0.5
    column(q, r, 1, R(2, 7), random.choice([navy, night, lit]))
for a, b, w in [(X, 368, 9), (X - 61, 370, 4), (X + 61, 370, 4), (X, 222, 6), (X, 314, 7)]:
    for k, c in [(1.4, lit), (1.2, night), (0.7, '3ac9d3'), (0.34, 'fffdd7')]:
        g = k * w
        poly([(a, b - g * 1.9), (a + g, b), (a, b + g * 2.7), (a - g, b)], c)
for i in [-1, 1]:
    for k in range(4):
        a = X + i * (79 + 12 * k)
        q = 365 + 4 * k
        spire(a, q, 7, 111 - 17 * k)
        cable(a, q - 41, X, 216, 51, night)
        cable(a, q - 40, X, 216, 47, lit)
for j in range(4):
    arc(X, 276 + j * 3, 103 + j * 5, 'fff1c8b3', 1 if j == 1 else 0.5, 0, 180, 13 + j * 2)
for i in range(8):
    a = X + R(-76, 76)
    b = R(373, 408)
    line([(a, b), (a + R(-15, 15), 515)], night, 1.2)
for a, b in [(X, 94), (X, 159), (X - 45, 152), (X + 45, 152), (X, 42), (X - 116, 301)]:
    for r in range(13, 0, -1):
        dot(a, b, r, 'ffe8a208')
    dot(a, b, 1.5, 'fffee8')
    line([(a - 7, b), (a + 7, b)], lit)
    line([(a, b - 11), (a, b + 11)], lit)
clouds(511, [(1126, 481, 166, 126), (987, 511, 128, 100), (807, 562, 197, 97), (596, 530, 169, 102), (349, 479, 152, 91)], ['ffe8b9', 'c09396', '535887', '253760'], 1.32)
clouds(603, [(1113, 611, 196, 131), (846, 626, 173, 58), (483, 613, 193, 140)], ['d4a396', '646087', '253460', '141e41'], 1.5)


# gulls
for a, b, w in [(1005, 292, 5), (1028, 274, 9), (1063, 269, 6), (1085, 251, 3), (684, 301, 3), (654, 295, 4), (672, 291, 2), (967, 306, 2), (953, 307, 2)]:
    poly([(a - w, b - w * 0.45), (a - w * 0.36, b - w * 0.45), (a, b), (a + w * 0.38, b - w * 0.65), (a + w, b - w * 0.78), (a + w * 0.43, b - w * 0.43), (a, b + w * 0.33)], '17294e')
for i in range(220):
    a, b = (R(280, 1120), R(335, 645))
    dot(a, b, R(0.2, 1), random.choice(['fff4b89a', 'ffbc7f9e', 'fff2d6d3']))


# Light scatter and grain
z = np.asarray(im, dtype='f')
t = np.hypot(x - 683, y - 341)
z += np.exp(-t[..., None] / 65) * np.array([139, 88, 41], dtype='f')
z += np.exp(-t[..., None] / 11) * 125
z = mix(z, C('081328'), ((690 - x) / 342).clip(0, 1) ** 1.39 * 0.9)
z = mix(z, C('070e22'), ((y - 460) / 206).clip(0, 1) ** 1.6 * 0.94)
z = mix(z, C('0a1429'), ((133 - y) / 165).clip(0, 1) ** 2 * 0.52)
z += rng.standard_normal((H, W, 1), dtype='f') * 2.6
im = canvas(z)
im.save(out / 'Sea.jpg', quality=96, subsampling=0)


# Crystal emblem for the taskbar and Explorer
im = Image.new('RGBA', (512, 512))
d = ImageDraw.Draw(im)
d.rounded_rectangle((12, 12, 499, 499), radius=106, fill='#0e213a', outline='#e5c282', width=11)
for i in [125, 166]:
    d.ellipse((256 - i, 256 - i, 256 + i, 256 + i), outline='#c39a61', width=6)
for a in [1, -1]:
    for b in [1, -1]:
        d.polygon([(256 + a * x, 256 + b * y) for x, y in [(205, 0), (117, 26), (58, 112), (63, 57)]], fill='#ffdc96')
for u, v, c in [(107, 222, '#11243f'), (95, 209, '#fff2c7'), (77, 172, '#14223c'), (57, 125, '#70e1e9'), (22, 77, '#fff9e4')]:
    d.polygon([(256 - u, 256), (256, 256 - v), (256 + u, 256), (256, 256 + v)], fill=c)
im.save(out / 'Mark.ico', sizes=[(i, i) for i in [16, 24, 32, 48, 64, 128, 256]])
