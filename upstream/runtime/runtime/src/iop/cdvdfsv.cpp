#include "kernel.hpp"
#include "read_publication.hpp"
#include "sif.hpp"
#include "at1_movie_read_source.hpp"

#include "ps2/disc.hpp"
#include "ps2/memory.hpp"

#include "ps2/state.hpp"
#include "ps2/system.hpp"

#include <cstdio>
#include <ctime>

namespace ps2::iop {
// libs.cpp: a guest size that reaches past the end of memory is said there (rate-limited).
void bad_span(const char *what, std::uint32_t address, std::uint64_t size, const char *outcome);
}

namespace ps2::iop::kernel {

namespace {

// A read the EE asks for is cut to the sectors that reach the end of the memory it goes to (the last one may be partial, as before),
// so a bad count does not ask the host for a buffer of up to 8 TB: up to the end of EE memory, or 2 MiB for the IOP (mirrored).
std::uint32_t ee_sectors(std::uint32_t dst, std::uint32_t count) {
    const std::uint32_t most = (ps2::kRamSize - (dst & (ps2::kRamSize - 1)) + disc::kSector - 1) / disc::kSector;
    if (count <= most) return count;
    bad_span("cdvdfsv read to EE", dst, std::uint64_t{count} * disc::kSector, "cut at the end of EE memory");
    return most;
}

std::uint32_t iop_sectors(std::uint32_t dst, std::uint32_t count) {
    constexpr std::uint32_t kMost = kRamSize / disc::kSector;
    if (count <= kMost) return count;
    bad_span("cdvdfsv read to IOP", dst, std::uint64_t{count} * disc::kSector, "cut to 2 MiB");
    return kMost;
}

// A name in EE memory, read byte by byte round the 32 MiB and at most `limit` long, so one without its 0 cannot run past g_ram.
std::string ee_text(std::uint32_t a, std::size_t limit) {
    std::string s;
    for (std::size_t i = 0; i < limit; ++i) {
        const char ch = static_cast<char>(*ps2::ram_access_range((a + i) & (ps2::kRamSize - 1),1));
        if (!ch) break;
        s += ch;
    }
    return s;
}

std::uint32_t ee32(std::uint32_t a) {
    const auto at=a&(ps2::kRamSize-1);
    std::uint32_t v;
    const auto first=std::min<std::size_t>(sizeof v,ps2::kRamSize-at);
    std::memcpy(&v,ps2::ram_access_range(at,first),first);
    if(first!=sizeof v)
        std::memcpy(reinterpret_cast<std::uint8_t *>(&v)+first,ps2::ram_access_range(0,sizeof v-first),sizeof v-first);
    return v;
}
void set_ee32(std::uint32_t a, std::uint32_t v) {
    const auto at=a&(ps2::kRamSize-1);
    const auto first=std::min<std::size_t>(sizeof v,ps2::kRamSize-at);
    const auto *bytes=reinterpret_cast<const std::uint8_t *>(&v);
    copy_to_ram(at,bytes,first);
    if(first!=sizeof v)copy_to_ram(0,bytes+first,sizeof v-first);
}

std::uint8_t bcd(int v) { return static_cast<std::uint8_t>(((v / 10) << 4) | (v % 10)); }

bool g_streaming = false;
std::uint32_t g_stream_pos = 0;
// The stream buffer the game set up with sceCdStInit (ps2sdk cdvdstm.c, command 5: the buffer's size in sectors and its number of banks);
// not part of a save state (0 after loading one: sceCdStStat then answers kStreamBufferDefault until the game sets the stream up again).
std::uint32_t g_stream_buffer = 0;
std::uint32_t g_stream_banks = 0;
constexpr std::uint32_t kStreamBufferDefault = 16;

// sceCdStStat of a full buffer. cdvdstm.c fills one bank after the other and never the bank the reader is in, so a full buffer holds all
// banks but one: (banks - 1) times the sectors of a bank.
std::uint32_t stream_full() {
    if (!g_stream_buffer) return kStreamBufferDefault;
    if (g_stream_banks < 2) return g_stream_buffer;
    return (g_stream_banks - 1) * (g_stream_buffer / g_stream_banks);
}

void read_to_ee(const Job &job) {
    const std::uint32_t at = job.c & (ps2::kRamSize - 1);
    const auto bytes = static_cast<std::size_t>(job.b) * disc::kSector;
    const auto admitted = std::min<std::size_t>(bytes, ps2::kRamSize - at);
    const auto publish = [at, admitted](std::size_t offset, const std::uint8_t *data, std::size_t n) {
        if (offset < admitted) copy_to_ram(at + static_cast<std::uint32_t>(offset), data, std::min(n, admitted - offset));
    };
    if(job.d) {
        auto source=at1_movie_read_source::source(job.d,job.a,job.b,job.c);
        if(!source.read) {
            discard_disc_read(job);
            if(!at1_movie_read_source::canceled(job.d))set_disc_error(0x30);
        } else if(bytes) {
            std::unique_ptr<std::uint8_t[]> data;
            try {
                data=await_disc_read(job);
                if(!data) {
                    data=std::make_unique_for_overwrite<std::uint8_t[]>(bytes);
                    source.read(data.get());
                }
            } catch(const std::exception &) {
                data.reset();
                set_disc_error(0x30); // SCECdErREAD
            }
            if(data)publish(0,data.get(),bytes);
        }
        at1_movie_read_source::finish(job.d);
        return;
    }
    if (auto data=await_disc_read(job)) publish(0,data.get(),bytes);
    else if (bytes)
        disc::read_sectors(job.a, job.b, publish);
}

void schedule_read(const Job &job) {
    schedule(now() + cdvdfsv_read_cycles(job.b),job);
    if(job.d) stage_disc_read(job,at1_movie_read_source::source(job.d,job.a,job.b,job.c));
    else stage_disc_read(job);
}

}

void install_cdvdfsv() {
    g_streaming = false;
    g_stream_pos = 0;
    g_stream_buffer = 0;
    g_stream_banks = 0;
    register_job(kJobFsvRead, [](const Job &j) {
        if (g_trace_hle) std::fprintf(stderr, "[cdvdfsv] stream write lsn %u count %u to 0x%08X\n", j.a, j.b, j.c);
        read_to_ee(j);
        sif::complete_call(0x80000595u);
    });
    register_job(kJobFsvComplete, [](const Job &) { sif::complete_call(0x80000595u); });
    register_job(kJobFsvIopRead, [](const Job &j) {
        if (auto data=await_disc_read(j)) publish_read(j.c,data.get(),std::size_t(j.b)*disc::kSector);
        else read_disc_to_iop(j.a,j.b,j.c);
        sif::complete_call(0x80000595u);
    });
    sif::register_hle_server(0x80000592u, [](std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t ret, std::uint32_t ret_size) {
        if (ret_size >= 16) set_ee32(ret + 12, 0xFF);
        return true;
    });
    sif::register_hle_server(0x80000593u, [](std::uint32_t method, std::uint32_t args, std::uint32_t, std::uint32_t ret, std::uint32_t ret_size) {
        switch (method) {
        case 0x01: {
            // in Japan time (UTC+9) as the console's clock chip keeps it, the whole date shifted (cdvd.cpp write_clock)
            const std::time_t t = static_cast<std::time_t>(rtc_seconds() + 9 * 3600);
            const std::tm *tm = std::gmtime(&t);
            set_ee32(ret, 1);
            std::uint8_t clock[8];
            clock[0] = 0;
            clock[1] = bcd(tm->tm_sec);
            clock[2] = bcd(tm->tm_min);
            clock[3] = bcd(tm->tm_hour);
            clock[4] = 0;
            clock[5] = bcd(tm->tm_mday);
            clock[6] = bcd(tm->tm_mon + 1);
            clock[7] = bcd(tm->tm_year % 100);
            copy_to_ram(ret + 4, clock, sizeof clock);
            break;
        }
        case 0x03: set_ee32(ret, 0x14); break;
        case 0x04: set_ee32(ret, disc_error()); break;
        case 0x05: set_ee32(ret, 1); set_ee32(ret + 4, 0); break;
        case 0x0C: set_ee32(ret, g_streaming ? 0x12u : 0x0Au); break;
        case 0x16: set_ee32(ret, 1); break;
        case 0x22: set_ee32(ret, 1); break;
        case 0x27:  // One installed logical layer.
            set_ee32(ret, 1);
            set_ee32(ret + 4, 0);
            if (ret_size >= 12) set_ee32(ret + 8, 0);
            break;
        default:
            std::fprintf(stderr, "[cdvdfsv] S command 0x%X\n", method);
            set_ee32(ret, 1);
            break;
        }
        (void)args;
        return true;
    });
    sif::register_hle_server(0x80000595u, [](std::uint32_t method, std::uint32_t args, std::uint32_t, std::uint32_t ret, std::uint32_t ret_size) {
        const std::uint32_t sector = ee32(args), dst = ee32(args + 8);
        std::uint32_t count = ee32(args + 4);
        if (g_trace_hle) std::fprintf(stderr, "[cdvdfsv] N 0x%X sector %u count %u to 0x%08X\n", method, sector, count, dst);
        switch (method) {
        case 0x01:
            if (ret_size >= 4) set_ee32(ret, 0);
            count = ee_sectors(dst, count);
            set_disc_error(0);
            schedule_read(Job{kJobFsvRead, sector, count, dst, at1_movie_read_source::claim(sector,count,dst)});
            return false;
        case 0x04: set_ee32(ret, 1); return true;
        case 0x05: return true;
        case 0x08:
            schedule(now() + cdvdfsv_read_cycles(0), Job{kJobFsvComplete});
            return false;
        case 0x09: {
            const std::uint32_t cmd = ee32(args + 12);
            if (g_trace_hle) std::fprintf(stderr, "[cdvdfsv] stream cmd %u (pos %u)\n", cmd, g_stream_pos);
            switch (cmd) {
            case 1: g_stream_pos = sector; g_streaming = true; set_ee32(ret, 1); return true;
            case 2: {
                count = ee_sectors(dst, count);
                const std::uint32_t pos = g_stream_pos;
                g_stream_pos += count;
                set_ee32(ret, count);
                schedule_read(Job{kJobFsvRead, pos, count, dst});
                return false;
            }
            case 3: g_streaming = false; set_ee32(ret, 1); return true;
            case 4: case 9: g_stream_pos = sector; set_ee32(ret, 1); return true;
            case 5: g_stream_buffer = sector; g_stream_banks = count; set_ee32(ret, 1); return true;
            // sceCdStStat: how many sectors the stream buffer holds now (ps2sdk cdvdstm.c, command 6: the filled banks times the sectors
            // per bank). The disc is always ahead here, so a started stream has its buffer full, a stopped one nothing.
            // This used to answer the lbn field of the call, which is 0, so a game waiting for data in the buffer waited for ever.
            case 6: set_ee32(ret, g_streaming ? stream_full() : 0u); return true;
            default: set_ee32(ret, 1); return true;
            }
        }
        case 0x0D:
            if (ret_size >= 4) set_ee32(ret, 0);
            count = iop_sectors(dst, count);
            schedule_read(Job{kJobFsvIopRead, sector, count, dst});
            return false;
        case 0x0E: set_ee32(ret, 2); return true;
        default:
            std::fprintf(stderr, "[cdvdfsv] N command 0x%X\n", method);
            set_ee32(ret, 1);
            return true;
        }
    });
    sif::register_hle_server(0x80000596u, [](std::uint32_t method, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) {
        return method != 0x01;
    });
    sif::register_hle_server(0x80000597u, [](std::uint32_t, std::uint32_t args, std::uint32_t size, std::uint32_t ret, std::uint32_t) {
        const std::uint32_t offset = size == 0x124 ? 0x20u : 0x24u;
        const std::string path = ee_text((args & (ps2::kRamSize - 1)) + offset, 1024);
        // The 0x12C packet (ps2sdk libcdvd-rpc.h cdvdfsv_rpc4_sz12c_inpacket_t: file, attributes, path, EE address, layer) is
        // sceCdLayerSearchFile; the newer EE library's sceCdSearchFile sends it too, with layer 0. The smaller packets have no layer.
        const int layer = size == 0x12C ? static_cast<int>(ee32(args + 0x128)) : 0;
        const auto entry = disc::find(path);
        if (entry) {
            set_ee32(args, entry->sector);
            set_ee32(args + 4, entry->size);
        }
        std::fprintf(stderr, "[cdvdfsv] search %s (layer %d) -> %s\n", path.c_str(), layer, entry ? "found" : "missing");
        set_ee32(ret, entry ? 1u : 0u);
        return true;
    });
    const auto ready = [](std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t ret, std::uint32_t) {
        set_ee32(ret, 2);
        return true;
    };
    sif::register_hle_server(0x8000059Au, ready);
    sif::register_hle_server(0x8000059Cu, ready);
}

}

namespace ps2::iop::kernel {

void cdvdfsv_state(ps2::state::Stream &s) {
    s.tag("cdvdfsv");
    s.pod(g_streaming);
    s.pod(g_stream_pos);
}

}
