// Frozen from main 422a9c4a73567d47861b346054594ceca11203d4.
namespace reference {
struct AdxHistory { std::int32_t newest, older; };
struct AdxCoefficients { std::int32_t newest, older; };
struct AdxBlockHeader {
    std::uint16_t scale, next_seed;
    bool end;
    static AdxBlockHeader read(const std::uint8_t *bytes, std::uint16_t seed,
                              std::int16_t multiplier, std::int16_t increment) {
        const unsigned header=(unsigned(bytes[0])<<8)|bytes[1];
        const auto next=std::int32_t(seed)*multiplier+std::int32_t(increment);
        return {std::uint16_t(((header^seed)&8191)+1),
                std::uint16_t(std::uint32_t(next)&32767),bool(header&32768)};
    }
};
struct AdxDecodedPair {
    std::int32_t first, second, raw_first, raw_second;
    std::int32_t old_newest, low_delta;
};
struct AdxDecodedBlock {
    std::array<std::int16_t,32> pcm;
    AdxHistory history;
    AdxDecodedPair final_pair;
    int cycles;
};
AdxDecodedBlock decode_adx_block(const std::uint8_t *payload, std::uint16_t scale,
                                AdxCoefficients coefficients, AdxHistory history) {
    const auto predict=[&](AdxHistory h) {
        const auto wrapped=std::bit_cast<std::int32_t>(
            std::uint32_t(coefficients.newest*h.newest)+
            std::uint32_t(coefficients.older*h.older));
        return std::int32_t(wrapped>=0 ? wrapped/4096 :
            -((-std::int64_t(wrapped)+4095)/4096));
    };
    const auto delta=[](unsigned nibble){return int(nibble)-int(nibble>=8)*16;};
    AdxDecodedBlock block{};
    block.cycles=24; // source header, scale/seed setup
    for(unsigned i=0;i<16;++i) {
        const auto old_newest=history.newest;
        const auto raw_first=predict(history)+delta(payload[i]>>4)*int(scale);
        const auto first=std::clamp(raw_first,-32768,32767);
        history={first,old_newest};
        const auto low=delta(payload[i]&15);
        const auto raw_second=predict(history)+low*int(scale);
        const auto second=std::clamp(raw_second,-32768,32767);
        history={second,first};
        block.pcm[2*i]=std::int16_t(first);
        block.pcm[2*i+1]=std::int16_t(second);
        block.final_pair={first,second,raw_first,raw_second,old_newest,low};
        block.cycles+=43+3*int(first!=raw_first)+3*int(second!=raw_second);
    }
    block.history=history;
    return block;
}
}
