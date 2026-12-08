#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace ps2::state {

inline constexpr std::uint32_t shared_surface_depth_version = 55;
inline constexpr std::uint32_t raster_surface_depth_version = 56;
inline constexpr std::uint32_t image_receipt_version = 57;
inline constexpr std::uint32_t projected_strip_version = 58;
inline constexpr std::uint32_t movie_read_clock_version = 59;
inline constexpr std::uint32_t archive_read_clock_version = 60;
inline constexpr std::uint32_t movie_source_request_version = 61;
inline constexpr std::uint32_t current_version = movie_source_request_version;

class Stream {
public:
    std::uint32_t format_version = current_version;
    explicit Stream(bool saving) : saving_(saving) {}
    virtual ~Stream() = default;
    bool saving() const { return saving_; }
    bool loading() const { return !saving_; }
    virtual void bytes(void *data, std::size_t size) = 0;

    template <typename T>
    void pod(T &v) {
        static_assert(std::is_trivially_copyable_v<T>);
        if constexpr (std::is_same_v<T, bool>) {
            static_assert(sizeof(bool) == sizeof(std::uint8_t));
            std::uint8_t encoded = saving() && v ? 1 : 0;
            bytes(&encoded, sizeof encoded);
            if (encoded > 1) throw std::runtime_error("invalid state boolean");
            if (loading()) v = encoded != 0;
        } else {
            bytes(&v, sizeof v);
        }
    }

    void size(std::size_t &v) {
        std::uint64_t wide = v;
        pod(wide);
        if (wide > std::numeric_limits<std::size_t>::max())
            throw std::runtime_error("state size does not fit this host");
        v = static_cast<std::size_t>(wide);
    }

    void tag(const char *name) {
        char text[8] = {};
        // Tags are fixed-width bytes, not C strings: retain zero padding and
        // all eight bytes of a long name without asking strncpy to terminate.
        for (std::size_t i = 0; i < sizeof text && name[i]; ++i) text[i] = name[i];
        char got[8];
        std::memcpy(got, text, sizeof got);
        bytes(got, sizeof got);
        if (loading() && std::memcmp(got, text, sizeof got) != 0) throw std::runtime_error(std::string("state section mismatch at ") + name);
    }

    std::uint32_t count(std::size_t n, std::uint32_t limit = UINT32_MAX) {
        if (saving() && n > std::numeric_limits<std::uint32_t>::max())
            throw std::runtime_error("state container count overflow");
        std::uint32_t v = static_cast<std::uint32_t>(n);
        pod(v);
        if (v > limit) throw std::runtime_error("state container count exceeds limit");
        return v;
    }

    void str(std::string &s, std::uint32_t limit = UINT32_MAX) {
        const std::uint32_t n = count(s.size(), limit);
        if (loading()) { require_bytes(n); s.resize(n); }
        bytes(s.data(), n);
    }

    template <typename T>
    void bounded_vec(std::vector<T> &v, std::uint32_t limit) {
        static_assert(std::is_trivially_copyable_v<T>);
        const std::uint32_t n = count(v.size(), limit);
        if (loading()) { require_elements<T>(n); v.resize(n); }
        bytes(v.data(), static_cast<std::size_t>(n) * sizeof(T));
    }

    template <typename T>
    void vec(std::vector<T> &v) { bounded_vec(v, UINT32_MAX); }

    template <typename T, typename F>
    void vec(std::vector<T> &v, F each) {
        sequence(v, count(v.size()), each);
    }

    template <typename T>
    void deque(std::deque<T> &d) {
        const auto n = count(d.size());
        if (loading()) require_elements<T>(n);
        sequence(d, n, [this](T &item) { pod(item); });
    }

    template <typename T, typename F>
    void deque(std::deque<T> &d, F each) {
        sequence(d, count(d.size()), each);
    }

    template <typename T>
    void set(std::set<T> &s) {
        static_assert(std::is_trivially_copyable_v<T>);
        const std::uint32_t n = count(s.size());
        if (saving()) {
            for (T item : s) pod(item);
            return;
        }
        require_elements<T>(n);
        std::set<T> restored;
        for (std::uint32_t i = 0; i < n; ++i) {
            T item{};
            pod(item);
            if (!restored.insert(item).second) throw std::runtime_error("duplicate state set item");
        }
        s.swap(restored);
    }

    // The old table remains available to owners that rebind host resources
    // while decoding. Publish the new table only after every key and value succeeds.
    template <typename K, typename V, typename F>
    void keyed_map(std::map<K, V> &m, F record, std::uint32_t limit = UINT32_MAX) {
        const std::uint32_t n = count(m.size(), limit);
        if (saving()) {
            for (auto &[k, value] : m) {
                K key = k;
                map_key(key);
                record(k, value);
            }
            return;
        }
        std::map<K, V> restored;
        for (std::uint32_t i = 0; i < n; ++i) {
            K key{};
            map_key(key);
            auto [it, inserted] = restored.try_emplace(std::move(key));
            if (!inserted) throw std::runtime_error("duplicate state map key");
            record(it->first, it->second);
        }
        m.swap(restored);
    }

    template <typename K, typename V, typename F>
    void map(std::map<K, V> &m, F each) {
        keyed_map(m, [&](const K &, V &value) { each(value); });
    }

    template <typename K, typename V>
    void map(std::map<K, V> &m) {
        map(m, [this](V &value) { pod(value); });
    }

protected:
    // Writer has no input bound. Reader checks this before any count-driven
    // allocation; the serialized count and payload format remain unchanged.
    virtual void require_bytes(std::size_t) const {}

private:
    void map_key(std::string &key) { str(key); }
    template<class K> void map_key(K &key) { pod(key); }

    template <typename Sequence, typename F>
    void sequence(Sequence &items, std::uint32_t n, F &&each) {
        if (saving()) {
            for (auto &item : items) each(item);
            return;
        }
        // Each record has its own wire length. Read it before allocating
        // container storage for it, and commit only the complete sequence.
        Sequence restored;
        for (std::uint32_t i = 0; i < n; ++i) {
            typename Sequence::value_type item{};
            each(item);
            restored.push_back(std::move(item));
        }
        items.swap(restored);
    }

    template<class T> void require_elements(std::uint32_t n) const {
        if (n > std::numeric_limits<std::size_t>::max() / sizeof(T))
            throw std::runtime_error("state container size overflow");
        require_bytes(static_cast<std::size_t>(n) * sizeof(T));
    }
    bool saving_;
};

class Writer : public Stream {
public:
    Writer() : Stream(true) {}
    void bytes(void *data, std::size_t size) override {
        if (!size) return;
        const auto *p = static_cast<const std::uint8_t *>(data);
        out.insert(out.end(), p, p + size);
    }
    std::vector<std::uint8_t> out;
};

class Reader : public Stream {
public:
    Reader(const std::uint8_t *data, std::size_t size) : Stream(false), at_(data), remaining_(size) {
        if (!data && size) throw std::runtime_error("state data is null");
    }
    void bytes(void *data, std::size_t size) override {
        if (!size) return;
        require_bytes(size);
        std::memcpy(data, at_, size);
        at_ += size;
        remaining_ -= size;
    }

    void require_end() const {
        if (remaining_) throw std::runtime_error("state file has trailing data");
    }

private:
    void require_bytes(std::size_t size) const override {
        if (size > remaining_) throw std::runtime_error("state file is truncated");
    }
    const std::uint8_t *at_;
    std::size_t remaining_;
};

}
