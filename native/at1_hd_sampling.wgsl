// Compressed DDS base level in the immutable per-submit data arena; no BC device
// feature, texture binding, decoded full-pack allocation, or native CLUT lookup.
// Metadata: payload word, width, height, origin x/y, source width/height, BC format.
override HAS_HD: bool = false;
fn hd_rgb565(v: u32) -> vec3<u32> {
    let r = (v >> 11u) & 31u;
    let g = (v >> 5u) & 63u;
    let b = v & 31u;
    return vec3<u32>((r << 3u) | (r >> 2u), (g << 2u) | (g >> 4u), (b << 3u) | (b >> 2u));
}
fn hd_wrap(p: i32, scale: i32, size: i32, m: u32, mn: u32, mx: u32) -> i32 {
    switch m {
        case 0u { return ((p % (size * scale)) + size * scale) % (size * scale); }
        case 1u { return clamp(p, 0, size * scale - 1); }
        case 2u { return clamp(p, i32(mn) * scale, max(i32(mn) * scale, (i32(mx) + 1) * scale - 1)); }
        default {
            let t = select(p / scale, (p - scale + 1) / scale, p < 0);
            return i32((u32(t) & mn) | mx) * scale + p - t * scale;
        }
    }
}
fn hd_tap(s: Setup, hx: i32, hy: i32) -> u32 {
    let h = s.hd;
    let width = data[h + 1u];
    let height = data[h + 2u];
    let ox = i32(data[h + 3u]);
    let oy = i32(data[h + 4u]);
    let xs = i32(width / data[h + 5u]);
    let ys = i32(height / data[h + 6u]);
    let x = u32(clamp(hd_wrap(hx + ox * xs, xs, 1 << s.tw, mode(s, 24u, 2u), s.minu, s.maxu) - ox * xs, 0, i32(width) - 1));
    let y = u32(clamp(hd_wrap(hy + oy * ys, ys, 1 << s.th, mode(s, 26u, 2u), s.minv, s.maxv) - oy * ys, 0, i32(height) - 1));
    let fmt = data[h + 7u] & 255u; // high bits are replacement sampling policy
    if (fmt == 4u || fmt == 5u) {
        let base = data[h];
        let pixel = y * width + x;
        let size = arrayLength(&data);
        if (base >= size || pixel >= size - base) { return 0u; }
        let v = data[base + pixel];
        if (fmt == 4u) { return v; }
        return (v & 0xff00ff00u) | ((v & 255u) << 16u) | ((v >> 16u) & 255u);
    }
    if (fmt < 1u || fmt > 3u) { return 0u; }
    let words = select(4u, 2u, fmt == 1u);
    let at = data[h] + ((y / 4u) * ((width + 3u) / 4u) + x / 4u) * words;
    if (at + words > arrayLength(&data)) { return 0u; }
    let c = at + select(2u, 0u, fmt == 1u);
    let a = data[c] & 65535u;
    let b = data[c] >> 16u;
    let p = (y & 3u) * 4u + (x & 3u);
    let n = (data[c + 1u] >> (p * 2u)) & 3u;
    let ca = hd_rgb565(a);
    let cb = hd_rgb565(b);
    var rgb = ca;
    var alpha = 255u;
    if (n == 1u) { rgb = cb; }
    if (n >= 2u) {
        if (fmt == 1u && a <= b) {
            rgb = (ca + cb) / 2u;
            if (n == 3u) { rgb = vec3<u32>(0u); alpha = 0u; }
        } else {
            rgb = (ca * select(1u, 2u, n == 2u) + cb * select(2u, 1u, n == 2u)) / 3u;
        }
    }
    if (fmt == 2u) { alpha = ((data[at + p / 8u] >> ((p % 8u) * 4u)) & 15u) * 17u; }
    if (fmt == 3u) {
        let a0 = data[at] & 255u;
        let a1 = (data[at] >> 8u) & 255u;
        let bit = p * 3u;
        // Alpha indices start at bit 16; support the tap crossing the 32-bit boundary.
        var ai = 0u;
        if (bit < 16u) {
            ai = data[at] >> (16u + bit);
            if (bit > 13u) { ai = ai | (data[at + 1u] << (16u - bit)); }
        } else { ai = data[at + 1u] >> (bit - 16u); }
        ai = ai & 7u;
        alpha = a0;
        if (ai == 1u) { alpha = a1; }
        if (ai >= 2u) {
            if (a0 > a1) { alpha = ((8u - ai) * a0 + (ai - 1u) * a1) / 7u; }
            else if (ai < 6u) { alpha = ((6u - ai) * a0 + (ai - 1u) * a1) / 5u; }
            else { alpha = select(255u, 0u, ai == 6u); }
        }
    }
    // PCSX2 replacement files already carry raw GS alpha (opaque 0x80 in this pack).
    return rgb.x | (rgb.y << 8u) | (rgb.z << 16u) | (alpha << 24u);
}
fn sample_hd(s: Setup, uin: f32, vin: f32) -> u32 {
    let h = s.hd;
    let sx = f32(data[h + 1u]) / f32(data[h + 5u]);
    let sy = f32(data[h + 2u]) / f32(data[h + 6u]);
    var u = (uin - f32(data[h + 3u])) * sx;
    var v = (vin - f32(data[h + 4u])) * sy;
    if (!has(s, F_BILINEAR) || (data[h + 7u] & 256u) != 0u) { return hd_tap(s, i32(floor(u)), i32(floor(v))); }
    u = u - 0.5; v = v - 0.5;
    let x = i32(floor(u)); let y = i32(floor(v));
    return blend4(hd_tap(s,x,y), hd_tap(s,x+1,y), hd_tap(s,x,y+1), hd_tap(s,x+1,y+1), u-f32(x), v-f32(y));
}
