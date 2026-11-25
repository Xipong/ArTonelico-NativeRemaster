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

class Stream {
public:
    explicit Stream(bool saving) : saving_(saving) {}
    virtual ~Stream() = default;
    bool saving() const { return saving_; }
    bool loading() const { return !saving_; }
    void set_version(std::uint32_t v) { version_ = v; }
    std::uint32_t version() const { return version_; }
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

    std::uint32_t count(std::size_t n) {
        if (saving() && n > std::numeric_limits<std::uint32_t>::max())
            throw std::runtime_error("state container count overflow");
        std::uint32_t v = static_cast<std::uint32_t>(n);
        pod(v);
        return v;
    }

    void str(std::string &s) {
        const std::uint32_t n = count(s.size());
        if (loading()) { require_bytes(n); s.resize(n); }
        bytes(s.data(), n);
    }

    template <typename T>
    void vec(std::vector<T> &v) {
        static_assert(std::is_trivially_copyable_v<T>);
        const std::uint32_t n = count(v.size());
        if (loading()) { require_elements<T>(n); v.resize(n); }
        bytes(v.data(), static_cast<std::size_t>(n) * sizeof(T));
    }

    template <typename T, typename F>
    void vec(std::vector<T> &v, F each) {
        const std::uint32_t n = count(v.size());
        if (saving()) {
            for (T &item : v) each(item);
            return;
        }
        // Each callback owns a variable-size serialized record. Read before
        // admitting it instead of trusting an unverified allocation count.
        std::vector<T> restored;
        for (std::uint32_t i = 0; i < n; ++i) {
            T item{};
            each(item);
            restored.push_back(std::move(item));
        }
        v.swap(restored);
    }

    template <typename T>
    void deque(std::deque<T> &d) {
        static_assert(std::is_trivially_copyable_v<T>);
        const std::uint32_t n = count(d.size());
        if (loading()) { require_elements<T>(n); d.assign(n, T{}); }
        for (T &item : d) pod(item);
    }

    template <typename T, typename F>
    void deque(std::deque<T> &d, F each) {
        const std::uint32_t n = count(d.size());
        if (saving()) {
            for (T &item : d) each(item);
            return;
        }
        std::deque<T> restored;
        for (std::uint32_t i = 0; i < n; ++i) {
            T item{};
            each(item);
            restored.push_back(std::move(item));
        }
        d.swap(restored);
    }

    template <typename T>
    void set(std::set<T> &s) {
        static_assert(std::is_trivially_copyable_v<T>);
        const std::uint32_t n = count(s.size());
        if (saving()) {
            for (T item : s) pod(item);
            return;
        }
        s.clear();
        for (std::uint32_t i = 0; i < n; ++i) {
            T item{};
            pod(item);
            s.insert(item);
        }
    }

    template <typename K, typename V, typename F>
    void map(std::map<K, V> &m, F each) {
        static_assert(std::is_trivially_copyable_v<K>);
        const std::uint32_t n = count(m.size());
        if (saving()) {
            for (auto &[k, v] : m) {
                K key = k;
                pod(key);
                each(v);
            }
            return;
        }
        m.clear();
        for (std::uint32_t i = 0; i < n; ++i) {
            K key{};
            pod(key);
            each(m[key]);
        }
    }

    template <typename K, typename V>
    void map(std::map<K, V> &m) {
        map(m, [this](V &v) { pod(v); });
    }

    template <typename V, typename F>
    void string_map(std::map<std::string, V> &m, F each) {
        const std::uint32_t n = count(m.size());
        if (saving()) {
            for (auto &[k, v] : m) {
                std::string key = k;
                str(key);
                each(v);
            }
            return;
        }
        m.clear();
        for (std::uint32_t i = 0; i < n; ++i) {
            std::string key;
            str(key);
            each(m[key]);
        }
    }

protected:
    // Writer has no input bound. Reader checks this before any count-driven
    // allocation; the serialized count and payload format remain unchanged.
    virtual void require_bytes(std::size_t) const {}

private:
    template<class T> void require_elements(std::uint32_t n) const {
        if (n > std::numeric_limits<std::size_t>::max() / sizeof(T))
            throw std::runtime_error("state container size overflow");
        require_bytes(static_cast<std::size_t>(n) * sizeof(T));
    }
    bool saving_;
    std::uint32_t version_{};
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

private:
    void require_bytes(std::size_t size) const override {
        if (size > remaining_) throw std::runtime_error("state file is truncated");
    }
    const std::uint8_t *at_;
    std::size_t remaining_;
};

}
