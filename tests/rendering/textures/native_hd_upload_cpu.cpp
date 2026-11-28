// Production Consumer::upload and real GS address tables. The test is compiled
// with -fno-access-control so it can compare the actual shadow words/validity;
// no test accessor or alternate implementation is added to the runtime.
#define AT1_HD_HELPERS_ONLY
#include "../../native_hd_cpu.cpp"

namespace upload_test {
using namespace hdtest;
using at1::hd::Consumer;

void equivalent() {
    Consumer consumer(hd_locate);
    consumer.enable_original_tracking(true);
    std::vector<std::uint32_t> expected(Consumer::memory_words), valid(Consumer::memory_words);
    std::uint32_t seed=0x71559a;
    unsigned transfers=0;
    const auto exercise=[&](unsigned psm,unsigned bpp,unsigned lead,unsigned count,unsigned start=5) {
        const auto data=bytes((std::size_t(lead)+std::size_t(count)*bpp+7)/8,++seed);
        const std::uint32_t rec[11]={16383,10,psm,2043,2046,13,start,count,0,lead,bpp};
        consumer.upload(rec,data);
        for(unsigned pixel=0;pixel<count;++pixel) {
            // Independent bit-at-a-time oracle, including exact payload tails.
            const auto value=fake::bits(data.data(),std::size_t(lead)+std::size_t(pixel)*bpp,bpp);
            const auto p=rec[6]+pixel;
            auto loc=hd_locate(psm,rec[0],rec[1],(rec[3]+p%rec[5])&2047u,(rec[4]+p/rec[5])&2047u);
            loc.word&=Consumer::memory_words-1;
            const auto mask=loc.mask<<loc.shift;
            expected[loc.word]=(expected[loc.word]&~mask)|((value&loc.mask)<<loc.shift);
            valid[loc.word]|=mask;
        }
        // Compare after the whole transfer: packed formats can update several
        // lanes of one word, and wrapping source rows can alias earlier words.
        for(unsigned pixel=0;pixel<count;++pixel) {
            const auto p=rec[6]+pixel;
            const auto loc=hd_locate(psm,rec[0],rec[1],(rec[3]+p%rec[5])&2047u,(rec[4]+p/rec[5])&2047u);
            const auto word=loc.word&(Consumer::memory_words-1);
            check(consumer.memory_[word]==expected[word],"upload shadow word differs from bit oracle");
            check(consumer.valid_[word]==valid[word],"upload valid bitplanes differ");
        }
        const auto revision=consumer.revision_;
        consumer.upload(rec,data);
        check(consumer.revision_==revision,"unchanged upload changed content revision");
        ++transfers;
    };
    for(unsigned psm:{0u,1u,2u,10u,0x13u,0x14u,0x1bu,0x24u,0x2cu,0x30u,0x31u,0x32u,0x3au})
        for(unsigned bpp:{4u,8u,16u,24u,32u})
            for(unsigned lead=0;lead<8;++lead)
                for(unsigned count:{1u,3u,65u})exercise(psm,bpp,lead,count);
    // Preserve the complete existing accepted bit-count contract, not only
    // conventional GS widths; exercise a leading whole byte as well.
    for(unsigned bpp=1;bpp<=32;++bpp)
        for(unsigned lead=0;lead<8;++lead)exercise(0,bpp,64+lead,17);
    // Crossing the 32-bit transfer cursor must restart at logical (0,0),
    // even when the stride doesn't divide 2^32 and the byte cursor is unaligned.
    exercise(1,24,8,27,~0u-4);
    exercise(0x14,4,3,19,~0u);
    check(consumer.memory_==expected&&consumer.valid_==valid,"full upload shadow mismatch");
    for(unsigned page=0;page<Consumer::memory_words/Consumer::page_words;++page) {
        unsigned known=0,bits=0;
        for(unsigned at=page*Consumer::page_words;at<(page+1)*Consumer::page_words;++at) {
            known+=valid[at]!=0;bits|=valid[at];
        }
        check(consumer.known_words_[page]==known&&consumer.known_bits_[page]==bits,"upload page validity differs");
    }
    // Truncation must fail before any byte read or shadow write.
    const std::uint32_t truncated[11]={256,10,1,0,0,640,0,1,0,7,24};
    bool refused=false;try{consumer.upload(truncated,Bytes(3));}catch(const std::runtime_error&){refused=true;}
    check(refused&&consumer.memory_==expected&&consumer.valid_==valid,"truncated upload changed shadow");
    std::printf("NATIVE_HD_UPLOAD PASS transfers=%u checks=%d\n",transfers,fake::checks);
}

void benchmark(unsigned frames) {
    Consumer consumer(hd_locate);
    consumer.enable_original_tracking(true);
    std::array<Bytes,14> strips;
    for(unsigned i=0;i<strips.size();++i)strips[i]=bytes(640*32*3,179+i);
    const std::uint32_t rec[11]={0x3000,10,1,0,0,640,0,640*32,0,0,24};
    std::array<double,5> samples;
    for(auto &sample:samples) {
        for(const auto &strip:strips)consumer.upload(rec,strip);
        const auto begin=std::chrono::steady_clock::now();
        for(unsigned frame=0;frame<frames;++frame)
            for(const auto &strip:strips)consumer.upload(rec,strip);
        sample=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count()/frames;
    }
    std::sort(samples.begin(),samples.end());
    std::printf("{\"scenario\":\"14_CT24_640x32_uploads_same_address\",\"frames_per_sample\":%u,\"bytes_per_frame\":860160,\"median_ms_per_frame\":%.6f,\"samples_ms\":[%.6f,%.6f,%.6f,%.6f,%.6f]}\n",
        frames,samples[2],samples[0],samples[1],samples[2],samples[3],samples[4]);
}
}

int main(int argc,char **argv) {
    try {
        fake::init();
        if(argc==3&&std::string(argv[1])=="--bench") {
            const auto frames=std::stoul(argv[2]);
            if(!frames||frames>10000)return 2;
            upload_test::benchmark(unsigned(frames));
        } else if(argc==1)upload_test::equivalent();
        else return 2;
        return 0;
    }catch(const std::exception &error){std::fprintf(stderr,"%s\n",error.what());return 1;}
}
