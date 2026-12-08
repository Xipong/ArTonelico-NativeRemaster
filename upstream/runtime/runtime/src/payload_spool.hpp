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

namespace ps2 {

// An immutable publication owns its bytes. Keep a bounded working set;
// another distinct value can always be published while the consumer is
// stopped. The producer never takes a reader's file lock.
class PayloadSpool {
    struct Resident { std::atomic<std::size_t> bytes{}; };
public:
    static std::FILE *open_segment() {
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
private:
    struct Segment {
        std::unique_ptr<std::FILE,int(*)(std::FILE*)> file{open_segment(),std::fclose};
        std::mutex cursor;
        long end=0; // producer only, bounded within one segment
    };

    const std::size_t resident_limit_;
    const long segment_bytes_;
    std::shared_ptr<Resident> resident_=std::make_shared<Resident>();
    std::weak_ptr<Segment> writing_; // the last pending range closes the file

public:
    class Snapshot {
        friend class PayloadSpool;
        std::shared_ptr<Resident> resident_;
        std::shared_ptr<Segment> segment_;
        std::size_t bytes_{};
        long offset_{};
    public:
        Snapshot()=default;
        Snapshot(const Snapshot &)=delete;
        Snapshot &operator=(const Snapshot &)=delete;
        Snapshot(Snapshot &&)=default;
        Snapshot &operator=(Snapshot &&other) noexcept {
            Snapshot next(std::move(other));
            resident_.swap(next.resident_);
            segment_.swap(next.segment_);
            std::swap(bytes_,next.bytes_);
            std::swap(offset_,next.offset_);
            return *this;
        }
        ~Snapshot() {
            if(resident_)resident_->bytes.fetch_sub(bytes_,std::memory_order_relaxed);
        }
        std::size_t size() const noexcept {return bytes_;}
        bool spilled() const noexcept {return bool(segment_);}
        template<class T>
        void restore(std::vector<T> &values) const {
            static_assert(std::is_trivially_copyable_v<T>);
            if(!segment_)return;
            if(bytes_%sizeof(T))throw std::logic_error("invalid queued payload extent");
            values.resize(bytes_/sizeof(T));
            std::lock_guard lock(segment_->cursor);
            std::clearerr(segment_->file.get());
            if(std::fseek(segment_->file.get(),offset_,SEEK_SET) ||
               std::fread(values.data(),1,bytes_,segment_->file.get())!=bytes_)
                throw std::system_error(errno ? errno : EIO,std::generic_category(),"read queued payload");
        }
    };

    PayloadSpool(std::size_t resident_limit,long segment_bytes)
        :resident_limit_(resident_limit),segment_bytes_(segment_bytes) {
        if(!resident_limit || segment_bytes<=0)throw std::invalid_argument("invalid payload storage size");
    }
    std::size_t resident_bytes() const noexcept {return resident_->bytes.load(std::memory_order_relaxed);}

    template<class T,class Write>
    Snapshot capture(std::vector<T> &values,Write trace_write) {
        static_assert(std::is_trivially_copyable_v<T>);
        Snapshot result;
        if(values.empty())return result;
        const auto capacity=values.capacity()*sizeof(values[0]);
        if(capacity<=resident_limit_-std::min(resident_limit_,resident_bytes())) {
            resident_->bytes.fetch_add(capacity,std::memory_order_relaxed);
            result.resident_=resident_;
            result.bytes_=capacity;
            return result;
        }
        const auto bytes=values.size()*sizeof(values[0]);
        if(bytes>std::numeric_limits<long>::max())throw std::length_error("payload exceeds segment offset range");
        trace_write(bytes,[&] {
            auto segment=writing_.lock();
            std::unique_lock<std::mutex> lock;
            if(segment && bytes<=std::size_t(segment_bytes_-std::min(segment_bytes_,segment->end)))
                lock=std::unique_lock(segment->cursor,std::try_to_lock);
            if(!lock.owns_lock()) {
                segment=std::make_shared<Segment>();
                if(!segment->file)throw std::system_error(errno,std::generic_category(),"create queued payload");
                lock=std::unique_lock(segment->cursor);
                writing_=segment;
            }
            // Failure leaves the source intact and the preceding file ranges
            // readable. Empty/stale commands never need to read a range back.
            auto *file=segment->file.get();
            if(std::fseek(file,segment->end,SEEK_SET) || std::fwrite(values.data(),1,bytes,file)!=bytes ||
               std::fflush(file))throw std::system_error(errno ? errno : EIO,std::generic_category(),"store queued payload");
            result.offset_=segment->end;
            result.bytes_=bytes;
            segment->end+=static_cast<long>(bytes);
            result.segment_=std::move(segment);
        });
        std::vector<T>{}.swap(values);
        return result;
    }
};

} // namespace ps2
