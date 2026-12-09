#pragma once

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdint>
#include <limits>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <filesystem>
#include <io.h>
#include <process.h>
#include <share.h>
#include <sys/stat.h>
#endif

namespace ps2::payload {

inline std::FILE *open_segment() {
#ifdef _WIN32
    // The Windows CRT tmpfile() creates its file at the drive root.
    // Create exclusively in the user temp directory, delete on close.
    static std::atomic<unsigned long long> serial{};
    const auto directory=std::filesystem::temp_directory_path();
    for(;;) {
        const auto name=directory/(L"at1-payload-"+std::to_wstring(_getpid())+L"-"+
            std::to_wstring(serial.fetch_add(1,std::memory_order_relaxed))+L".tmp");
        int fd=-1;
        const auto error=_wsopen_s(&fd,name.c_str(),_O_CREAT|_O_EXCL|_O_BINARY|_O_RDWR|_O_TEMPORARY|
            _O_NOINHERIT,_SH_DENYRW,_S_IREAD|_S_IWRITE);
        if(error==EEXIST)continue;
        if(error)throw std::system_error(error,std::generic_category(),"create queued payload");
        auto *file=_fdopen(fd,"w+b");
        if(!file)_close(fd);
        return file;
    }
#else
    return std::tmpfile();
#endif
}

// The writer keeps a weak reference. A range retains only its own segment.
class SegmentWriter {
    using File = std::unique_ptr<std::FILE, int(*)(std::FILE *)>;
    struct Segment {
        File file{open_segment(),std::fclose};
        std::mutex cursor;
        long end{}; // single writer
    };
public:
    class Range {
        friend class SegmentWriter;
        std::shared_ptr<Segment> segment_;
        long offset_{};
        std::size_t bytes_{};
    public:
        explicit operator bool() const noexcept {return bool(segment_);}

        template<class T>
        void restore(std::vector<T> &values) const {
            static_assert(std::is_trivially_copyable_v<T>);
            if(!segment_)return;
            if(bytes_%sizeof(T))throw std::logic_error("invalid queued payload extent");
            values.resize(bytes_/sizeof(T));
            std::lock_guard lock(segment_->cursor);
            auto *file=segment_->file.get();
            std::clearerr(file);
            if(std::fseek(file,offset_,SEEK_SET) || std::fread(values.data(),1,bytes_,file)!=bytes_)
                throw std::system_error(errno ? errno : EIO,std::generic_category(),"read queued payload");
        }
    };

    explicit SegmentWriter(long bytes):limit_(bytes) {
        if(bytes<=0)throw std::invalid_argument("invalid payload segment size");
    }

    Range store(const void *data,std::size_t bytes) {
        if(bytes>std::numeric_limits<long>::max())throw std::length_error("payload exceeds segment offset range");
        auto segment=writing_.lock();
        std::unique_lock<std::mutex> lock;
        if(segment && bytes<=std::size_t(limit_-std::min(limit_,segment->end)))
            lock=std::unique_lock(segment->cursor,std::try_to_lock);
        if(!lock.owns_lock()) {
            segment=std::make_shared<Segment>();
            if(!segment->file)throw std::system_error(errno ? errno : EIO,std::generic_category(),"create queued payload");
            lock=std::unique_lock(segment->cursor);
            writing_=segment;
        }
        auto *file=segment->file.get();
        std::clearerr(file);
        if(std::fseek(file,segment->end,SEEK_SET) || std::fwrite(data,1,bytes,file)!=bytes ||
           std::fflush(file))throw std::system_error(errno ? errno : EIO,std::generic_category(),"store queued payload");
        Range range;
        range.segment_=std::move(segment);
        range.offset_=range.segment_->end;
        range.bytes_=bytes;
        range.segment_->end+=static_cast<long>(bytes);
        return range;
    }

private:
    const long limit_;
    std::weak_ptr<Segment> writing_;
};

} // namespace ps2::payload

namespace ps2 {

class PayloadSpool {
    struct Resident {std::atomic<std::size_t> bytes{};};
    const std::size_t resident_limit_;
    std::shared_ptr<Resident> resident_=std::make_shared<Resident>();
    payload::SegmentWriter writer_;

public:
    class Snapshot {
        friend class PayloadSpool;
        std::shared_ptr<Resident> resident_;
        payload::SegmentWriter::Range range_;
        std::size_t resident_bytes_{};
    public:
        Snapshot()=default;
        Snapshot(const Snapshot &)=delete;
        Snapshot &operator=(const Snapshot &)=delete;
        Snapshot(Snapshot &&)=default;
        Snapshot &operator=(Snapshot &&other) noexcept {
            Snapshot next(std::move(other));
            resident_.swap(next.resident_);
            std::swap(range_,next.range_);
            std::swap(resident_bytes_,next.resident_bytes_);
            return *this;
        }
        ~Snapshot() {
            if(resident_)resident_->bytes.fetch_sub(resident_bytes_,std::memory_order_relaxed);
        }
        template<class T>
        void restore(std::vector<T> &values) const {range_.restore(values);}
    };

    PayloadSpool(std::size_t resident_limit,long segment_bytes)
        :resident_limit_(resident_limit),writer_(segment_bytes) {
        if(!resident_limit)throw std::invalid_argument("invalid payload resident limit");
    }

    template<class T>
    Snapshot capture(std::vector<T> &values) {
        static_assert(std::is_trivially_copyable_v<T>);
        Snapshot result;
        if(values.empty())return result;
        const auto capacity=values.capacity()*sizeof(T);
        const auto resident=resident_->bytes.load(std::memory_order_relaxed);
        if(capacity<=resident_limit_-std::min(resident_limit_,resident)) {
            resident_->bytes.fetch_add(capacity,std::memory_order_relaxed);
            result.resident_=resident_;
            result.resident_bytes_=capacity;
            return result;
        }
        result.range_=writer_.store(values.data(),values.size()*sizeof(T));
        std::vector<T>{}.swap(values);
        return result;
    }
};

} // namespace ps2
