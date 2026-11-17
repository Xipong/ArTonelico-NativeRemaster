// SPDX-License-Identifier: MIT
// Heap implementation from TheBozos/BozoEngine c4fadec01b475d95d0613fe6bf74a0d778da408d.
#include "bozo/libs/libraries.h"
namespace bozo::libs {
    void Heap::reset(uint32_t start, uint32_t end)
    {
        free_.clear();
        used_.clear();
        end_ = end;
        if (end > start)
            free_[start] = end - start;
    }

    uint32_t Heap::allocate(uint32_t bytes)
    {
        if (bytes > UINT32_MAX - 15u) return 0;
        uint32_t n = (bytes + 15u) & ~15u;
        if (n == 0)
            n = 16;
        for (auto it = free_.begin(); it != free_.end(); ++it)
            if (it->second >= n)
            {
                const uint32_t a = it->first, left = it->second - n;
                free_.erase(it);
                if (left)
                    free_[a + n] = left;
                used_[a] = n;
                return a;
            }
        return 0;
    }

    uint32_t Heap::largestFree() const
    {
        uint32_t n = 0;
        for (const auto &[start, size] : free_)
            n = std::max(n, size);
        return n;
    }

    uint32_t Heap::totalFree() const
    {
        uint64_t n = 0;
        for (const auto &[start, size] : free_)
            n += size;
        return uint32_t(std::min<uint64_t>(n, UINT32_MAX));
    }

    bool Heap::contains(uint32_t address,uint32_t bytes) const
    {
        for (const auto &[start,size] : used_)
            if (address >= start && uint64_t(address)-start <= size &&
                bytes <= uint64_t(size)-(uint64_t(address)-start)) return true;
        return false;
    }
    bool Heap::release(uint32_t address)
    {
        auto u = used_.find(address);
        if (u == used_.end())
            return false;
        uint32_t a = address, n = u->second;
        used_.erase(u);
        auto next = free_.lower_bound(a);
        if (next != free_.end() && next->first == a + n)
        {
            n += next->second;
            next = free_.erase(next);
        }
        if (next != free_.begin())
        {
            auto prev = std::prev(next);
            if (prev->first + prev->second == a)
            {
                prev->second += n;
                return true;
            }
        }
        free_[a] = n;
        return true;
    }

}
