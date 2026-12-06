#include "at1_sequence_assets.hpp"
#include "game_data_boot.hpp"

#include <chrono>
#include <ctime>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace ps2::iop::at1_ezmidi;
using Clock = std::chrono::steady_clock;

struct Timer {
    Clock::time_point start=Clock::now();
    std::clock_t cpu=std::clock();
    void report(const char *name) const {
        const auto wall=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
        const auto work=1000.0*(std::clock()-cpu)/CLOCKS_PER_SEC;
        std::cout<<name<<"_ms "<<wall<<'\n'<<name<<"_cpu_ms "<<work<<'\n';
    }
};
}

int main(int argc,char **argv) {
    if (argc!=3 || !ps2::host::open_game_data(argv[1])) return 1;
    std::ofstream evidence(argv[2],std::ios::binary);
    std::vector<ps2::audio::native_adpcm::Samples> pcm;
    std::size_t total_blocks=0;
    for (const auto &asset:bank_assets) total_blocks+=asset.body.bytes/16;
    pcm.resize(total_blocks);
    for (unsigned pass=0;pass<2;++pass) {
        std::vector<AudioBank> banks;
        const Timer admission;
        for (const auto &asset:bank_assets) banks.push_back(read_audio_bank(asset));
        admission.report(pass ? "ezmidi_warm" : "ezmidi_cold");

        std::size_t out=0;
        const Timer playback;
        for (std::size_t i=0;i<banks.size();++i) {
            std::size_t remaining=bank_assets[i].body.bytes/16;
            for (unsigned index=0;remaining;++index) {
                const auto wave=banks[i].instruments.blocks(index);
                if (wave.empty() || wave.size()>remaining)
                    throw std::runtime_error("wave outside original instrument bank");
                remaining-=wave.size();
                ps2::audio::native_adpcm::History history{};
                for (std::size_t b=0;b<wave.size();++b)
                    ps2::audio::native_adpcm::decode(wave[b],history,pcm[out++]);
            }
        }
        playback.report(pass ? "ezmidi_wave_warm" : "ezmidi_wave_cold");
        if (out!=total_blocks) throw std::runtime_error("instrument roster did not cover all wave blocks");
        evidence.write(reinterpret_cast<const char *>(pcm.data()),pcm.size()*sizeof(pcm[0]));
    }
    return evidence ? 0 : 1;
}
