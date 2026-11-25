struct Params {
    v: array<vec4<u32>, 16>,
}

@group(0) @binding(0) var<storage, read_write> vram: array<atomic<u32>>;
@group(0) @binding(1) var<storage, read> tables: array<u32>;
@group(0) @binding(2) var<uniform> params: Params;
@group(0) @binding(3) var<storage, read> data: array<u32>;
@group(0) @binding(4) var<storage, read_write> clut: array<u32>;
@group(0) @binding(5) var<storage, read_write> scratch: array<u32>;
@group(0) @binding(6) var<storage, read> cache: array<u32>;
@group(0) @binding(7) var<storage, read_write> decoded: array<u32>;

override SCALE: u32 = 1u;
override TILE: u32 = 16u;

override EXPLICIT_FMA: bool = false;
// Mipmap levels (docs/mipmap.md). The program that reads them takes about twice as long to translate on FXC (Direct3D 12 without DXC), so
// the host builds the draw program twice: HAS_MIP = false (plain, the one every draw without mipmap words uses, built at start) and
// HAS_MIP = true (built in the background, used by the batches that carry a mipmap table). With false every use below folds away.
override HAS_MIP: bool = false;

// Where a*b+c is fused into one rounding differs between shader compilers: FXC and the graphics drivers fuse their own way and
// Microsoft's DXC another, which moved a colour or a texel position by the last bit on a few pixels (docs/speed.md, section DXC).
// With EXPLICIT_FMA the sums below are written as fma() in the order the other compilers' pictures show (checked by the memory
// fingerprint of two saved frames), so DXC draws the same picture. Without it the plain expressions stay as they always were.
fn lerp1(a: f32, b: f32, t: f32) -> f32 {
    if (EXPLICIT_FMA) {
        return fma(b - a, t, a);
    }
    return a + (b - a) * t;
}

fn lerp4(a: vec4<f32>, b: vec4<f32>, t: f32) -> vec4<f32> {
    if (EXPLICIT_FMA) {
        return fma(b - a, vec4<f32>(t), a);
    }
    return a + (b - a) * t;
}

fn bary1(a: f32, b: f32, c: f32, w1: f32, w2: f32) -> f32 {
    if (EXPLICIT_FMA) {
        return fma(c - a, w2, fma(b - a, w1, a));
    }
    return a + (b - a) * w1 + (c - a) * w2;
}

fn bary4(a: vec4<f32>, b: vec4<f32>, c: vec4<f32>, w1: f32, w2: f32) -> vec4<f32> {
    if (EXPLICIT_FMA) {
        return fma(c - a, vec4<f32>(w2), fma(b - a, vec4<f32>(w1), a));
    }
    return a + (b - a) * w1 + (c - a) * w2;
}

fn weighted4(a: vec4<f32>, b: vec4<f32>, c: vec4<f32>, w0: f32, w1: f32, w2: f32) -> vec4<f32> {
    if (EXPLICIT_FMA) {
        return fma(c, vec4<f32>(w2), fma(a, vec4<f32>(w0), b * w1));
    }
    return a * w0 + b * w1 + c * w2;
}

fn weighted2(a: vec4<f32>, b: vec4<f32>, t: f32) -> vec4<f32> {
    if (EXPLICIT_FMA) {
        return fma(b, vec4<f32>(t), a * (1.0 - t));
    }
    return a * (1.0 - t) + b * t;
}

fn cross2(a: f32, b: f32, c: f32, d: f32) -> f32 {
    if (EXPLICIT_FMA) {
        return fma(a, b, -(c * d));
    }
    return a * b - c * d;
}

fn sum2(a: f32, b: f32, w1: f32, w2: f32) -> f32 {
    if (EXPLICIT_FMA) {
        return fma(b, w2, a * w1);
    }
    return a * w1 + b * w2;
}

const PSMCT32: u32 = 0x00u;
const PSMCT24: u32 = 0x01u;
const PSMCT16: u32 = 0x02u;
const PSMCT16S: u32 = 0x0Au;
const PSMT8: u32 = 0x13u;
const PSMT4: u32 = 0x14u;
const PSMT8H: u32 = 0x1Bu;
const PSMT4HL: u32 = 0x24u;
const PSMT4HH: u32 = 0x2Cu;
const PSMZ32: u32 = 0x30u;
const PSMZ24: u32 = 0x31u;
const PSMZ16: u32 = 0x32u;
const PSMZ16S: u32 = 0x3Au;

const T_OFF32: u32 = 0u;
const T_OFFZ32: u32 = 2048u;
const T_OFF16: u32 = 4096u;
const T_OFF16S: u32 = 8192u;
const T_OFFZ16: u32 = 12288u;
const T_OFFZ16S: u32 = 16384u;
const T_OFF8: u32 = 20480u;
const T_OFF4: u32 = 28672u;

const CLUT_ENTRIES: u32 = 512u;

fn prm(i: u32) -> u32 {
    return params.v[i / 4u][i % 4u];
}

struct Loc {
    word: u32,
    shift: u32,
    mask: u32,
}

fn page_addr(bp: u32, bw: u32, x: u32, y: u32, pw: u32, ph: u32) -> u32 {
    let per_row = max(1u, bw * 64u / pw);
    return bp * 256u + ((x / pw) + (y / ph) * per_row) * 8192u;
}

fn locate(psm: u32, bp: u32, bw: u32, x: u32, y: u32) -> Loc {
    var a = 0u;
    var shift = 0u;
    var mask = 0xFFFFFFFFu;
    switch psm {
        case 0x30u {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFFZ32 + (y & 31u) * 64u + (x & 63u)];
        }
        case 0x31u {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFFZ32 + (y & 31u) * 64u + (x & 63u)];
            mask = 0xFFFFFFu;
        }
        case 0x01u {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
            mask = 0xFFFFFFu;
        }
        case 0x02u {
            a = page_addr(bp, bw, x, y, 64u, 64u) + tables[T_OFF16 + (y & 63u) * 64u + (x & 63u)];
            shift = (a & 2u) * 8u;
            mask = 0xFFFFu;
        }
        case 0x0Au {
            a = page_addr(bp, bw, x, y, 64u, 64u) + tables[T_OFF16S + (y & 63u) * 64u + (x & 63u)];
            shift = (a & 2u) * 8u;
            mask = 0xFFFFu;
        }
        case 0x32u {
            a = page_addr(bp, bw, x, y, 64u, 64u) + tables[T_OFFZ16 + (y & 63u) * 64u + (x & 63u)];
            shift = (a & 2u) * 8u;
            mask = 0xFFFFu;
        }
        case 0x3Au {
            a = page_addr(bp, bw, x, y, 64u, 64u) + tables[T_OFFZ16S + (y & 63u) * 64u + (x & 63u)];
            shift = (a & 2u) * 8u;
            mask = 0xFFFFu;
        }
        case 0x13u {
            a = page_addr(bp, bw, x, y, 128u, 64u) + tables[T_OFF8 + (y & 63u) * 128u + (x & 127u)];
            shift = (a & 3u) * 8u;
            mask = 0xFFu;
        }
        case 0x14u {
            let n = tables[T_OFF4 + (y & 127u) * 128u + (x & 127u)];
            a = page_addr(bp, bw, x, y, 128u, 128u) + n / 2u;
            shift = (a & 3u) * 8u + (n & 1u) * 4u;
            mask = 0xFu;
        }
        case 0x1Bu {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
            shift = 24u;
            mask = 0xFFu;
        }
        case 0x24u {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
            shift = 24u;
            mask = 0xFu;
        }
        case 0x2Cu {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
            shift = 28u;
            mask = 0xFu;
        }
        default {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
        }
    }
    return Loc((a & 0x3FFFFFu) >> 2u, shift, mask);
}

struct Fmt {
    base: u32,
    per_row: u32,
    table: u32,
    bits: u32,
    mask: u32,
}

// The three formats of a setup (colour read by the texture, frame, depth) are worked out once per setup by the processor (fmt_words in gpu.cpp)
// and stored after the setup's 25 fields: worked out here they cost every tile pass the same long switch again.
fn fmt_at(at: u32) -> Fmt {
    return Fmt(data[at], data[at + 1u], data[at + 2u], data[at + 3u], data[at + 4u]);
}

fn addr(f: Fmt, x: u32, y: u32) -> Loc {
    let pws = f.bits & 15u;
    let phs = (f.bits >> 4u) & 15u;
    let amask = (f.bits >> 8u) & 3u;
    let nbit = (f.bits >> 10u) & 1u;
    let n = tables[f.table + ((y & ((1u << phs) - 1u)) << pws) + (x & ((1u << pws) - 1u))];
    let a = f.base + ((x >> pws) + (y >> phs) * f.per_row) * 8192u + (n >> nbit);
    return Loc((a & 0x3FFFFFu) >> 2u, (f.bits >> 11u) + (a & amask) * 8u + (n & nbit) * 4u, f.mask);
}

fn load_at(l: Loc, k: u32) -> u32 {
    return (atomicLoad(&vram[l.word * SCALE * SCALE + k]) >> l.shift) & l.mask;
}

fn read_sample(psm: u32, bp: u32, bw: u32, x: u32, y: u32, k: u32) -> u32 {
    let l = locate(psm, bp, bw, x, y);
    return (atomicLoad(&vram[l.word * SCALE * SCALE + k]) >> l.shift) & l.mask;
}

fn read_pixel(psm: u32, bp: u32, bw: u32, x: u32, y: u32) -> u32 {
    return read_sample(psm, bp, bw, x, y, 0u);
}

// Changes the bits of one pixel that is only part of a word (16-bit and 24-bit formats, 8- and 4-bit uploads) while the threads
// of its neighbours change theirs: `old` is what the pixel's bits are now (shifted down, as load_at gives them), `value` what they
// become. One atomic XOR flips exactly the bits that differ, whatever the neighbours do to their own bits in the meantime; the
// earlier atomic AND followed by an atomic OR cost two read-modify-write trips to memory (lane glow, docs/speed.md). Nothing is
// written when nothing changes.
fn store_diff(l: Loc, k: u32, old: u32, value: u32) {
    let flip = (old ^ value) & l.mask;
    if (flip != 0u) {
        atomicXor(&vram[l.word * SCALE * SCALE + k], flip << l.shift);
    }
}

fn store(l: Loc, k: u32, value: u32) {
    let w = l.word * SCALE * SCALE + k;
    if (l.mask == 0xFFFFFFFFu) {
        atomicStore(&vram[w], value);
        return;
    }
    store_diff(l, k, (atomicLoad(&vram[w]) >> l.shift) & l.mask, value);
}

fn write_sample(psm: u32, bp: u32, bw: u32, x: u32, y: u32, k: u32, value: u32) {
    store(locate(psm, bp, bw, x, y), k, value);
}

fn write_pixel(psm: u32, bp: u32, bw: u32, x: u32, y: u32, value: u32) {
    let l = locate(psm, bp, bw, x, y);
    for (var k = 0u; k < SCALE * SCALE; k = k + 1u) {
        store(l, k, value);
    }
}

fn bits_at(offset: u32, bit: u32, count: u32) -> u32 {
    let w = offset + bit / 32u;
    let s = bit % 32u;
    var v = data[w] >> s;
    if (s + count > 32u) {
        v = v | (data[w + 1u] << (32u - s));
    }
    if (count == 32u) {
        return v;
    }
    return v & ((1u << count) - 1u);
}

fn cache_bits_at(offset: u32, bit: u32, count: u32) -> u32 {
    let w = offset + bit / 32u;
    let s = bit % 32u;
    var v = cache[w] >> s;
    if (s + count > 32u) {
        v = v | (cache[w + 1u] << (32u - s));
    }
    if (count == 32u) {
        return v;
    }
    return v & ((1u << count) - 1u);
}


@compute @workgroup_size(64)
fn upload(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = gid.x + gid.y * 64u * 1024u;
    if (i >= prm(2u)) {
        return;
    }
    let records = prm(0u);
    var lo = 0u;
    var hi = prm(1u);
    while (hi - lo > 1u) {
        let mid = (lo + hi) / 2u;
        if (data[records + mid * 12u + 11u] <= i) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    let r = records + lo * 12u;
    let k = i - data[r + 11u];
    let rrw = data[r + 5u];
    let p = data[r + 6u] + k;
    let x = (data[r + 3u] + p % rrw) & 0x7FFu;
    let y = (data[r + 4u] + p / rrw) & 0x7FFu;
    let bpp = data[r + 10u] & 0xFFu;
    var v = 0u;
    if ((data[r + 10u] & 0x80000000u) != 0u) {
        v = cache_bits_at(data[r + 8u], data[r + 9u] + k * bpp, bpp);
    } else {
        v = bits_at(data[r + 8u], data[r + 9u] + k * bpp, bpp);
    }
    let psm = data[r + 2u];
    // A depth buffer that is put back as it was read (Digital Devil Saga reads its depth and writes it back in every frame)
    // keeps its finer samples: a read gives the first sample of each pixel, and a write of that same value would otherwise
    // replace the finer depth of a scaled picture with one value per pixel, and the shapes drawn against it afterwards (lights
    // a hair in front of a slanted ceiling) would fail in stripes. A changed value is written to every sample as before.
    if (SCALE > 1u && (psm == 0x30u || psm == 0x31u || psm == 0x32u || psm == 0x3Au)) {
        let l = locate(psm, data[r], data[r + 1u], x, y);
        if (((atomicLoad(&vram[l.word * SCALE * SCALE]) >> l.shift) & l.mask) == (v & l.mask)) {
            return;
        }
    }
    write_pixel(psm, data[r], data[r + 1u], x, y, v);
}

@compute @workgroup_size(64)
fn copy_read(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = gid.x + gid.y * 64u * 1024u;
    let w = prm(5u);
    let n = SCALE * SCALE;
    if (i >= w * prm(6u) * n) {
        return;
    }
    let pixel = i / n;
    let x = (prm(3u) + pixel % w) & 0x7FFu;
    let y = (prm(4u) + pixel / w) & 0x7FFu;
    // TRXREG allows up to 4095 x 4095 pixels, more than the copy area of `scratch` holds: such a copy keeps what fits (an explicit
    // bound, so the draw program needs no run-time checks from wgpu, gpu.cpp PS2_GPU_TRUSTED)
    if (i >= arrayLength(&scratch)) {
        return;
    }
    scratch[i] = read_sample(prm(2u), prm(0u), prm(1u), x, y, i % n);
}

@compute @workgroup_size(64)
fn copy_write(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = gid.x + gid.y * 64u * 1024u;
    let w = prm(5u);
    let h = prm(6u);
    let n = SCALE * SCALE;
    if (i >= w * h * n) {
        return;
    }
    let dir = prm(7u);
    let k = i % n;
    let x = (i / n) % w;
    let y = (i / n) / w;
    var sx = x;
    var sy = y;
    if ((dir & 1u) != 0u) {
        sx = w - 1u - x;
    }
    if ((dir & 2u) != 0u) {
        sy = h - 1u - y;
    }
    let src_at = (sy * w + sx) * n + k;
    if (src_at >= arrayLength(&scratch)) {
        return;
    }
    write_sample(prm(2u), prm(0u), prm(1u), (prm(3u) + x) & 0x7FFu, (prm(4u) + y) & 0x7FFu, k, scratch[src_at]);
}

// The colour palette load `k` of record `r` reads from graphics memory.
fn clut_read(r: u32, k: u32) -> u32 {
    let cbp = data[r + 2u];
    let cpsm = data[r + 3u];
    if (data[r + 4u] != 0u) {
        return read_pixel(cpsm, cbp, data[r + 7u], data[r + 8u] * 16u + k, data[r + 9u]);
    }
    var x = k & 7u;
    var y = k >> 3u;
    if (data[r + 6u] != 0u) {
        let j = (k & ~0x18u) | ((k & 0x08u) << 1u) | ((k & 0x10u) >> 1u);
        x = j & 15u;
        y = j >> 4u;
    }
    return read_pixel(cpsm, cbp, 1u, x, y);
}

// Which of its own entries a palette load with the slot entries `d` writes into slot entry j: 0 .. d >> 16 - 1, else d >> 16 or more. `d` is
// record word 10 (gpu.cpp, load_clut): the first slot entry it writes in the low half (CSA * 16 with CSM2, CSA's 16 of the low 256 with CSM1,
// 0 for 8-bit indices with CSM1) and how many it writes in the high half (16 for 4-bit indices, 256 for 8-bit); the entries wrap at 512.
fn clut_entry(d: u32, j: u32) -> u32 {
    return (j - (d & 0xFFFFu)) & 511u;
}

const CLUT_CHUNK: u32 = 16u;
const CLUT_NONE: u32 = 0xFFFFFFFFu;

// The palette loads of one command, records prm(0) on, prm(1) of them. Load n fills slot data[r + 1] with the slot before it (data[r]) and
// then its own 16 or 256 entries; the loads of a command use consecutive slots, each the one before's destination (gpu.cpp, load_clut), and
// no slot twice. One after another in one workgroup with a barrier between them, a command of a few hundred loads kept one part of the chip
// busy for most of a millisecond. Now every thread keeps two of the 512 entries in hand and writes them into each load's slot itself, so no
// load waits for the slot before it to land in memory, and the loads are cut into chunks of CLUT_CHUNK, one chunk per workgroup: a chunk's
// entries start from what the last earlier load that writes each entry read (looked for four loads at a time), else from the slot before the
// first load, which is what they held one by one. Graphics memory does not change during the command, so every read gives what it gave then.
@compute @workgroup_size(256)
fn load_clut(@builtin(local_invocation_index) k: u32, @builtin(workgroup_id) wid: vec3<u32>, @builtin(num_workgroups) groups: vec3<u32>) {
    let first = prm(0u);
    let count = prm(1u);
    let before = data[first] * CLUT_ENTRIES;
    let j0 = k;
    let j1 = k + 256u;
    for (var c = wid.x * CLUT_CHUNK; c < count; c = c + groups.x * CLUT_CHUNK) {
        var m0 = CLUT_NONE;
        var m1 = CLUT_NONE;
        var e0 = 0u;
        var e1 = 0u;
        var m = c;
        while (m > 0u && (m0 == CLUT_NONE || m1 == CLUT_NONE)) {
            var d = vec4<u32>(0u);  // 0: writes no entry
            d.x = data[first + (m - 1u) * 12u + 10u];
            if (m > 1u) {
                d.y = data[first + (m - 2u) * 12u + 10u];
            }
            if (m > 2u) {
                d.z = data[first + (m - 3u) * 12u + 10u];
            }
            if (m > 3u) {
                d.w = data[first + (m - 4u) * 12u + 10u];
            }
            for (var i = 0u; i < 4u; i = i + 1u) {
                let di = d[i];
                let a = clut_entry(di, j0);
                let b = clut_entry(di, j1);
                if (m0 == CLUT_NONE && a < (di >> 16u)) {
                    m0 = m - 1u - i;
                    e0 = a;
                }
                if (m1 == CLUT_NONE && b < (di >> 16u)) {
                    m1 = m - 1u - i;
                    e1 = b;
                }
            }
            m = m - min(m, 4u);
        }
        var v0 = 0u;
        var v1 = 0u;
        if (m0 != CLUT_NONE) {
            v0 = clut_read(first + m0 * 12u, e0);
        } else {
            v0 = clut[before + j0];
        }
        if (m1 != CLUT_NONE) {
            v1 = clut_read(first + m1 * 12u, e1);
        } else {
            v1 = clut[before + j1];
        }
        let end = min(c + CLUT_CHUNK, count);
        for (var n = c; n < end; n = n + 1u) {
            let r = first + n * 12u;
            let d = data[r + 10u];
            let a = clut_entry(d, j0);
            let b = clut_entry(d, j1);
            if (a < (d >> 16u)) {
                v0 = clut_read(r, a);
            }
            if (b < (d >> 16u)) {
                v1 = clut_read(r, b);
            }
            let dst = data[r + 1u] * CLUT_ENTRIES;
            clut[dst + j0] = v0;
            clut[dst + j1] = v1;
        }
    }
}

@compute @workgroup_size(8, 8)
fn display(@builtin(global_invocation_id) gid: vec3<u32>) {
    let w = prm(5u) * SCALE;
    let h = prm(6u) * SCALE;
    if (gid.x >= w || gid.y >= h) {
        return;
    }
    let psm = prm(2u);
    var sy = gid.y;
    if (prm(7u) != 0u) {
        sy = gid.y / 2u;
    }
    var c = read_sample(psm, prm(0u), prm(1u), prm(3u) + gid.x / SCALE, prm(4u) + sy / SCALE, (sy % SCALE) * SCALE + gid.x % SCALE);
    if (psm == PSMCT16 || psm == PSMCT16S) {
        c = ((c & 0x1Fu) << 3u) | ((c & 0x3E0u) << 6u) | ((c & 0x7C00u) << 9u);
    }
    c = c | 0xFF000000u;
    // The second read circuit (prm 9..18): its rectangle goes over the picture of the main one (PMODE ALP is 0xFF, all of it shows).
    if (prm(9u) != 0u) {
        let lx = i32(gid.x) - bitcast<i32>(prm(15u)) * i32(SCALE);
        let ly = i32(gid.y) - bitcast<i32>(prm(16u)) * i32(SCALE);
        if (lx >= 0 && ly >= 0 && u32(lx) < prm(17u) * SCALE && u32(ly) < prm(18u) * SCALE) {
            var oy = u32(ly);
            if (prm(7u) != 0u) {
                oy = oy / 2u;
            }
            let opsm = prm(12u);
            var o = read_sample(opsm, prm(10u), prm(11u), prm(13u) + u32(lx) / SCALE, prm(14u) + oy / SCALE, (oy % SCALE) * SCALE + u32(lx) % SCALE);
            if (opsm == PSMCT16 || opsm == PSMCT16S) {
                o = ((o & 0x1Fu) << 3u) | ((o & 0x3E0u) << 6u) | ((o & 0x7C00u) << 9u);
            }
            c = o | 0xFF000000u;
        }
    }
    // DISPLAY allows pictures up to 2048 x 2048, more than a field's area of `scratch` holds: never write past its end
    let at = prm(8u) + gid.y * w + gid.x;
    if (at < arrayLength(&scratch)) {
        scratch[at] = c;
    }
}

struct Setup {
    flags: u32,
    fbp: u32,
    fbw: u32,
    fpsm: u32,
    fbmsk: u32,
    zbp: u32,
    zpsm: u32,
    modes: u32,
    aref: u32,
    fix: u32,
    scax0: i32,
    scax1: i32,
    scay0: i32,
    scay1: i32,
    tbp: u32,
    tbw: u32,
    tpsm: u32,
    tw: u32,
    th: u32,
    cpsm: u32,
    csa: u32,
    minu: u32,
    maxu: u32,
    minv: u32,
    maxv: u32,
    ta0: u32,
    ta1: u32,
    fogcol: u32,
    clut: u32,
    zmax: u32,
    dec: u32,
    hd: u32, // separate arena metadata, never the native decoded slot
    tf: Fmt,
    ff: Fmt,
    zf: Fmt,
    // Mipmapping (make_mip in gpu.cpp, docs/mipmap.md): 0 when the texture is sampled as before, else TEX1's fields; `mip_at` is where the
    // setup's table entry starts (word 0 is `mip`, words 1 to 6 the base pointer and buffer width of levels 1 to 6).
    mip: u32,
    mip_at: u32,
}

const F_IIP: u32 = 1u;
const F_TME: u32 = 2u;
const F_FGE: u32 = 4u;
const F_ABE: u32 = 8u;
const F_FST: u32 = 16u;
const F_ZMSK: u32 = 32u;
const F_ATE: u32 = 64u;
const F_DATE: u32 = 128u;
const F_DATM: u32 = 256u;
const F_ZTE: u32 = 512u;
const F_PABE: u32 = 1024u;
const F_COLCLAMP: u32 = 2048u;
const F_FBA: u32 = 4096u;
const F_TCC: u32 = 8192u;
const F_BILINEAR: u32 = 16384u;
const F_AEM: u32 = 32768u;

fn load_setup(at: u32) -> Setup {
    var s: Setup;
    s.flags = data[at];
    s.fbp = data[at + 1u];
    s.fbw = data[at + 2u];
    s.fpsm = data[at + 3u];
    s.fbmsk = data[at + 4u];
    s.zbp = data[at + 5u];
    s.zpsm = data[at + 6u];
    s.modes = data[at + 7u];
    s.aref = data[at + 8u];
    s.fix = data[at + 9u];
    s.scax0 = i32(data[at + 10u] & 0xFFFFu);
    s.scax1 = i32(data[at + 10u] >> 16u);
    s.scay0 = i32(data[at + 11u] & 0xFFFFu);
    s.scay1 = i32(data[at + 11u] >> 16u);
    s.tbp = data[at + 12u];
    s.tbw = data[at + 13u];
    s.tpsm = data[at + 14u];
    s.tw = data[at + 15u] & 0xFFu;
    s.th = data[at + 15u] >> 8u;
    s.cpsm = data[at + 16u];
    s.csa = data[at + 17u];
    s.minu = data[at + 18u] & 0xFFFFu;
    s.maxu = data[at + 18u] >> 16u;
    s.minv = data[at + 19u] & 0xFFFFu;
    s.maxv = data[at + 19u] >> 16u;
    s.ta0 = data[at + 20u] & 0xFFu;
    s.ta1 = (data[at + 20u] >> 8u) & 0xFFu;
    s.fogcol = data[at + 21u];
    s.clut = data[at + 22u];
    s.zmax = data[at + 23u];
    s.dec = data[at + 24u];
    s.hd = 0xFFFFFFFFu;
    s.tf = fmt_at(at + 25u);
    s.ff = fmt_at(at + 30u);
    s.zf = fmt_at(at + 35u);
    s.mip = 0u;
    s.mip_at = 0u;
    return s;
}

fn has(s: Setup, f: u32) -> bool {
    return (s.flags & f) != 0u;
}

fn mode(s: Setup, shift: u32, bits: u32) -> u32 {
    return (s.modes >> shift) & ((1u << bits) - 1u);
}

fn clamp255(v: i32) -> i32 {
    return clamp(v, 0, 255);
}

fn expand16(c: u32, s: Setup) -> u32 {
    let r = (c & 0x1Fu) << 3u;
    let g = ((c >> 5u) & 0x1Fu) << 3u;
    let b = ((c >> 10u) & 0x1Fu) << 3u;
    var a = s.ta0;
    if ((c & 0x8000u) != 0u) {
        a = s.ta1;
    } else if (has(s, F_AEM) && (c & 0x7FFFu) == 0u) {
        a = 0u;
    }
    return r | (g << 8u) | (b << 16u) | (a << 24u);
}

fn wrap_coord(v: i32, size: i32, m: u32, mn: u32, mx: u32) -> i32 {
    switch m {
        case 0u {
            return v & (size - 1);
        }
        case 1u {
            return clamp(v, 0, size - 1);
        }
        case 2u {
            return clamp(v, i32(mn), i32(mx));
        }
        default {
            return i32((u32(v) & mn) | mx);
        }
    }
}

fn texel_x(s: Setup, xi: i32) -> u32 {
    return u32(wrap_coord(xi, 1 << s.tw, mode(s, 24u, 2u), s.minu, s.maxu));
}

fn texel_y(s: Setup, yi: i32) -> u32 {
    return u32(wrap_coord(yi, 1 << s.th, mode(s, 26u, 2u), s.minv, s.maxv));
}

var<private> snapshot_lo: u32 = 0u;
var<private> snapshot_hi: u32 = 0u;
// A sprite that copies a rendered picture (a colour or depth format) at almost 1:1 but not exactly, with a slight zoom or a
// fractional offset, reads it on the inner-resolution grid (rt_copy, set per pixel in shade_at): texel X / SCALE and sub-sample
// X % SCALE on each axis. Read on the console's grid with the output pixel's own sub-sample, such a copy lands up to one console
// pixel off at SCALE > 1, and the picture blended over the frame draws a blocky fringe around everything with contrast. Digital
// Devil Saga blends the last frame, 0.2 % larger and half a pixel off, over each new one (an afterimage glow); exact 1:1 copies
// are unchanged.
var<private> rt_copy: bool = false;

fn load_texel(l: Loc, k: u32) -> u32 {
    if (l.word >= snapshot_lo && l.word < snapshot_hi) {
        return (scratch[(l.word - snapshot_lo) * SCALE * SCALE + k] >> l.shift) & l.mask;
    }
    return load_at(l, k);
}

fn fetch_sub(s: Setup, xs: i32, ys: i32) -> u32 {
    let n = i32(SCALE);
    let tx = select(xs / n, (xs - n + 1) / n, xs < 0);
    let ty = select(ys / n, (ys - n + 1) / n, ys < 0);
    return fetch(s, tx, ty, u32(ys - ty * n) * SCALE + u32(xs - tx * n));
}

fn unpack4(c: u32) -> vec4<f32> {
    return vec4<f32>(vec4<u32>(c & 0xFFu, (c >> 8u) & 0xFFu, (c >> 16u) & 0xFFu, c >> 24u));
}

// A bilinear read on the inner-resolution grid (u, v in inner texels, the half-texel shift already taken off).
fn bilinear_sub(s: Setup, u: f32, v: f32) -> vec4<f32> {
    let x0 = i32(floor(u));
    let y0 = i32(floor(v));
    let fx = u - f32(x0);
    let fy = v - f32(y0);
    let top = lerp4(unpack4(fetch_sub(s, x0, y0)), unpack4(fetch_sub(s, x0 + 1, y0)), fx);
    let bottom = lerp4(unpack4(fetch_sub(s, x0, y0 + 1)), unpack4(fetch_sub(s, x0 + 1, y0 + 1)), fx);
    return lerp4(top, bottom, fy);
}

// The console's bilinear filter spreads over one console texel each way (a tent of half-width 1); on the inner grid that tent is
// exactly the sum of inner-grid bilinear reads at offsets m = -(SCALE-1)..SCALE-1 inner texels, weighted (SCALE - |m|) per axis
// (the tent is linear between multiples of 1/SCALE). So the copy keeps the inner resolution and the blur the game asked for: a
// narrower blur showed the previous frame's fine stripes crisp next to the current ones (flickering lines on striped lights).
fn sample_scaled(s: Setup, uin: f32, vin: f32) -> u32 {
    let nf = f32(SCALE);
    if (!has(s, F_BILINEAR)) {
        return fetch_sub(s, i32(floor(uin * nf)), i32(floor(vin * nf)));
    }
    let u = uin * nf - 0.5;
    let v = vin * nf - 0.5;
    let n = i32(SCALE);
    var acc = vec4<f32>(0.0);
    for (var my = 1 - n; my < n; my = my + 1) {
        for (var mx = 1 - n; mx < n; mx = mx + 1) {
            let w = f32((n - abs(mx)) * (n - abs(my)));
            acc = acc + w * bilinear_sub(s, u + f32(mx), v + f32(my));
        }
    }
    let o = vec4<u32>(clamp(acc / f32(n * n * n * n) + vec4<f32>(0.5), vec4<f32>(0.0), vec4<f32>(255.0)));
    return o.x | (o.y << 8u) | (o.z << 16u) | (o.w << 24u);
}

fn fetch(s: Setup, xi: i32, yi: i32, k: u32) -> u32 {
    return fetch_at(s, texel_x(s, xi), texel_y(s, yi), k);
}

fn fetch_at(s: Setup, x: u32, y: u32, k: u32) -> u32 {
    if (s.dec != 0xFFFFFFFFu) {
        // plan_decodes (gpu.cpp) gives a decoded texture only to a setup whose clamp or repeat region lies inside it, so x and y stay inside the
        // texture; the bound keeps the index inside the buffer in any case (in place of wgpu's run-time check, PS2_GPU_TRUSTED)
        return decoded[min(s.dec + (y << s.tw) + x, arrayLength(&decoded) - 1u)];
    }
    return convert(s, load_texel(addr(s.tf, x, y), k));
}

fn convert(s: Setup, raw: u32) -> u32 {
    switch s.tpsm {
        case 0x00u, 0x30u {
            return raw;
        }
        case 0x01u, 0x31u {
            var a = s.ta0;
            if (has(s, F_AEM) && (raw & 0xFFFFFFu) == 0u) {
                a = 0u;
            }
            return (raw & 0xFFFFFFu) | (a << 24u);
        }
        case 0x02u, 0x0Au, 0x32u, 0x3Au {
            return expand16(raw, s);
        }
        case 0x13u, 0x1Bu {
            let e = clut[s.clut * CLUT_ENTRIES + (raw & 255u)];
            if (s.cpsm == PSMCT32 || s.cpsm == PSMCT24) {
                return e;
            }
            return expand16(e, s);
        }
        case 0x14u, 0x24u, 0x2Cu {
            let e = clut[s.clut * CLUT_ENTRIES + (((s.csa & 15u) * 16u + (raw & 15u)) & 511u)];
            if (s.cpsm == PSMCT32 || s.cpsm == PSMCT24) {
                return e;
            }
            return expand16(e, s);
        }
        default {
            return raw;
        }
    }
}

fn spread_x(x: u32) -> u32 {
    return (x & 1u) | ((x & 6u) << 1u) | ((x & 8u) << 3u) | ((x & 16u) << 4u) | ((x & 32u) << 5u);
}

fn spread_y(y: u32) -> u32 {
    return ((y & 1u) << 1u) | ((y & 6u) << 3u) | ((y & 8u) << 4u) | ((y & 16u) << 5u);
}

fn tap32(s: Setup, page: u32, n: u32, k: u32) -> u32 {
    let word = ((page + (n << 2u)) & 0x3FFFFFu) >> 2u;
    var raw = 0u;
    if (word >= snapshot_lo && word < snapshot_hi) {
        raw = scratch[(word - snapshot_lo) * SCALE * SCALE + k];
    } else {
        raw = atomicLoad(&vram[word * SCALE * SCALE + k]);
    }
    return convert(s, raw & s.tf.mask);
}

// The 2D art of a game (text, icons, menus) is mostly sprites that map one texel to one pixel at the PS2's resolution. Upscaled,
// bilinear filtering spreads every texel edge over SCALE pixels and the text looks soft. With SHARP set (PS2_SHARP_2D), such a
// sprite narrows the blend between two texels to the middle of the step: 1 to two upscaled pixels, 2 to one. Inside a texel the
// colour is the texel's own and the edges stay smooth. A sprite that copies an upscaled picture one to one gets closer to the
// picture's own samples too (plain bilinear blends each with the same sample of the neighbouring pixel).
override SHARP: u32 = 0u;
var<private> sharp_sprite: bool = false;
var<private> upscaled_source: bool = false;

fn sharpen(f: f32) -> f32 {
    return clamp((f - 0.5) * f32(SCALE) * 0.5 * f32(SHARP) + 0.5, 0.0, 1.0);
}

// One sample of an upscaled texture by its position in samples (SCALE per texel each way): the texel, then the sample in it.
fn tap_upscaled(s: Setup, hx: i32, hy: i32) -> u32 {
    let n = i32(SCALE);
    let tx = select(hx / n, (hx - n + 1) / n, hx < 0);
    let ty = select(hy / n, (hy - n + 1) / n, hy < 0);
    return fetch(s, tx, ty, u32(hy - ty * n) * SCALE + u32(hx - tx * n));
}

// Bilinear filtering of a texture the GS drew at the upscaled size (upscaled_source): between its own samples. Filtering between whole
// texels, each read at the sample the target pixel has, put the native pixel grid into copies that are not one to one (Urban
// Reign's knockout trail, a slightly zoomed copy of the last picture laid over the next, showed a mesh of dots and lines).
fn sample_upscaled(s: Setup, uin: f32, vin: f32) -> u32 {
    let u = uin * f32(SCALE) - 0.5;
    let v = vin * f32(SCALE) - 0.5;
    let x0 = i32(floor(u));
    let y0 = i32(floor(v));
    return blend4(tap_upscaled(s, x0, y0), tap_upscaled(s, x0 + 1, y0), tap_upscaled(s, x0, y0 + 1), tap_upscaled(s, x0 + 1, y0 + 1), u - f32(x0), v - f32(y0));
}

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

// Opt-in source-owned CT32/FST sprites only. Host range admission proves each
// i32 product and sum fits; floor division preserves negative exact ties.
override HAS_EXACT_RT: bool = false;
var<private> exact_rt_nearest: bool = false;
var<private> exact_rt_coord: vec2<i32>;
fn native_rt_axis(base: u32, pixel: u32, sub: u32, den: u32, x: i32, k: i32) -> i32 {
    let n=bitcast<i32>(base)+bitcast<i32>(pixel)*x+bitcast<i32>(sub)*k;
    let d=i32(den);
    return n/d-select(0,1,n%d<0);
}
fn title_tap(s: Setup, x: i32, y: i32) -> u32 {
    // The owned material is tightly packed at its decoded size, which need
    // not be the 640x448 output (e.g. a 320x224 movie). CT24 still uses TEXA.
    let width = data[s.hd + 1u];
    let height = data[s.hd + 2u];
    let at = data[s.hd] + u32(clamp(y, 0, i32(height) - 1)) * width + u32(clamp(x, 0, i32(width) - 1));
    return convert(s, data[at]);
}
fn title_sample(s: Setup, u: f32, v: f32) -> u32 {
    // The neutral transfer replacement's UVs are integer source coordinates
    // on this canonical lattice. A divide/multiply in sprite interpolation
    // can land just below that integer; this path must match the original copy.
    if (mode(s, 20u, 2u) == 1u && !has(s, F_ABE)) { return title_tap(s, i32(round(u)), i32(round(v))); }
    if (!has(s, F_BILINEAR)) { return title_tap(s, i32(floor(u)), i32(floor(v))); }
    let uv = vec2<f32>(u, v) - vec2<f32>(0.5);
    let p = vec2<i32>(floor(uv));
    let f = uv - vec2<f32>(p);
    return blend4(title_tap(s,p.x,p.y), title_tap(s,p.x+1,p.y), title_tap(s,p.x,p.y+1), title_tap(s,p.x+1,p.y+1), f.x, f.y);
}
fn sample(s: Setup, uin: f32, vin: f32, k: u32) -> u32 {
    if(HAS_EXACT_RT && exact_rt_nearest) { return tap_upscaled(s,exact_rt_coord.x,exact_rt_coord.y); }

    if (HAS_HD && s.hd != 0xFFFFFFFFu) {
        if (data[s.hd + 7u] == 0x204u) { return title_sample(s, uin, vin); }
        return sample_hd(s, uin, vin);
    }
    if (rt_copy) {
        return sample_scaled(s, uin, vin);
    }
    if (!has(s, F_BILINEAR)) {
        return fetch(s, i32(floor(uin)), i32(floor(vin)), k);
    }
    if (SCALE > 1u && upscaled_source) {
        return sample_upscaled(s, uin, vin);
    }
    let u = uin - 0.5;
    let v = vin - 0.5;
    let x0 = i32(floor(u));
    let y0 = i32(floor(v));
    var fx = u - f32(x0);
    var fy = v - f32(y0);
    if (sharp_sprite) {
        fx = sharpen(fx);
        fy = sharpen(fy);
    }
    let xa = texel_x(s, x0);
    let xb = texel_x(s, x0 + 1);
    let ya = texel_y(s, y0);
    let yb = texel_y(s, y0 + 1);
    if (s.dec == 0xFFFFFFFFu && s.tpsm <= 1u) {
        // 32-bit colour: the page position and the position inside the page are separate sums of the x and the y part
        let pxa = (xa >> 6u) * 8192u + s.tf.base;
        let pxb = (xb >> 6u) * 8192u + s.tf.base;
        let pya = (ya >> 5u) * s.tf.per_row * 8192u;
        let pyb = (yb >> 5u) * s.tf.per_row * 8192u;
        let nxa = spread_x(xa);
        let nxb = spread_x(xb);
        let nya = spread_y(ya);
        let nyb = spread_y(yb);
        return blend4(tap32(s, pxa + pya, nxa | nya, k), tap32(s, pxb + pya, nxb | nya, k), tap32(s, pxa + pyb, nxa | nyb, k), tap32(s, pxb + pyb, nxb | nyb, k), fx, fy);
    }
    return blend4(fetch_at(s, xa, ya, k), fetch_at(s, xb, ya, k), fetch_at(s, xa, yb, k), fetch_at(s, xb, yb, k), fx, fy);
}

// Mip level n of the texture as a setup of its own (raster.cpp, level_setup): its base pointer and buffer width from the table, its size
// (TW and TH shifted by the level, at least one texel), the region of the clamp modes 2 and 3 shifted the same way, never the decoded copy.
fn level_setup(s: Setup, n: u32) -> Setup {
    var l = s;
    let w = data[s.mip_at + n];
    let bp = w & 0x3FFFu;
    let bw = (w >> 14u) & 0x3Fu;
    l.tbp = bp;
    l.tbw = bw;
    l.tf.base = bp * 256u;
    l.tf.per_row = max(1u, (bw * 64u) >> (s.tf.bits & 15u));
    l.tw = select(0u, s.tw - n, s.tw > n);
    l.th = select(0u, s.th - n, s.th > n);
    l.minu = s.minu >> n;
    l.maxu = s.maxu >> n;
    l.minv = s.minv >> n;
    l.maxv = s.maxv >> n;
    l.dec = 0xFFFFFFFFu;
    return l;
}

fn blend_levels(a: u32, b: u32, f: f32) -> u32 {
    let x = vec4<f32>(vec4<u32>(a & 0xFFu, (a >> 8u) & 0xFFu, (a >> 16u) & 0xFFu, a >> 24u));
    let y = vec4<f32>(vec4<u32>(b & 0xFFu, (b >> 8u) & 0xFFu, (b >> 16u) & 0xFFu, b >> 24u));
    let o = vec4<u32>(clamp(x + (y - x) * f + vec4<f32>(0.5), vec4<f32>(0.0), vec4<f32>(255.0)));
    return o.x | (o.y << 8u) | (o.z << 16u) | (o.w << 24u);
}

// Whether a setup's pixels can read a mip level above 0 (as mip_top_of in gpu.cpp): MXL > 0, a *_MIPMAP_* reduction filter, and with LCM = 1 a
// K above 0. A setup whose mipmap words only give reduction a filter of its own (MMIN 0 or 1, or MXL 0) reads level 0 like any other, and
// sprites keep the console-centre sampling of `point` (shade_at): Digital Devil Saga squeezes a 384-line picture into 160 lines with LCM = 1,
// K = 0, MMAG bilinear, MMIN nearest (so always MMAG, level 0), and without that sampling the finer rows of the last line blended in texture
// row 384, memory past the picture (a line along the bottom of its movies at 2x and 3x).
fn mip_levels(s: Setup) -> bool {
    if (!HAS_MIP || s.mip == 0u) {
        return false;
    }
    let mxl = (s.mip >> 1u) & 7u;
    let mmin = (s.mip >> 5u) & 7u;
    if (mxl == 0u || mmin < 2u) {
        return false;
    }
    if ((s.mip & 1u) != 0u) {
        return bitcast<i32>(((s.mip >> 16u) & 0xFFFu) << 20u) > 0;
    }
    return true;
}

struct Pick {
    level: u32,
    frac: f32,
    linear: u32,
}

// The GS's level of detail (GS User's Manual, TEX1; raster.cpp, pick_level): LOD = K with LCM = 1, else (log2(1/|Q|) << L) + K, K a signed
// 7.4 number. LOD <= 0 magnifies (MMAG, level 0); LOD > 0 reduces (MMIN): *_MIPMAP_NEAREST take the level nearest to LOD, *_MIPMAP_LINEAR
// blend the two levels around it by its fraction, never past MXL; NEAREST_* / LINEAR_* is the filter inside a level. Only the choice: the
// sampling stays in one place in plot(), because every copy of sample() makes the program longer to translate (FXC took minutes with six).
fn mip_pick(s: Setup, q: f32) -> Pick {
    let lk = f32(bitcast<i32>(((s.mip >> 16u) & 0xFFFu) << 20u) >> 20u) / 16.0;
    var lod = lk;
    if ((s.mip & 1u) == 0u) {
        lod = log2(1.0 / abs(q)) * f32(1u << ((s.mip >> 8u) & 3u)) + lk;
    }
    let mxl = (s.mip >> 1u) & 7u;
    let mmin = (s.mip >> 5u) & 7u;
    if (!(lod > 0.0)) {
        return Pick(0u, 0.0, (s.mip >> 4u) & 1u);
    }
    if (mmin < 2u) {
        return Pick(0u, 0.0, mmin & 1u);
    }
    let linear = select(0u, 1u, mmin >= 4u);
    if (mxl == 0u) {
        return Pick(0u, 0.0, linear);
    }
    if ((mmin & 1u) == 0u) {
        return Pick(u32(min(floor(lod + 0.5), f32(mxl))), 0.0, linear);
    }
    let whole = floor(lod);
    if (whole >= f32(mxl)) {
        return Pick(mxl, 0.0, linear);
    }
    return Pick(u32(whole), lod - whole, linear);
}

fn blend4(c00: u32, c10: u32, c01: u32, c11: u32, fx: f32, fy: f32) -> u32 {
    let a = vec4<f32>(vec4<u32>(c00 & 0xFFu, (c00 >> 8u) & 0xFFu, (c00 >> 16u) & 0xFFu, c00 >> 24u));
    let b = vec4<f32>(vec4<u32>(c10 & 0xFFu, (c10 >> 8u) & 0xFFu, (c10 >> 16u) & 0xFFu, c10 >> 24u));
    let c = vec4<f32>(vec4<u32>(c01 & 0xFFu, (c01 >> 8u) & 0xFFu, (c01 >> 16u) & 0xFFu, c01 >> 24u));
    let d = vec4<f32>(vec4<u32>(c11 & 0xFFu, (c11 >> 8u) & 0xFFu, (c11 >> 16u) & 0xFFu, c11 >> 24u));
    let top = lerp4(a, b, fx);
    let bottom = lerp4(c, d, fx);
    let o = vec4<u32>(clamp(lerp4(top, bottom, fy) + vec4<f32>(0.5), vec4<f32>(0.0), vec4<f32>(255.0)));
    return o.x | (o.y << 8u) | (o.z << 16u) | (o.w << 24u);
}

// A native invocation owns one dense sample through its entire ordered tile
// list. Each primitive sees the preceding primitive's packed color and depth.
var<private> native_frame: u32;
var<private> native_depth: u32;
var<private> native_has_depth: bool;

fn read_frame(s: Setup, l: Loc, k: u32, native: bool) -> u32 {
    var raw = native_frame;
    if (!native) {
        raw = load_at(l, k);
    }
    switch s.fpsm {
        case 0x01u {
            return (raw & 0xFFFFFFu) | 0x80000000u;
        }
        case 0x02u, 0x0Au {
            var a = 0u;
            if ((raw & 0x8000u) != 0u) {
                a = 0x80000000u;
            }
            return ((raw & 0x1Fu) << 3u) | (((raw >> 5u) & 0x1Fu) << 11u) | (((raw >> 10u) & 0x1Fu) << 19u) | a;
        }
        default {
            return raw;
        }
    }
}

fn pack16(v: u32) -> u32 {
    var a = 0u;
    if ((v & 0x80000000u) != 0u) {
        a = 0x8000u;
    }
    return ((v >> 3u) & 0x1Fu) | (((v >> 11u) & 0x1Fu) << 5u) | (((v >> 19u) & 0x1Fu) << 10u) | a;
}

fn merge_frame16(old: u32, c: u32, mask: u32) -> u32 {
    let m16 = pack16(mask);
    return (pack16(c) & ~m16) | (old & m16);
}

fn write_frame(s: Setup, l: Loc, k: u32, c: u32, mask: u32, native: bool) {
    if (native) {
        if (s.fpsm == PSMCT16 || s.fpsm == PSMCT16S) {
            native_frame = merge_frame16(native_frame, c, mask);
        } else {
            let m = mask | select(0u, 0xFF000000u, s.fpsm == PSMCT24);
            native_frame = (c & ~m) | (native_frame & m);
        }
        return;
    }
    switch s.fpsm {
        case 0x02u, 0x0Au {
            let old = load_at(l, k);
            store_diff(l, k, old, merge_frame16(old, c, mask));
        }
        case 0x01u {
            let l32 = Loc(l.word, 0u, 0xFFFFFFFFu);
            let old = load_at(l32, k);
            let m = mask | 0xFF000000u;
            store(l32, k, (c & ~m) | (old & m));
        }
        default {
            if (l.mask != 0xFFFFFFFFu) {
                let old = load_at(l, k);
                store_diff(l, k, old, (c & ~mask) | (old & mask));
                return;
            }
            var v = c;
            if (mask != 0u) {
                let old = load_at(l, k);
                v = (c & ~mask) | (old & mask);
            }
            store(l, k, v);
        }
    }
}

struct Attr {
    r: f32,
    g: f32,
    b: f32,
    a: f32,
    s: f32,
    t: f32,
    q: f32,
    f: f32,
    z: u32,
}

// The frame and depth places of this thread's pixel for the current set-up (raster, worked out again only when the set-up changes): they
// depend on nothing else, and working them out for every shape cost two table reads, each a trip to memory before the pixel's own.
var<private> pix_fl: Loc;
var<private> pix_zl: Loc;

fn plot(s: Setup, x: i32, y: i32, k: u32, at: Attr, native: bool) {
    if (x < s.scax0 || x > s.scax1 || y < s.scay0 || y > s.scay1) {
        return;
    }
    let scanmsk = mode(s, 28u, 2u);
    if (scanmsk == 2u && (y & 1) == 0) {
        return;
    }
    if (scanmsk == 3u && (y & 1) != 0) {
        return;
    }
    let ux = u32(x);
    let uy = u32(y);
    let z = min(at.z, s.zmax);
    let fl = pix_fl;
    var zl = Loc(0u, 0u, 0u);

    var dst = 0u;
    var have_dst = false;
    if (has(s, F_DATE)) {
        // PS2-tested rule (PCSX2 GSRendererHW/SW): DATE on a 24-bit color
        // or depth frame format rejects all writes, regardless of DATM.
        if ((s.fpsm & 0xFu) == PSMCT24) { return; }
        dst = read_frame(s, fl, k, native);
        have_dst = true;
        if (((dst & 0x80000000u) != 0u) != has(s, F_DATM)) {
            return;
        }
    }

    let zte = has(s, F_ZTE);
    if (zte) {
        let ztst = mode(s, 8u, 2u);
        if (ztst == 0u) {
            return;
        }
        zl = pix_zl;
        if (ztst != 1u) {
            var old: u32;
            if (native) {
                old = native_depth;
            } else {
                old = load_at(zl, k);
            }
            let dst_z = old & s.zmax;
            if ((ztst == 2u && z < dst_z) || (ztst == 3u && z <= dst_z)) {
                return;
            }
        }
    }

    var r = i32(at.r);
    var g = i32(at.g);
    var b = i32(at.b);
    var a = i32(at.a);
    if (has(s, F_TME)) {
        var u: f32;
        var v: f32;
        var q = 1.0;
        var nu = 0.0;
        var nv = 0.0;
        if (has(s, F_FST)) {
            u = at.s / 16.0;
            v = at.t / 16.0;
        } else {
            q = at.q;
            if (q == 0.0) {
                q = 1.0;
            }
            nu = at.s / q;
            nv = at.t / q;
            u = nu * f32(1u << s.tw);
            v = nv * f32(1u << s.th);
        }
        // One level (two when *_MIPMAP_LINEAR blends): without mipmap words that is level 0 with the setup as it is, as before.
        var base = s;
        var p = Pick(0u, 0.0, 0u);
        if (HAS_MIP && s.mip != 0u) {
            p = mip_pick(s, q);
            if (p.linear != 0u) {
                base.flags = base.flags | F_BILINEAR;
            } else {
                base.flags = base.flags & ~F_BILINEAR;
            }
        }
        let levels = select(1u, 2u, p.frac > 0.0);
        var t = 0u;
        for (var i = 0u; i < levels; i = i + 1u) {
            let n = p.level + i;
            var l = base;
            var lu = u;
            var lv = v;
            if (n != 0u) {
                l = level_setup(base, n);
                if (has(s, F_FST)) {
                    lu = u / f32(1u << n);
                    lv = v / f32(1u << n);
                } else {
                    lu = nu * f32(1u << l.tw);
                    lv = nv * f32(1u << l.th);
                }
            }
            let c = sample(l, lu, lv, k);
            if (i == 0u) {
                t = c;
            } else {
                t = blend_levels(t, c, p.frac);
            }
        }
        let tr = i32(t & 0xFFu);
        let tg = i32((t >> 8u) & 0xFFu);
        let tb = i32((t >> 16u) & 0xFFu);
        let ta = i32(t >> 24u);
        let tcc = has(s, F_TCC);
        switch mode(s, 20u, 2u) {
            case 0u {
                r = clamp255((tr * r) >> 7u);
                g = clamp255((tg * g) >> 7u);
                b = clamp255((tb * b) >> 7u);
                if (tcc) {
                    a = clamp255((ta * a) >> 7u);
                }
            }
            case 1u {
                r = tr;
                g = tg;
                b = tb;
                if (tcc) {
                    a = ta;
                }
            }
            case 2u {
                r = clamp255(((tr * r) >> 7u) + a);
                g = clamp255(((tg * g) >> 7u) + a);
                b = clamp255(((tb * b) >> 7u) + a);
                if (tcc) {
                    a = clamp255(ta + a);
                }
            }
            default {
                r = clamp255(((tr * r) >> 7u) + a);
                g = clamp255(((tg * g) >> 7u) + a);
                b = clamp255(((tb * b) >> 7u) + a);
                if (tcc) {
                    a = ta;
                }
            }
        }
    }
    if (has(s, F_FGE)) {
        let f = i32(at.f);
        let fr = i32(s.fogcol & 0xFFu);
        let fg = i32((s.fogcol >> 8u) & 0xFFu);
        let fb = i32((s.fogcol >> 16u) & 0xFFu);
        r = (f * r + (255 - f) * fr) >> 8u;
        g = (f * g + (255 - f) * fg) >> 8u;
        b = (f * b + (255 - f) * fb) >> 8u;
    }

    var write_fb = true;
    var write_z = !has(s, F_ZMSK);
    var write_alpha = true;
    if (has(s, F_ATE)) {
        let av = u32(a);
        var ok = false;
        switch mode(s, 0u, 3u) {
            case 0u {
                ok = false;
            }
            case 1u {
                ok = true;
            }
            case 2u {
                ok = av < s.aref;
            }
            case 3u {
                ok = av <= s.aref;
            }
            case 4u {
                ok = av == s.aref;
            }
            case 5u {
                ok = av >= s.aref;
            }
            case 6u {
                ok = av > s.aref;
            }
            default {
                ok = av != s.aref;
            }
        }
        if (!ok) {
            switch mode(s, 4u, 2u) {
                case 0u {
                    return;
                }
                case 1u {
                    write_z = false;
                }
                case 2u {
                    write_fb = false;
                }
                default {
                    write_z = false;
                    write_alpha = false;
                }
            }
        }
    }

    if (write_fb) {
        let colclamp = has(s, F_COLCLAMP);
        if (has(s, F_ABE) && (!has(s, F_PABE) || (a & 0x80) != 0)) {
            if (!have_dst) {
                dst = read_frame(s, fl, k, native);
            }
            let cd = vec3<i32>(i32(dst & 0xFFu), i32((dst >> 8u) & 0xFFu), i32((dst >> 16u) & 0xFFu));
            let cs = vec3<i32>(r, g, b);
            let ad = i32(dst >> 24u);
            let ba = mode(s, 12u, 2u);
            let bb = mode(s, 14u, 2u);
            let bc = mode(s, 16u, 2u);
            let bd = mode(s, 18u, 2u);
            var cc = i32(s.fix);
            if (bc == 0u) {
                cc = a;
            } else if (bc == 1u) {
                cc = ad;
            }
            var av = vec3<i32>(0);
            var bv = vec3<i32>(0);
            var dv = vec3<i32>(0);
            if (ba == 0u) {
                av = cs;
            } else if (ba == 1u) {
                av = cd;
            }
            if (bb == 0u) {
                bv = cs;
            } else if (bb == 1u) {
                bv = cd;
            }
            if (bd == 0u) {
                dv = cs;
            } else if (bd == 1u) {
                dv = cd;
            }
            var o = (((av - bv) * cc) >> vec3<u32>(7u)) + dv;
            if (colclamp) {
                o = clamp(o, vec3<i32>(0), vec3<i32>(255));
            } else {
                o = o & vec3<i32>(0xFF);
            }
            r = o.x;
            g = o.y;
            b = o.z;
        } else if (!colclamp) {
            r = r & 0xFF;
            g = g & 0xFF;
            b = b & 0xFF;
        }
        var out_a = u32(a & 0xFF);
        if (has(s, F_FBA)) {
            out_a = out_a | 0x80u;
        }
        var mask = s.fbmsk;
        if (!write_alpha) {
            mask = mask | 0xFF000000u;
        }
        write_frame(s, fl, k, u32(r) | (u32(g) << 8u) | (u32(b) << 16u) | (out_a << 24u), mask, native);
    }
    if (write_z && zte) {
        if (native) {
            native_depth = (native_depth & ~s.zmax) | z;
        } else {
            store(zl, k, z);
        }
    }
}

const PRIM_WORDS: u32 = 28u;
const SETUP_WORDS: u32 = 40u;
const MIP_WORDS: u32 = 8u;

fn fat(i: u32) -> f32 {
    return bitcast<f32>(data[i]);
}

fn vertex_attr(p: u32, n: u32) -> vec4<f32> {
    let c = data[p + 12u + n];
    return vec4<f32>(f32(c & 0xFFu), f32((c >> 8u) & 0xFFu), f32((c >> 16u) & 0xFFu), f32(c >> 24u));
}

fn vertex_tex(p: u32, n: u32) -> vec4<f32> {
    return vec4<f32>(fat(p + 15u + n * 3u), fat(p + 16u + n * 3u), fat(p + 17u + n * 3u), f32((data[p + 11u] >> (n * 8u)) & 0xFFu));
}

fn z_at(p: u32, d: f32) -> u32 {
    let z0 = data[p + 24u];
    let step = floor(d);
    if (step >= 0.0) {
        return z0 + u32(min(step, f32(0xFFFFFFFFu - z0)));
    }
    return z0 - u32(min(-step, f32(z0)));
}

fn edge_in(w: f32, inclusive: u32) -> bool {
    return w > 0.0 || (w == 0.0 && inclusive != 0u);
}

fn shade_at(p: u32, s: Setup, x: i32, y: i32, k: u32, px: f32, py: f32, native: bool) {
    rt_copy = false;
    exact_rt_nearest = HAS_EXACT_RT && SCALE>1u && (data[p+1u]&0x200u)!=0u &&
        (data[p+1u]&255u)==1u && has(s,F_FST) && !has(s,F_BILINEAR) &&
        s.tpsm==0u && s.fpsm==0u && s.dec==0xFFFFFFFFu && s.hd==0xFFFFFFFFu && s.mip==0u;
    if(exact_rt_nearest) {
        let lo=data[p+2u];
        exact_rt_coord=vec2<i32>(native_rt_axis(data[p+8u],data[p+9u],data[p+10u],data[p+14u],x-i32(lo&65535u),i32(k%SCALE)),
            native_rt_axis(data[p+21u],data[p+22u],data[p+23u],data[p+25u],y-i32(lo>>16u),i32(k/SCALE)));
    }

    // word 1: the kind of shape in the low byte, bit 8 when the texture is an upscaled picture the GS drew (gpu.cpp, kUpscaledSource)
    let kind = data[p + 1u] & 0xFFu;
    upscaled_source = (data[p + 1u] & 0x100u) != 0u;
    var at: Attr;
    sharp_sprite = false;
    switch kind {
        case 0u {
            let x0 = fat(p + 4u);
            let y0 = fat(p + 5u);
            let x1 = fat(p + 6u);
            let y1 = fat(p + 7u);
            let x2 = fat(p + 8u);
            let y2 = fat(p + 9u);
            let inv = fat(p + 10u);
            let s0 = cross2(x1 - px, y2 - py, x2 - px, y1 - py) * inv;
            let s1 = cross2(x2 - px, y0 - py, x0 - px, y2 - py) * inv;
            let c2 = cross2(x0 - px, y1 - py, x1 - px, y0 - py) * inv;
            let inclusive = data[p + 27u];
            // An edge that is exactly horizontal or vertical decides coverage at the console pixel's centre, as a sprite does
            // below: 2D pieces laid side by side for the console's grid (Digital Devil Saga's solar-noise dial is two
            // rectangles, x 27-56.5 and 57-86.5) leave a gap narrower than a pixel that covers no console pixel centre but
            // does cover the finer samples of a scaled picture (a seam). Slanted edges keep the finer samples.
            let cx = f32(x);
            let cy = f32(y);
            // Only for half of an upright rectangle (one horizontal and one vertical edge) at one depth, i.e. a 2D piece: its
            // other half shares the slanted edge and tests it the same way. A triangle with a single straight edge next to other
            // triangles' slanted edges would decide that line differently from its neighbours (specks along the dial's inner
            // fan, drawn untextured), and small 3D triangles often have straight edges by chance on the 1/16-pixel grid (specks
            // in hair). So: textured, one depth, one horizontal and one vertical edge.
            let flat = y0 == y1 || y1 == y2 || y2 == y0;
            let upright = x0 == x1 || x1 == x2 || x2 == x0;
            let level = fat(p + 25u) == 0.0 && fat(p + 26u) == 0.0;
            let rect = SCALE > 1u && flat && upright && level && has(s, F_TME);
            let a0 = rect && (x1 == x2 || y1 == y2);
            let a1 = rect && (x2 == x0 || y2 == y0);
            let a2 = rect && (x0 == x1 || y0 == y1);
            let ce0 = cross2(x1 - cx, y2 - cy, x2 - cx, y1 - cy) * inv;
            let ce1 = cross2(x2 - cx, y0 - cy, x0 - cx, y2 - cy) * inv;
            let ce2 = cross2(x0 - cx, y1 - cy, x1 - cx, y0 - cy) * inv;
            let in0 = edge_in(select(s0, ce0, a0), inclusive & 1u);
            let in1 = edge_in(select(s1, ce1, a1), inclusive & 2u);
            let in2 = edge_in(select(c2, ce2, a2), inclusive & 4u);
            if (!in0 || !in1 || !in2) {
                return;
            }
            // A sample outside such an edge is covered only when its console pixel is, i.e. when the pixel's centre is inside
            // the whole triangle (as on the console); the slanted edges alone would let a sliver whose straight edge passes a
            // pixel centre spread into the rows beyond it (lines along the rain ripples). Such a sample takes its colour,
            // texture coordinates and depth from the pixel's centre, as the console's pixel does, not from beyond the shape.
            let out0 = a0 && !edge_in(s0, inclusive & 1u);
            let out1 = a1 && !edge_in(s1, inclusive & 2u);
            let out2 = a2 && !edge_in(c2, inclusive & 4u);
            if ((out0 || out1 || out2) && !(edge_in(ce0, inclusive & 1u) && edge_in(ce1, inclusive & 2u) && edge_in(ce2, inclusive & 4u))) {
                return;
            }
            let extended = out0 || out1 || out2;
            let qx = select(px, cx, extended);
            let qy = select(py, cy, extended);
            let w0 = cross2(x1 - qx, y2 - qy, x2 - qx, y1 - qy) * inv;
            let w1 = cross2(x2 - qx, y0 - qy, x0 - qx, y2 - qy) * inv;
            let w2 = 1.0 - w0 - w1;
            // Colour and fog as the first vertex's value plus weighted differences, like the depth: a value that is the same
            // at all vertices (flat shading) comes out exactly instead of a hair below, which truncation would turn into one
            // less (raster.cpp, lerp3).
            let c0 = vertex_attr(p, 0u);
            let c = bary4(c0, vertex_attr(p, 1u), vertex_attr(p, 2u), w1, w2);
            let t0 = vertex_tex(p, 0u);
            let t1 = vertex_tex(p, 1u);
            let t2 = vertex_tex(p, 2u);
            var t = weighted4(t0, t1, t2, w0, w1, w2);
            t.w = bary1(t0.w, t1.w, t2.w, w1, w2);
            at = Attr(c.x, c.y, c.z, c.w, t.x, t.y, t.z, t.w, z_at(p, sum2(fat(p + 25u), fat(p + 26u), w1, w2)));
        }
        case 1u {
            let x0 = fat(p + 4u);
            let y0 = fat(p + 5u);
            let dx = fat(p + 6u);
            let dy = fat(p + 7u);
            let a = vertex_tex(p, 0u);
            let b = vertex_tex(p, 1u);
            var du = b.x - a.x;
            var dv = b.y - a.y;
            if (has(s, F_FST)) {
                du = du / 16.0;
                dv = dv / 16.0;
            } else {
                var q = b.z;
                if (q == 0.0) {
                    q = 1.0;
                }
                du = du / q * f32(1u << s.tw);
                dv = dv / q * f32(1u << s.th);
            }
            // one texel to one pixel at the PS2's resolution (within 2 %): 2D art drawn at its own size
            sharp_sprite = SHARP != 0u && SCALE > 1u && abs(abs(du) - abs(dx)) <= abs(dx) * 0.02 && abs(abs(dv) - abs(dy)) <= abs(dy) * 0.02;
            // The GS samples a pixel at its top left corner, and 2D art is laid out for that: a sprite from x.5 with texels from u.5
            // puts every pixel on a texel centre. Upscaled, the samples x, x + 1/SCALE ... spread from that corner
            // across the pixel, so half of them fell between two texels and blended them: text was soft and half a pixel off. Each
            // sample stands for its own place in the pixel instead (its centre, less the half pixel the corner is from the middle).
            let centre = select(0.0, 0.5 / f32(SCALE) - 0.5, SCALE > 1u);
            var ux = px + centre;
            var uy = py + centre;
            let direct = s.tpsm == 0x00u || s.tpsm == 0x01u || s.tpsm == 0x02u || s.tpsm == 0x0Au || s.tpsm >= 0x30u;
            // (a bilinear read of an upscaled picture is exact one to one by itself: snapped, all its samples would read the same spot)
            var stock_texels = !HAS_HD || s.hd == 0xFFFFFFFFu;
            if (!stock_texels) { stock_texels = data[s.hd + 7u] == 0x204u; }
            let point = stock_texels && has(s, F_TME) && (!has(s, F_BILINEAR) || (direct && !upscaled_source)) && !mip_levels(s);
            let near_x = abs(abs(du) - abs(dx)) <= abs(dx) * 0.05;
            let near_y = abs(abs(dv) - abs(dy)) <= abs(dy) * 0.05;
            let exact = abs(du) >= abs(dx) * 0.999 && abs(dv) >= abs(dy) * 0.999;
            rt_copy = SCALE > 1u && has(s, F_TME) && direct && s.dec == 0xFFFFFFFFu && near_x && near_y && !exact;
            if (point && abs(du) >= abs(dx) * 0.999) {
                ux = f32(x);
            }
            if (point && abs(dv) >= abs(dy) * 0.999) {
                uy = f32(y);
            }
            let cx = f32(x);
            let cy = f32(y);
            if (SCALE > 1u && (cx < min(x0, x0 + dx) || cx >= max(x0, x0 + dx) || cy < min(y0, y0 + dy) || cy >= max(y0, y0 + dy))) {
                return;
            }
            // Upscaled, the extra samples of the last native pixel row and column sit past it (x + 1/3, x + 2/3 ...), so a bilinear
            // sprite reads up to most of a texel beyond the ones it covers at native size: the neighbour in the texture shows as a
            // line along that edge (button icons cut from a sheet get a dark line under them). Keep the sample within the native
            // pixels the sprite covers: inside it still blends smoothly, at its edges it ends on its own texels as at native size.
            // (An upscaled picture read by its own samples needs no such clamp: they lie inside the native pixels the sprite covers.)
            if ((SCALE > 1u || native) && !upscaled_source && (!HAS_HD || s.hd == 0xFFFFFFFFu)) {
                let ax = ceil(min(x0, x0 + dx));
                let ay = ceil(min(y0, y0 + dy));
                ux = clamp(ux, ax, max(ax, ceil(max(x0, x0 + dx)) - 1.0));
                uy = clamp(uy, ay, max(ay, ceil(max(y0, y0 + dy)) - 1.0));
            }
            var tx = 0.0;
            var ty = 0.0;
            if (dx != 0.0) {
                tx = (ux - x0) / dx;
            }
            if (dy != 0.0) {
                ty = (uy - y0) / dy;
            }
            let c = vertex_attr(p, 1u);
            at = Attr(c.x, c.y, c.z, c.w, lerp1(a.x, b.x, tx), lerp1(a.y, b.y, ty), b.z, b.w, data[p + 24u]);
        }
        case 2u {
            let x0 = fat(p + 4u);
            let y0 = fat(p + 5u);
            let x1 = fat(p + 6u);
            let y1 = fat(p + 7u);
            let steps = i32(data[p + 8u]);
            let count = max(steps, 1);
            // Lines are a discrete GS walk, not area primitives. All dense
            // samples of a logical pixel use the same step.
            let lx = select(px, f32(x), native);
            let ly = select(py, f32(y), native);
            var guess = 0;
            if (abs(x1 - x0) >= abs(y1 - y0)) {
                if (x1 != x0) {
                    guess = i32(round((lx - x0) / (x1 - x0) * f32(steps)));
                }
            } else {
                guess = i32(round((ly - y0) / (y1 - y0) * f32(steps)));
            }
            var hit = -1;
            for (var k = guess - 1; k <= guess + 1; k = k + 1) {
                if (k < 0 || k >= count || hit >= 0) {
                    continue;
                }
                var t = 0.0;
                if (steps != 0) {
                    t = f32(k) / f32(steps);
                }
                if (i32(round(x0 + (x1 - x0) * t)) == x && i32(round(y0 + (y1 - y0) * t)) == y) {
                    hit = k;
                }
            }
            if (hit < 0) {
                return;
            }
            var t = 0.0;
            if (steps != 0) {
                t = f32(hit) / f32(steps);
            }
            let c0 = vertex_attr(p, 0u);
            let c = lerp4(c0, vertex_attr(p, 1u), t);
            let e0 = vertex_tex(p, 0u);
            let e1 = vertex_tex(p, 1u);
            var tex = weighted2(e0, e1, t);
            tex.w = lerp1(e0.w, e1.w, t);
            at = Attr(c.x, c.y, c.z, c.w, tex.x, tex.y, tex.z, tex.w, z_at(p, fat(p + 25u) * t));
        }
        default {
            if (x != i32(data[p + 4u]) || y != i32(data[p + 5u])) {
                return;
            }
            let c = vertex_attr(p, 0u);
            let t = vertex_tex(p, 0u);
            at = Attr(c.x, c.y, c.z, c.w, t.x, t.y, t.z, t.w, data[p + 24u]);
        }
    }
    plot(s, x, y, k, at, native);
}

@compute @workgroup_size(64)
fn decode(@builtin(global_invocation_id) gid: vec3<u32>) {
    var i = gid.x + gid.y * 64u * 1024u;
    var at = prm(0u);
    var out = prm(1u);
    var words = prm(2u);
    let count = prm(3u);
    if (count != 0u) {
        // One exact 1D grid. A workgroup never straddles two textures.
        // params.v[1..count] = (first workgroup, setup, decoded offset, words).
        let group = gid.x / 64u;
        var lo = 1u;
        var hi = count + 1u;
        while (lo + 1u < hi) {
            let mid = (lo + hi) / 2u;
            if (params.v[mid].x <= group) { lo = mid; }
            else { hi = mid; }
        }
        let desc = params.v[lo];
        i = gid.x - desc.x * 64u;
        at = desc.y;
        out = desc.z;
        words = desc.w;
    }
    if (i >= words) {
        return;
    }
    let s = load_setup(at);
    let x = i & ((1u << s.tw) - 1u);
    let y = i >> s.tw;
    decoded[out + i] = convert(s, load_at(addr(s.tf, x, y), 0u));
}

@compute @workgroup_size(64)
fn snapshot(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = gid.x + gid.y * 64u * 1024u;
    if (i >= prm(1u)) {
        return;
    }
    scratch[i] = atomicLoad(&vram[prm(0u) * SCALE * SCALE + i]);
}

@compute @workgroup_size(64)
fn resolve(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = prm(0u) + gid.x + gid.y * 64u * 1024u;
    if (i >= 1048576u) {
        return;
    }
    scratch[i] = atomicLoad(&vram[i * SCALE * SCALE]);
}

fn native_setup_supported(s: Setup) -> bool {
    if (s.fpsm != PSMCT16 && s.fpsm != PSMCT16S && s.fpsm != PSMCT24 && s.fpsm != PSMCT32) {
        return false;
    }
    if (!has(s, F_ZTE)) { return true; }
    let ztst = mode(s, 8u, 2u);
    if (ztst == 0u || (ztst == 1u && has(s, F_ZMSK))) { return true; }
    return native_has_depth && (s.zpsm == PSMZ32 || s.zpsm == PSMZ24 || s.zpsm == PSMZ16 || s.zpsm == PSMZ16S);
}

fn tile_primitive(lists: u32, h: u32) -> u32 {
    return (data[lists + (h >> 1u)] >> ((h & 1u) * 16u)) & 0xFFFFu;
}

fn raster_pixel_span(first: u32, end: u32, x: i32, y: i32, k: u32, px: f32, py: f32, native: bool) {
    let count = end - first;
    let lists = prm(4u);
    let prims = prm(1u);
    let setups = prm(2u);

    let mips = prm(9u);  // words 7 and 8 are not used here
    var last_setup = 0xFFFFFFFFu;
    var admitted = true;
    var s: Setup;
    for (var i = 0u; i < count; i = i + 1u) {
        let h = first + i;
        let p = prims + tile_primitive(lists, h) * PRIM_WORDS;
        let si = data[p];
        if (si != last_setup) {
            s = load_setup(setups + si * SETUP_WORDS);
            if (HAS_HD && prm(10u) != 0xFFFFFFFFu) {
                let hp = prm(10u) + si * 8u;
                if (hp + 8u <= arrayLength(&data) && data[hp] != 0xFFFFFFFFu) { s.hd = hp; }
            }
            if (HAS_MIP && mips != 0xFFFFFFFFu) {
                s.mip_at = mips + si * MIP_WORDS;
                s.mip = data[s.mip_at];
            }
            if (!native) {
                pix_fl = addr(s.ff, u32(x), u32(y));
                pix_zl = addr(s.zf, u32(x), u32(y));
            } else {
                // The host admits entire batches. A native sample cannot
                // read or write the GS depth buffer as its own depth.
                admitted = native_setup_supported(s);
            }
            last_setup = si;
        }
        if (!admitted) { continue; }
        let lo = data[p + 2u];
        let hi = data[p + 3u];
        if (x < i32(lo & 0xFFFFu) || y < i32(lo >> 16u) || x > i32(hi & 0xFFFFu) || y > i32(hi >> 16u)) {
            continue;
        }
        shade_at(p, s, x, y, k, px, py, native);
    }
}

fn raster_pixel(tile: u32, x: i32, y: i32, k: u32, px: f32, py: f32, native: bool) {
    var first = data[tile + 1u];
    let end = data[tile + 3u];
    // A native buffer clear already committed ordinal zero at this command
    // frontier. A tile can begin with a later primitive, so check the ID.
    if (prm(18u) != 0u && first < end && tile_primitive(prm(4u), first) == 0u) { first += 1u; }
    raster_pixel_span(first, end, x, y, k, px, py, native);
}

@compute @workgroup_size(TILE, TILE)
fn raster(@builtin(workgroup_id) wid: vec3<u32>, @builtin(local_invocation_id) lid: vec3<u32>) {
    let index = wid.x + wid.y * 1024u;
    if (index >= prm(3u)) {
        return;
    }
    let tile = prm(0u) + index * 2u;
    let origin = data[tile];
    let sx = (origin & 0xFFFFu) * TILE + lid.x;
    let sy = (origin >> 16u) * TILE + lid.y;
    let x = i32(sx / SCALE);
    let y = i32(sy / SCALE);
    let k = (sy % SCALE) * SCALE + sx % SCALE;
    let px = f32(x) + f32(sx % SCALE) / f32(SCALE);
    let py = f32(y) + f32(sy % SCALE) / f32(SCALE);
    snapshot_lo = prm(5u);
    snapshot_hi = prm(6u);
    raster_pixel(tile, x, y, k, px, py, false);
}

// Same canonical (SCALE=1) roster and dispatch as raster. Params 11..16:
// logical W/H, native W/H, native row stride and depth base in u32 words.
// Binding 5 holds independent initialized dense planes, not the GS snapshot.
// CT16/CT16S samples are raw RGB5/A1 in the low halfword (upper half zero);
// CT32/CT24 samples have the original packed R,G,B,A byte order (bits 0..31).
// Depth base 0 means no depth plane. Otherwise the nonoverlapping Z plane
// uses the same stride; Z16/Z16S/Z24 use the low 16/24 bits, Z32 the full word.
// Param 17 == 1 certifies that an ordered host clear has already written
// primitive 0's all-zero CT16/CT16S result to the whole dense color plane.
@compute @workgroup_size(TILE, TILE)
fn raster_native(@builtin(workgroup_id) wid: vec3<u32>, @builtin(local_invocation_id) lid: vec3<u32>) {
    let index = wid.x + wid.y * 1024u;
    if (SCALE != 1u || index >= prm(3u) || prm(5u) != prm(6u)) { return; }
    let tile = prm(0u) + index * 2u;
    var first = data[tile + 1u];
    let last = data[tile + 3u];
    // The slot is not the original ordinal: some tiles contain only later draws.
    if (prm(17u) == 1u && first < last && tile_primitive(prm(4u), first) == 0u) { first += 1u; }
    if (first >= last) { return; }

    let logical = vec2<u32>(prm(11u), prm(12u));
    let dense = vec2<u32>(prm(13u), prm(14u));
    let stride = prm(15u);
    let depth_base = prm(16u);
    let capacity = arrayLength(&scratch);
    if (any(logical == vec2<u32>(0u)) || any(logical > vec2<u32>(2048u)) ||
        any(dense == vec2<u32>(0u)) || stride < dense.x || dense.y > capacity / stride) { return; }
    let plane_words = dense.y * stride;
    native_has_depth = depth_base != 0u;
    if (native_has_depth && (depth_base < plane_words || depth_base > capacity - plane_words)) { return; }
    let den = 2u * logical;
    if (any(dense > (vec2<u32>(0xFFFFFFFFu) - logical) / den)) { return; }

    let origin = data[tile];
    let lo = vec2<u32>(origin & 0xFFFFu, origin >> 16u) * TILE;
    if (any(lo >= logical)) { return; }
    let hi = min(lo + TILE, logical);
    // The host pixel centre owns floor((2*i+1)*logical/(2*dense)).
    // Invert that inequality at each tile edge; shared edges produce the
    // same integer boundary even when a centre lands exactly on an edge.
    let span = 2u * dense;
    let begin = (lo * span + logical - 1u) / den;
    let end = (hi * span + logical - 1u) / den;
    for (var ny = begin.y + lid.y; ny < end.y; ny += TILE) {
        for (var nx = begin.x + lid.x; nx < end.x; nx += TILE) {
            let at = ny * stride + nx;
            let old = scratch[at];
            native_frame = old;
            var old_z = 0u;
            if (native_has_depth) { old_z = scratch[depth_base + at]; }
            native_depth = old_z;
            let centre = (2u * vec2<u32>(nx, ny) + 1u) * logical;
            let owner = centre / span;
            // Compatibility centres are at integer GS coordinates. Shift the
            // inverse host centre by half a logical pixel: at unity this is
            // exactly raster's phase; enlarged sprites already use this
            // phase, while triangles now centre the finer coverage samples.
            let pos = vec2<f32>(owner) + (vec2<f32>(centre % span) / vec2<f32>(span) - 0.5);
            raster_pixel_span(first, last, i32(owner.x), i32(owner.y), 0u, pos.x, pos.y, true);
            if (native_frame != old) { scratch[at] = native_frame; }
            if (native_has_depth && native_depth != old_z) { scratch[depth_base + at] = native_depth; }
        }
    }
}

// Dense row-major source; geometry and scissor remain in logical GS pixels.
// The compact transport owns complete source blocks for nontransparent logical
// pixels. It preserves the same dense sampling/coverage rule at every GS scale.
// Native 24px alpha4 atlas + bounded spatial quad list. Maximum coverage,
// rather than last writer or repeated source-over, matches proportional tiles.
fn native_ui_high_glyph() -> bool { return prm(13u) == 4u || prm(13u) == 6u; }
fn native_ui_glyph_at(logical: vec2<u32>, sub: vec2<u32>) -> u32 {
    let base = prm(6u);
    let high = native_ui_high_glyph();
    let side = select(24u, 96u, high);
    let tile = select(4u, 5u, high) + ((logical.y / 16u) * data[base] + logical.x / 16u) * 2u;
    let refs = data[base + tile];
    let count = data[base + tile + 1u];
    let density = prm(12u);
    var alpha = 0u;
    for (var i=0u; i<count; i+=1u) {
        let q = base + data[base+1u] + data[base+refs+i] * 3u;
        let origin = vec2<u32>(data[q], data[q+1u]) * density;
        let position = (logical*density + sub) * 24u;
        let extent = 14u*24u*density;
        if (any(position < origin) || any(position >= origin + vec2<u32>(extent))) { continue; }
        let src = (position-origin) * side / extent;
        let nibble = src.y*side + src.x;
        let packed = data[base + data[base+2u] + data[q+2u]*(side*side/8u) + nibble/8u];
        let a = ((packed >> ((nibble%8u)*4u)) & 15u) * data[base+3u] / 15u;
        alpha = max(alpha,a);
    }
    if (alpha == 0u) { return 0u; }
    return 0x00ffffffu | (alpha << 24u);
}
fn native_ui_glyph_texel(pixel: u32, sub: vec2<u32>) -> u32 {
    return native_ui_glyph_at(vec2<u32>(pixel % prm(4u), pixel / prm(4u)), sub);
}
// Source cells are 7/48 logical pixels wide/high (14px quad / 96px atlas).
// Integrate directly into each original GS sample: density does not appear,
// and source detail is not first rounded into a 14*density bitmap. Host proves
// non-overlapping ink bounds. Aspect never changes canonical sample coverage.
fn native_ui_high_source(pixel: u32, k: u32) -> u32 {
    let unit_x=48;
    let scale=i32(SCALE);
    let sub=vec2<i32>(i32(k%SCALE),i32(k/SCALE));
    let width=prm(4u);
    let origin=48*i32(prm(2u));
    let lo=vec2<i32>((i32(prm(2u)+pixel%prm(4u))*scale+sub.x)*unit_x-origin*scale,
                    (i32(pixel/prm(4u))*scale+sub.y)*48);
    let hi=lo+vec2<i32>(unit_x,48);
    let first=max(lo.x,0)/(16*48*scale);
    let limit=min(hi.x,i32(width)*48*scale);
    if(limit<=max(lo.x,0)) { return 0u; }
    let last=(limit-1)/(16*48*scale);
    let base=prm(6u);
    let ty=(pixel/prm(4u))/16u;
    let cell=7*scale;
    var sum=0u;
    for(var tx=first;tx<=last;tx+=1) {
        let tile=5u+(ty*data[base]+u32(tx))*2u;
        let refs=data[base+tile];let count=data[base+tile+1u];
        for(var i=0u;i<count;i+=1u) {
            let q=base+data[base+1u]+data[base+refs+i]*3u;
            let x=i32(data[q]);let y=i32(data[q+1u]);
            // Integrate each owned quad once, even if its spatial reference
            // appears in both lists.
            if(tx!=first && x<(first+1)*16*24 && x+14*24>first*16*24) { continue; }
            let start=vec2<i32>(x,y)*2*scale;
            let lower=max(lo-start,vec2<i32>(0));
            let upper=min(hi-start,vec2<i32>(96*cell));
            if(any(upper<=lower)) { continue; }
            let a=lower/cell;let b=(upper+cell-1)/cell;
            for(var sy=a.y;sy<b.y;sy+=1) {
                let wy=min(upper.y,(sy+1)*cell)-max(lower.y,sy*cell);
                for(var sx=a.x;sx<b.x;sx+=1) {
                    let wx=min(upper.x,(sx+1)*cell)-max(lower.x,sx*cell);
                    let nibble=u32(sy*96+sx);
                    let packed=data[base+data[base+2u]+data[q+2u]*1152u+nibble/8u];
                    sum+=((packed>>((nibble%8u)*4u))&15u)*u32(wx*wy);
                }
            }
        }
    }
    let area=u32(unit_x*48)*15u;
    let alpha=min(128u,(sum*data[base+3u]+area/2u)/area);
    return select(0u,0x00ffffffu|(alpha<<24u),alpha!=0u);
}
fn native_ui_stream_pixel(record: u32) -> u32 {
    if (prm(13u) != 1u) { return record; }
    let density = prm(12u);
    return data[prm(6u) + record * (1u + density * density)];
}
fn native_ui_texel(pixel: u32, p: vec2<u32>) -> u32 {
    let density = prm(12u);
    if (prm(13u) == 2u || native_ui_high_glyph()) { return native_ui_glyph_texel(pixel, p); }
    if (prm(13u) == 1u) {
        return data[prm(6u) + pixel * (1u + density * density) + 1u + p.y * density + p.x];
    }
    let width = prm(4u);
    let origin = vec2<u32>(pixel % width, pixel / width) * density;
    return data[prm(6u) + (origin.y + p.y) * width * density + origin.x + p.x];
}
fn native_ui_source(pixel: u32, k: u32) -> u32 {
    if(prm(13u)==6u) { return native_ui_high_source(pixel,k); }
    let density = prm(12u); // admitted 1, 2 or 4; never inferred from GS scale
    let sub = vec2<u32>(k % SCALE, k / SCALE);
    if (SCALE % density == 0u) {
        // Aligned integer enlargement is exact: no averaging needed.
        let p = (2u * sub + vec2<u32>(1u)) * density / (2u * SCALE);
        return native_ui_texel(pixel, p);
    }
    // Exact box coverage in integer units of 1/SCALE source texel. This also
    // covers BOTH fractional reduction and enlargement (4 -> 3, 4 -> 5/6,
    // 2 -> 3). Nearest enlargement gives unequal stem widths at these scales.
    // At most 4x4 texels per sample; no neighboring logical pixel or blur halo.
    // Average premultiplied RGB, then return straight RGB to the /128 blend.
    let lo = sub * density;
    let hi = (sub + vec2<u32>(1u)) * density;
    var alpha = 0u;
    var rgb = vec3<u32>(0u);
    for (var sy = lo.y / SCALE; sy < (hi.y + SCALE - 1u) / SCALE; sy += 1u) {
        let wy = min(hi.y, (sy + 1u) * SCALE) - max(lo.y, sy * SCALE);
        for (var sx = lo.x / SCALE; sx < (hi.x + SCALE - 1u) / SCALE; sx += 1u) {
            let wx = min(hi.x, (sx + 1u) * SCALE) - max(lo.x, sx * SCALE);
            let src = native_ui_texel(pixel, vec2<u32>(sx, sy));
            let a = (src >> 24u) * wx * wy;
            alpha += a;
            rgb += vec3<u32>(src & 255u, (src >> 8u) & 255u, (src >> 16u) & 255u) * a;
        }
    }
    let area = density * density;
    let a = (alpha + area / 2u) / area;
    if (a == 0u) { return 0u; }
    let c = (rgb + vec3<u32>(alpha / 2u)) / alpha;
    return c.x | (c.y << 8u) | (c.z << 16u) | (a << 24u);
}

// Standalone native 2D canvas -> compatibility framebuffer bridge. No GS
// primitive/setup/texture/glyph command is interpreted on this lane.
@compute @workgroup_size(64)
fn native_ui(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = gid.x + gid.y * 64u * 1024u;
    let width = prm(4u);
    let count = select(width * prm(5u), prm(14u), prm(13u) == 1u);
    if (i >= count * SCALE * SCALE) { return; }
    let pixel = i / (SCALE * SCALE);
    let k = i % (SCALE * SCALE);
    let logical = native_ui_stream_pixel(pixel);
    let x = prm(2u) + logical % width;
    let y = prm(3u) + logical / width;
    if (x < prm(7u) || x > prm(8u) || y < prm(9u) || y > prm(10u)) { return; }
    let src = native_ui_source(pixel, k);
    let a = i32(src >> 24u);
    if (a == 0) { return; }
    let dst = read_sample(prm(11u), prm(0u), prm(1u), x, y, k);
    var blended = src & 0xFF000000u;
    for (var shift = 0u; shift < 24u; shift += 8u) {
        let s = i32((src >> shift) & 255u);
        let d = i32((dst >> shift) & 255u);
        // Arithmetic shift is the PS2 /128 floor, including negative deltas.
        let c = clamp(d + (((s - d) * a) >> 7u), 0, 255);
        blended |= u32(c) << shift;
    }
    // CT24 locate/store masks only RGB; the stored high byte is untouched.
    write_sample(prm(11u), prm(0u), prm(1u), x, y, k, blended);
}


// Ordered canvas composition on the independent PC scene attachment.
// Use a separate output texture so destination reads and writes stay disjoint.
@group(1) @binding(0) var pc_scene_color: texture_2d<f32>;
@group(1) @binding(1) var pc_scene_ui: texture_storage_2d<rgba8unorm, write>;

// Bridge only the dirty rectangle on the canonical sample grid. The shared
// hardware sprite painter owns all coverage, texture and blend work.
fn owned_sprite_position(gid: vec2<u32>) -> vec2<u32> {
    return gid + vec2<u32>(prm(3u),prm(4u)) * SCALE;
}

@compute @workgroup_size(8, 8)
fn pc_owned_sprite_import(@builtin(global_invocation_id) gid: vec3<u32>) {
    if (any(gid.xy >= vec2<u32>(prm(5u),prm(6u)) * SCALE)) { return; }
    let p = owned_sprite_position(gid.xy);
    let k = (p.y % SCALE) * SCALE + p.x % SCALE;
    let v = read_sample(prm(2u),prm(0u),prm(1u),p.x/SCALE,p.y/SCALE,k);
    let rgba = (vec4<u32>(v) >> vec4<u32>(0u,8u,16u,24u)) & vec4<u32>(255u);
    textureStore(pc_scene_ui,vec2<i32>(p),vec4<f32>(rgba)/255.0);
}

@compute @workgroup_size(8, 8)
fn pc_owned_sprite_export(@builtin(global_invocation_id) gid: vec3<u32>) {
    if (any(gid.xy >= vec2<u32>(prm(5u),prm(6u)) * SCALE)) { return; }
    let p = owned_sprite_position(gid.xy);
    let k = (p.y % SCALE) * SCALE + p.x % SCALE;
    let rgba = vec4<u32>(round(textureLoad(pc_scene_color,vec2<i32>(p),0)*255.0));
    let v = rgba.x | (rgba.y<<8u) | (rgba.z<<16u) | (rgba.w<<24u);
    write_sample(prm(2u),prm(0u),prm(1u),p.x/SCALE,p.y/SCALE,k,v);
    if (prm(7u) != 0u) {
        write_sample(prm(9u),prm(8u),prm(1u),p.x/SCALE,p.y/SCALE,k,prm(10u));
    }
}

// Integrate each glyph directly on the 96-sample source grid when the producer
// proved its ink bounds disjoint. Clip to each spatial tile so a glyph listed
// in two tiles contributes only the area owned by each tile.
fn pc_scene_high_coverage(lo: vec2<f32>, hi: vec2<f32>) -> f32 {
    let first = vec2<u32>(floor(lo / 16.0));
    let end = vec2<u32>(ceil(hi / 16.0));
    let base = prm(6u);
    let atlas_scale = 96.0 / 14.0;
    var sum = 0.0;
    for (var ty = first.y; ty < end.y; ty += 1u) {
        for (var tx = first.x; tx < end.x; tx += 1u) {
            let tile_origin = vec2<f32>(f32(tx), f32(ty)) * 16.0;
            let tile_lo = max(lo, tile_origin);
            let tile_hi = min(hi, tile_origin + 16.0);
            let tile = 5u + (ty * data[base] + tx) * 2u;
            let refs = data[base + tile];
            let count = data[base + tile + 1u];
            for (var i = 0u; i < count; i += 1u) {
                let q = base + data[base + 1u] + data[base + refs + i] * 3u;
                let origin = vec2<f32>(f32(data[q]), f32(data[q + 1u])) / 24.0;
                let lower = clamp((tile_lo - origin) * atlas_scale, vec2<f32>(0.0), vec2<f32>(96.0));
                let upper = clamp((tile_hi - origin) * atlas_scale, vec2<f32>(0.0), vec2<f32>(96.0));
                if (any(upper <= lower)) { continue; }
                let begin = vec2<u32>(floor(lower));
                let finish = vec2<u32>(ceil(upper));
                let ink = base + data[base + 2u] + data[q + 2u] * 1152u;
                for (var sy = begin.y; sy < finish.y; sy += 1u) {
                    let wy = min(upper.y, f32(sy + 1u)) - max(lower.y, f32(sy));
                    for (var sx = begin.x; sx < finish.x; sx += 1u) {
                        let wx = min(upper.x, f32(sx + 1u)) - max(lower.x, f32(sx));
                        let nibble = sy * 96u + sx;
                        let a = (data[ink + nibble / 8u] >> ((nibble % 8u) * 4u)) & 15u;
                        sum += f32(a) * wx * wy;
                    }
                }
            }
        }
    }
    return sum * f32(data[base + 3u]) / (15.0 * atlas_scale * atlas_scale);
}

fn pc_scene_canvas_source(sample: vec2<u32>) -> vec4<u32> {
    let mode = prm(13u);
    let native_wide = prm(23u) != 0u;
    // Source and canonical canvases share their unmodified coordinates.
    // Only this native target integrates the wider horizontal view.
    let origin = vec2<f32>(f32(select(prm(2u),prm(25u),prm(27u)!=0u)),
                          f32(select(prm(3u),prm(26u),prm(27u)!=0u)));
    let source_extent = vec2<f32>(f32(prm(17u)), f32(prm(18u)));
    let inverse_scale = source_extent / vec2<f32>(textureDimensions(pc_scene_color)) * vec2<f32>(select(1.0, 4.0/3.0, native_wide), 1.0);
    let source_left = vec2<f32>(select(0.0, -source_extent.x/6.0, native_wide), 0.0);
    let width = prm(4u);
    let extent = vec2<f32>(f32(width), f32(prm(5u)));
    let lo = clamp(vec2<f32>(sample) * inverse_scale + source_left - origin, vec2<f32>(0.0), extent);
    let hi = clamp(vec2<f32>(sample + 1u) * inverse_scale + source_left - origin, vec2<f32>(0.0), extent);
    if (any(hi <= lo)) { return vec4<u32>(0u); }
    let pixel_area = inverse_scale.x * inverse_scale.y;
    if (mode == 6u) {
        let a = u32(clamp(floor(pc_scene_high_coverage(lo, hi) / pixel_area + 0.5), 0.0, 128.0));
        return vec4<u32>(255u, 255u, 255u, a);
    }

    let density = prm(12u);
    let lower = lo * f32(density);
    let upper = hi * f32(density);
    let begin = vec2<u32>(floor(lower));
    let finish = vec2<u32>(ceil(upper));
    var rgb = vec3<f32>(0.0);
    var alpha = 0.0;
    for (var sy = begin.y; sy < finish.y; sy += 1u) {
        let wy = min(upper.y, f32(sy + 1u)) - max(lower.y, f32(sy));
        for (var sx = begin.x; sx < finish.x; sx += 1u) {
            let wx = min(upper.x, f32(sx + 1u)) - max(lower.x, f32(sx));
            let p = vec2<u32>(sx, sy);
            var src: u32;
            if (mode >= 2u) {
                src = native_ui_glyph_at(p / density, p % density);
            } else {
                src = data[prm(6u) + sy * width * density + sx];
            }
            let a = f32(src >> 24u) * wx * wy;
            alpha += a;
            rgb += vec3<f32>(f32(src & 255u), f32((src >> 8u) & 255u), f32((src >> 16u) & 255u)) * a;
        }
    }
    let a = u32(clamp(floor(alpha / (pixel_area * f32(density * density)) + 0.5), 0.0, 128.0));
    if (a == 0u) { return vec4<u32>(0u); }
    return vec4<u32>(vec3<u32>(clamp(floor(rgb / alpha + 0.5), vec3<f32>(0.0), vec3<f32>(255.0))), a);
}

// Direct CT24 uploads are discrete source texels. The destination clip was
// computed from sample centers, using the same source projection as sprites.
fn pc_scene_ct24_upload(p: vec2<u32>, alpha: u32) -> vec4<u32> {
    let size = vec2<u32>(textureDimensions(pc_scene_color));
    let extent = vec2<u32>(prm(17u), prm(18u));
    let pix2 = p * 2u + 1u;
    var x = pix2.x * extent.x / (2u * size.x);
    if (prm(23u) != 0u) {
        // Invert x' = 3*x/4 + width/8 at the native sample center.
        x = (4u * pix2.x - size.x) * extent.x / (6u * size.x);
    }
    let y = pix2.y * extent.y / (2u * size.y);
    let origin = vec2<u32>(prm(2u), prm(3u));
    let span = vec2<u32>(prm(4u), prm(5u));
    let logical = clamp(vec2<u32>(x, y), origin, origin + span - 1u);
    if (prm(24u) == 2u) {
        // One exact dirty rectangle of a completed CT24 upload dispatch.
        // Uploads write every GS sample; retain alpha from the native scene.
        let rgb = read_pixel(PSMCT24, prm(0u), prm(1u), logical.x, logical.y);
        return vec4<u32>(rgb & 255u, (rgb >> 8u) & 255u, (rgb >> 16u) & 255u, alpha);
    }
    let src = logical - origin;
    let bit = prm(7u) + (src.y * span.x + src.x) * 24u;
    var rgb: u32;
    if ((prm(8u) & 0x80000000u) != 0u) {
        rgb = cache_bits_at(prm(6u), bit, 24u);
    } else {
        rgb = bits_at(prm(6u), bit, 24u);
    }
    return vec4<u32>(rgb & 255u, (rgb >> 8u) & 255u, (rgb >> 16u) & 255u, alpha);
}

@compute @workgroup_size(8, 8)
fn pc_scene_canvas(@builtin(global_invocation_id) gid: vec3<u32>) {
    if (any(gid.xy >= vec2<u32>(prm(21u), prm(22u)))) { return; }
    let p = gid.xy + vec2<u32>(prm(19u), prm(20u));
    let dst = vec4<u32>(round(textureLoad(pc_scene_color, vec2<i32>(p), 0) * 255.0));
    if (prm(24u) == 1u || prm(24u) == 2u) {
        textureStore(pc_scene_ui, vec2<i32>(gid.xy), vec4<f32>(pc_scene_ct24_upload(p, dst.a)) / 255.0);
        return;
    }
    let src = pc_scene_canvas_source(p);
    var out = dst;
    if (src.a != 0u) {
        let rgb = vec3<i32>(dst.rgb) + (((vec3<i32>(src.rgb) - vec3<i32>(dst.rgb)) * i32(src.a)) >> vec3<u32>(7u));
        out = vec4<u32>(vec3<u32>(rgb), select(src.a, dst.a, prm(11u) == PSMCT24));
    }
    textureStore(pc_scene_ui, vec2<i32>(gid.xy), vec4<f32>(out) / 255.0);
}
