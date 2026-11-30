// Source-memory import/export ABI. All scene rasterization belongs to hwdraw.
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

override SCALE: u32 = 1u;
override NATIVE_CLUT: bool = false;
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
    if ((data[r + 3u] & 0x80000000u) != 0u) {
        let source = data[r + 2u];
        if ((data[source + 512u + k / 32u] & (1u << (k & 31u))) != 0u) {
            return data[source + k];
        }
        return clut[data[r] * CLUT_ENTRIES + k];
    }
    if (NATIVE_CLUT) {
        return scratch[((r-prm(0u))/12u)*256u+k];
    }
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
    if (!NATIVE_CLUT && prm(2u) != 0u) {
        // Independent slots inherit untouched entries from the resolved
        // ancestor outside the batch. No workgroup reads another group's output.
        if (wid.x < prm(1u)) {
            let r = prm(3u + wid.x);
            let dst = data[r + 1u] * CLUT_ENTRIES;
            let parent = prm(19u + wid.x) * CLUT_ENTRIES;
            if (prm(2u)==1u) {
                clut[dst + k] = clut_read(r,k);
                clut[dst + k + 256u] = clut[parent + k + 256u];
            } else {
                let band=data[r+10u];
                for (var j=k;j<CLUT_ENTRIES;j+=256u) {
                    let entry=clut_entry(band,j);
                    if (entry<(band>>16u)) {clut[dst+j]=clut_read(r,entry);}
                    else {clut[dst+j]=clut[parent+j];}
                }
            }
        }
        return;
    }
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

@compute @workgroup_size(64)
fn resolve(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = prm(0u) + gid.x + gid.y * 64u * 1024u;
    if (i >= 1048576u) {
        return;
    }
    scratch[i] = atomicLoad(&vram[i * SCALE * SCALE]);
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

// Immutable text coverage uses the same four-sample canvas and filtering as
// dense RGBA. Only its small placement/colour descriptors change on a redraw.
// Resolve integer alpha before selecting overlapping ink, exactly as the CPU
// painter does; multiplying a rounded alpha would change coverage and ties.
fn native_ui_ink_at(sample: vec2<u32>) -> u32 {
    let base=prm(6u);
    let tile=4u+((sample.y/64u)*data[base]+sample.x/64u)*2u;
    let refs=data[base+tile];
    let count=data[base+tile+1u];
    var pixel=0u;
    for(var i=0u;i<count;i+=1u) {
        let q=base+data[base+1u]+data[base+refs+i]*8u;
        let p=vec2<i32>(sample)-bitcast<vec2<i32>>(vec2<u32>(data[q],data[q+1u]));
        let size=vec2<u32>(data[q+2u],data[q+3u]);
        if(any(p<vec2<i32>(0)) || any(p>=vec2<i32>(size))) {continue;}
        let coverage=data[base+data[q+4u]+u32(p.y)*size.x+u32(p.x)];
        let rgba=data[q+6u];
        let opacity=rgba>>24u;
        if(coverage==0u || opacity==0u) {continue;}
        var rgb=rgba&0xffffffu;
        var alpha=0u;
        let mode=data[q+5u];
        if(mode==0u) {
            alpha=(coverage*opacity+7u)/15u;
        } else if(mode==2u) {
            alpha=(coverage*opacity+1105920u)/2211840u;
        } else {
            let bound=coverage>>8u;
            let fill=coverage&255u;
            if(bound==0u) {continue;}
            rgb=0u;
            for(var shift=0u;shift<24u;shift+=8u) {
                rgb|=((((rgba>>shift)&255u)*fill+255u*(bound-fill)+bound/2u)/bound)<<shift;
            }
            alpha=(bound*opacity+64u)/128u;
        }
        if(alpha!=0u && alpha>=pixel>>24u) {pixel=rgb|(alpha<<24u);}
    }
    return pixel;
}

// Source cells are 7/48 logical pixels wide/high (14px quad / 96px atlas).
// Integrate directly into each original GS sample: density does not appear,
// and source detail is not first rounded into a 14*density bitmap. Host proves
// non-overlapping ink bounds. Aspect never changes canonical sample coverage.


// Standalone native 2D canvas -> compatibility framebuffer bridge. No GS
// primitive/setup/texture/glyph command is interpreted on this lane.


// Ordered canvas composition on the independent PC scene attachment.
// Use a separate output texture so destination reads and writes stay disjoint.
@group(1) @binding(0) var pc_scene_color: texture_2d<f32>;
@group(1) @binding(1) var pc_scene_ui: texture_storage_2d<rgba8unorm, write>;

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

// Native text instances refer directly to the resident alpha4 outline cache.
// Integration takes place on the authored 4x logical lattice before output
// filtering, exactly matching the former integer area/nearest/halo rules.
fn resident_ink_nibble(tile: u32, x: i32, y: i32) -> u32 {
    let n = u32(y*96+x);
    return (cache[tile+n/8u] >> ((n%8u)*4u)) & 15u;
}
fn resident_ink_fill(p: vec2<i32>) -> u32 {
    if (any(p < vec2<i32>(0)) ||
        any(p >= vec2<i32>(i32(prm(4u))*4,i32(prm(5u))*4))) { return 0u; }
    let base = prm(6u);
    let kind = data[base+2u];
    let opacity = select(data[base+3u],128u,kind==2u);
    let bin = 4u+(u32(p.y)/64u*data[base]+u32(p.x)/64u)*2u;
    let refs = data[base+bin];
    let count = data[base+bin+1u];
    var pixel = 0u;
    for (var i=0u; i<count; i+=1u) {
        let q = base+data[base+1u]+data[base+refs+i]*7u;
        let origin = vec2<i32>(bitcast<i32>(data[q]),bitcast<i32>(data[q+1u]));
        let cells = vec2<i32>(i32(data[q+2u]&65535u),i32(data[q+2u]>>16u));
        let color = data[q+3u];
        let tile = data[q+4u];
        let box = data[q+5u];
        let first = vec2<i32>(i32(box&255u),i32((box>>8u)&255u));
        let last = vec2<i32>(i32((box>>16u)&255u),i32(box>>24u));
        var alpha = 0u;
        if (kind==0u) {
            let lo = max(p*384-origin,first*cells);
            let hi = min((p+vec2<i32>(1))*384-origin,last*cells);
            if (any(hi<=lo)) {continue;}
            let begin=lo/cells;
            let end=(hi+cells-vec2<i32>(1))/cells;
            var coverage=0u;
            for(var sy=begin.y;sy<end.y;sy+=1) {
                let wy=min(hi.y,(sy+1)*cells.y)-max(lo.y,sy*cells.y);
                for(var sx=begin.x;sx<end.x;sx+=1) {
                    let wx=min(hi.x,(sx+1)*cells.x)-max(lo.x,sx*cells.x);
                    coverage+=resident_ink_nibble(tile,sx,sy)*u32(wx*wy);
                }
            }
            alpha=(coverage*(color>>24u)+1105920u)/2211840u;
            if(alpha!=0u && alpha>=pixel>>24u) {
                pixel=(color&0xffffffu)|(alpha<<24u);
            }
        } else {
            let center=p*384+vec2<i32>(192)-origin;
            if(any(center<first*cells)||any(center>=last*cells)){continue;}
            let at=center/cells;
            let a=resident_ink_nibble(tile,at.x,at.y);
            if(a!=0u) {
                alpha=(a*opacity+7u)/15u;
                pixel=max(pixel,(color&0xffffffu)|(alpha<<24u));
            }
        }
    }
    return pixel;
}
fn resident_ink_at(p: vec2<u32>) -> u32 {
    let point=vec2<i32>(p);
    let fill=resident_ink_fill(point);
    let base=prm(6u);
    if(data[base+2u]!=2u){return fill;}
    let a=fill>>24u;
    var bound=a;
    for(var dy=-4;dy<=4;dy+=4) {
        for(var dx=-4;dx<=4;dx+=4) {
            if(dx==0 && dy==0){continue;}
            bound=max(bound,resident_ink_fill(point+vec2<i32>(dx,dy))>>24u);
        }
    }
    if(bound==0u){return 0u;}
    let alpha=(bound*data[base+3u]+64u)/128u;
    if(alpha==0u){return 0u;}
    let rgb=vec3<u32>(fill&255u,(fill>>8u)&255u,(fill>>16u)&255u);
    let mix=(rgb*a+vec3<u32>(255u*(bound-a)+bound/2u))/bound;
    return mix.x|(mix.y<<8u)|(mix.z<<16u)|(alpha<<24u);
}

fn pc_scene_canvas_source(sample: vec2<u32>) -> vec4<u32> {
    let mode = prm(13u);
    let projection = prm(23u);
    // Source and canonical canvases share their unmodified coordinates.
    // Only this native target integrates the wider horizontal view.
    let origin = vec2<f32>(f32(bitcast<i32>(select(prm(2u),prm(25u),prm(27u)!=0u))),
                          f32(select(prm(3u),prm(26u),prm(27u)!=0u)));
    let source_extent = vec2<f32>(f32(prm(17u)), f32(prm(18u)));
    let inverse_x = select(1.0, 4.0/3.0, projection == 1u);
    var inverse_scale = source_extent / vec2<f32>(textureDimensions(pc_scene_color)) * vec2<f32>(inverse_x, 1.0);
    var source_left = vec2<f32>(select(0.0, -source_extent.x/6.0, projection == 1u), 0.0);
    if (projection > 1u) {
        let xs = bitcast<f32>(projection);
        inverse_scale.x /= xs;
        source_left.x = -0.5 * (1.0-xs) * source_extent.x / xs;
    }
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
            if (mode == 9u) {
                src = resident_ink_at(p);
            } else if (mode == 8u) {
                src = native_ui_ink_at(p);
            } else if (mode >= 2u) {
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
    let projection = prm(23u);
    if (projection == 1u) {
        // Invert x' = 3*x/4 + width/8 at the native sample center.
        x = (4u * pix2.x - size.x) * extent.x / (6u * size.x);
    } else if (projection > 1u) {
        let xs = bitcast<f32>(projection);
        let centered = f32(i32(pix2.x)-i32(size.x)) / (2.0 * f32(size.x));
        let source = (centered/xs+0.5)*f32(extent.x);
        x = u32(max(0.0, floor(source)));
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

fn pc_scene_canvas_over(dst: vec4<u32>, src: vec4<u32>, psm: u32) -> vec4<f32> {
    var out = dst;
    if (src.a != 0u) {
        let rgb = vec3<i32>(dst.rgb) + (((vec3<i32>(src.rgb) - vec3<i32>(dst.rgb)) * i32(src.a)) >> vec3<u32>(7u));
        out = vec4<u32>(vec3<u32>(rgb), select(src.a, dst.a, psm == PSMCT24));
    }
    return vec4<f32>(out) / 255.0;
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
    textureStore(pc_scene_ui, vec2<i32>(gid.xy), pc_scene_canvas_over(dst, pc_scene_canvas_source(p), prm(11u)));
}

struct HeldCanvas {
    bounds: vec4<u32>,
    psm: vec4<u32>,
}

@group(2) @binding(0) var held_canvas_output: texture_storage_2d<rgba8unorm, write>;
@group(2) @binding(1) var<storage, read_write> held_canvas_header: HeldCanvas;

@compute @workgroup_size(8, 8)
fn pc_scene_canvas_capture(@builtin(global_invocation_id) gid: vec3<u32>) {
    let bounds = vec4<u32>(prm(19u), prm(20u), prm(21u), prm(22u));
    if (any(gid.xy >= bounds.zw)) { return; }
    let psm = prm(11u);
    if (all(gid.xy == vec2<u32>(0u))) {
        held_canvas_header.bounds = bounds;
        held_canvas_header.psm = vec4<u32>(psm, 0u, 0u, 0u);
    }
    let p = gid.xy + bounds.xy;
    let dst = vec4<u32>(round(textureLoad(pc_scene_color, vec2<i32>(p), 0) * 255.0));
    let ink = pc_scene_canvas_source(p);
    textureStore(held_canvas_output, vec2<i32>(gid.xy), vec4<f32>(ink) / 255.0);
    textureStore(pc_scene_ui, vec2<i32>(gid.xy), pc_scene_canvas_over(dst, ink, psm));
}

// This entry uses only the immutable ink and the intermediate color plane.
@group(0) @binding(7) var replay_color: texture_2d<f32>;
@group(0) @binding(8) var replay_ink: texture_2d<f32>;
@group(0) @binding(9) var replay_output: texture_storage_2d<rgba8unorm, write>;
@group(0) @binding(10) var<uniform> replay_canvas: HeldCanvas;

@compute @workgroup_size(8, 8)
fn pc_scene_canvas_replay(@builtin(global_invocation_id) gid: vec3<u32>) {
    let bounds = replay_canvas.bounds;
    if (any(gid.xy >= bounds.zw)) { return; }
    let dst = vec4<u32>(round(textureLoad(replay_color, vec2<i32>(gid.xy + bounds.xy), 0) * 255.0));
    let ink = vec4<u32>(round(textureLoad(replay_ink, vec2<i32>(gid.xy), 0) * 255.0));
    textureStore(replay_output, vec2<i32>(gid.xy), pc_scene_canvas_over(dst, ink, replay_canvas.psm.x));
}
