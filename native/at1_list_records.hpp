#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <span>
#include <utility>
#include <vector>

namespace at1::source_ui {
// Valid only during the current EE observation. Each span covers the live row
// count, including off-screen rows that can invalidate a pending action.
struct ListRecordView {
    using Bytes = std::span<const std::uint8_t>;
    Bytes ids, flags, eligibility, customization;

    int id(unsigned index) const {
        return ids[index * 2] | (unsigned(ids[index * 2 + 1]) << 8);
    }
    bool valid_dimensions() const {
        return ids.size() % 2 == 0 && ids.size() / 2 == flags.size() &&
               (eligibility.empty() || eligibility.size() == ids.size());
    }
    bool valid() const {
        if (!valid_dimensions()) return false;
        for (unsigned i = 0; i < flags.size(); ++i) {
            if (id(i) >= 566) return false;
            if (eligibility.empty()) {
                if (flags[i] > 3) return false; // Shop
            } else {
                const bool enabled = eligibility[i * 2] || eligibility[i * 2 + 1];
                if (flags[i] != (enabled ? 3 : 1)) return false; // Items and Recipe
            }
        }
        return true;
    }
    auto parts() const { return std::array{ids, flags, eligibility, customization}; }
    std::size_t size() const { return ids.size() + flags.size() + eligibility.size() + customization.size(); }
};

// A displayed list owns the exact bytes seen at draw time. A redraw with the
// same records can share them even when the selection or geometry changes.
class ListRecords {
public:
    bool matches(const ListRecordView &view) const {
        if (!data_) return view.size() == 0;
        if (!view.valid_dimensions()) return false;
        if (data_->count != view.flags.size() || data_->has_eligibility != (!view.eligibility.empty()) ||
            data_->bytes.size() != view.size()) return false;
        const auto *at = data_->bytes.data();
        for (auto part : view.parts()) {
            if (part.empty()) continue;
            if (std::memcmp(at, part.data(), part.size())) return false;
            at += part.size();
        }
        return true;
    }
    bool retain(const ListRecordView &view) {
        if (view.size() == 0) {
            data_.reset();
            return true;
        }
        if (matches(view)) return true;
        if (!view.valid()) return false;
        try {
            auto copy = std::make_shared<Data>();
            copy->count = view.flags.size();
            copy->has_eligibility = !view.eligibility.empty();
            copy->bytes.reserve(view.size());
            for (auto part : view.parts()) {
                if (!part.empty()) copy->bytes.insert(copy->bytes.end(), part.begin(), part.end());
            }
            data_ = std::move(copy);
            return true;
        } catch (const std::bad_alloc &) {
            return false;
        }
    }
    bool operator==(const ListRecords &other) const {
        return data_ == other.data_ || (data_ && other.data_ && *data_ == *other.data_);
    }

private:
    struct Data {
        std::vector<std::uint8_t> bytes;
        std::size_t count{};
        bool has_eligibility{};
        bool operator==(const Data &) const = default;
    };
    std::shared_ptr<const Data> data_;
};
} // namespace at1::source_ui
