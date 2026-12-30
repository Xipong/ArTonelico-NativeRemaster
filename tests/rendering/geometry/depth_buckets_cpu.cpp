#include "ps2/visual_order.hpp"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <numeric>
#include <random>
#include <vector>

using Word=std::uint32_t;
void check(const std::vector<Word> &depth) {
    std::vector<Word> links(depth.size()), expected(depth.size()), actual;
    std::iota(expected.begin(),expected.end(),0u);
    std::sort(expected.begin(),expected.end(),[&](auto a,auto b) {
        return depth[a]==depth[b] ? a>b : depth[a]<depth[b];
    });
    ps2::visual_state::prepend_order<4096>(links,[&](auto i){return depth[i];},
        [&](auto i){actual.push_back(i);});
    assert(expected==actual);
    // Scratch contents from the previous call cannot affect bucket heads.
    actual.clear();
    ps2::visual_state::prepend_order<4096>(links,[&](auto i){return 4095u-depth[i];},
        [&](auto i){actual.push_back(i);});
    std::sort(expected.begin(),expected.end(),[&](auto a,auto b) {
        return depth[a]==depth[b] ? a>b : depth[a]>depth[b];
    });
    assert(expected==actual);
}
int main() {
    std::mt19937 rng(0x415431);
    check({});check({4095});check({0,4095,64,63,64,0,4095});
    for(const unsigned count:{2u,7u,32u,257u,4096u,20000u}) {
        std::vector<Word> keys(count);
        check(keys);
        std::iota(keys.begin(),keys.end(),0u);
        for(auto &key:keys)key&=4095u;
        check(keys);
        for(unsigned trial=0;trial<64;++trial) {
            for(auto &key:keys)key=rng()&((1u<<(trial%12+1))-1);
            check(keys);
        }
    }
    std::puts("Sparse depth bucket order PASS");
}
