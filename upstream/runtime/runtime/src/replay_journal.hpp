#pragma once

#include "payload_spool.hpp"
#include <array>
#include <optional>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <stdexcept>
#include <string>
#include <string_view>

namespace ps2::quick {

// Preserve v1 line order while a checkpoint waits for its immutable RAM slice.
// The temporary end record keeps its full input prefix replayable after a crash.
class ReplayJournal {
    struct Marker {
        std::uint64_t frame;
        std::size_t offset;
        std::fpos_t position{};
        bool written{};
    };
    std::deque<Marker> markers_;
    std::size_t written_markers_{};

    // A pipe cannot patch a previously emitted checkpoint. Beyond one
    // recording batch, keep both pad text and marker positions on disk.
    // Each record contains raw bytes followed by an optional checkpoint.
    class PipeTail {
        struct Segment {
            std::unique_ptr<std::FILE,int(*)(std::FILE*)> file{PayloadSpool::open_segment(),std::fclose};
            std::uint64_t unread{};
            bool consumed{};
            Segment() {
                if(!file)storage_error("create queued replay lines");
            }
        };
        std::deque<Segment> segments_;
        std::optional<std::uint64_t> first_;
        static void storage_error(const char *operation,int code=errno) {
            throw std::system_error(code ? code : EIO,std::generic_category(),operation);
        }
        static void store_record(Segment &segment,std::string_view text,std::optional<std::uint64_t> checkpoint) {
            if(text.empty() && !checkpoint)return;
            const std::array<std::uint64_t,3> header{text.size(),checkpoint.has_value(),checkpoint.value_or(0)};
            if(std::fwrite(header.data(),sizeof(header),1,segment.file.get())!=1 ||
               (!text.empty() && std::fwrite(text.data(),1,text.size(),segment.file.get())!=text.size()))
                storage_error("write queued replay lines");
            ++segment.unread;
        }
    public:
        void append(std::string_view text,const std::deque<Marker> &markers) {
            if(text.empty())return;
            // New text enters a second file once reading of the first has
            // begun. Releasing the consumed file bounds disk usage to the
            // backlog even if a producer always stays ahead of its reader.
            if(segments_.empty() || (segments_.size()==1 && segments_.front().consumed))
                segments_.emplace_back();
            auto &segment=segments_.back();
            std::size_t from=0;
            for(const auto &marker:markers) {
                store_record(segment,text.substr(from,marker.offset-from),marker.frame);
                from=text.find('\n',marker.offset)+1;
            }
            store_record(segment,text.substr(from),{});
            if(std::fflush(segment.file.get()))storage_error("flush queued replay lines");
        }
        bool publish_prefix(std::FILE *out) {
            std::array<char,8192> chunk;
            while(!first_ && !segments_.empty()) {
                auto &segment=segments_.front();
                auto *file=segment.file.get();
                if(!segment.consumed && std::fseek(file,0,SEEK_SET))storage_error("seek queued replay prefix");
                while(segment.unread && !first_) {
                    std::array<std::uint64_t,3> header;
                    if(std::fread(header.data(),sizeof(header),1,file)!=1)
                        storage_error("read queued replay marker",std::feof(file) ? EIO : errno);
                    for(auto remaining=header[0];remaining;) {
                        const auto count=std::size_t(std::min<std::uint64_t>(remaining,chunk.size()));
                        if(std::fread(chunk.data(),1,count,file)!=count)
                            storage_error("read queued replay lines",std::feof(file) ? EIO : errno);
                        if(std::fwrite(chunk.data(),1,count,out)!=count)return false;
                        remaining-=count;
                    }
                    if(header[1])first_=header[2];
                    --segment.unread;
                }
                segment.consumed=true;
                if(!segment.unread)segments_.pop_front();
            }
            return true;
        }
        bool complete(std::FILE *out,std::uint64_t frame,std::string_view line) {
            if(first_!=frame)throw std::logic_error("replay checkpoint out of order");
            if(std::fwrite(line.data(),1,line.size(),out)!=line.size())return false;
            first_.reset();
            return publish_prefix(out);
        }
        bool empty() const {return !first_ && segments_.empty();}
    };
    static constexpr std::size_t pipe_buffer_limit=64*1024;
    std::unique_ptr<PipeTail> pipe_;

public:
    std::string buffer;

    void checkpoint(std::uint64_t frame) {
        markers_.push_back({frame, buffer.size()});
        buffer += "e " + std::to_string(frame) + " --------\n";
    }

    bool complete(std::FILE *file, std::uint64_t frame, std::uint32_t hash) {
        char line[64];
        const auto size = static_cast<std::size_t>(std::snprintf(line, sizeof line, "h %llu %08x\n",
            static_cast<unsigned long long>(frame), static_cast<unsigned>(hash)));
        if(pipe_) {
            if(!pipe_->complete(file,frame,{line,size}))return false;
            if(pipe_->empty())pipe_.reset();
            return true;
        }
        if(markers_.empty() || markers_.front().frame!=frame)
            throw std::logic_error("replay checkpoint out of order");
        auto &marker = markers_.front();
        if (marker.written) {
            std::fpos_t tail{};
            // A short write still leaves an end record. Publish the checkpoint
            // tag only once all eight digits have reached the stream.
            line[0] = 'e';
            if (std::fgetpos(file, &tail) || std::fsetpos(file, &marker.position) ||
                std::fwrite(line, 1, size, file) != size || std::fsetpos(file, &marker.position) ||
                std::fputc('h', file) == EOF || std::fsetpos(file, &tail)) return false;
        } else {
            buffer.replace(marker.offset, size, line, size);
        }
        if(marker.written)--written_markers_;
        markers_.pop_front();
        return true;
    }

    bool flush(std::FILE *file,bool seekable=true) {
        if(!seekable && (pipe_ || !markers_.empty())) {
            if(!pipe_) {
                const auto prefix=markers_.front().offset;
                if(std::fwrite(buffer.data(),1,prefix,file)!=prefix || std::fflush(file))return false;
                if(prefix) {
                    buffer.erase(0,prefix);
                    for(auto &marker:markers_)marker.offset-=prefix;
                }
                if(buffer.size()<=pipe_buffer_limit)return true;
                pipe_=std::make_unique<PipeTail>();
            }
            pipe_->append(buffer,markers_);
            if(buffer.capacity()>pipe_buffer_limit)std::string{}.swap(buffer);
            else buffer.clear();
            markers_.clear();
            return pipe_->publish_prefix(file) && !std::fflush(file);
        }
        std::size_t from = 0;
        const auto write_until = [&](std::size_t end) {
            const auto size = end - from;
            const auto written = std::fwrite(buffer.data() + from, 1, size, file);
            from = end;
            return written == size;
        };
        while(written_markers_<markers_.size()) {
            auto &marker=markers_[written_markers_];
            if (!write_until(marker.offset) || std::fgetpos(file, &marker.position)) return false;
            marker.written = true;
            ++written_markers_;
        }
        if (!write_until(buffer.size()) || std::fflush(file)) return false;
        buffer.clear();
        return true;
    }
};

} // namespace ps2::quick
