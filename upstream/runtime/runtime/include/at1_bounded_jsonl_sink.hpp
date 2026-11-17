#pragma once
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

namespace at1::diagnostics {
// Native-only bounded sink. Source adapters supply the header and lazy row producer.
// Frame numbers are opaque values; this class does not know CPU/RAM/image clocks.
class BoundedJsonlSink {
    std::string path_, diagnostic_;
    std::uint64_t first_{}, last_{}, records_{}, limit_;
    std::FILE *file_{};
    bool enabled_{}, finished_{};
public:
    BoundedJsonlSink(const char *path,const char *interval,std::string_view diagnostic,
                     std::uint64_t limit):diagnostic_(diagnostic),limit_(limit) {
        if(!path||!*path)return;
        path_=path;
        if(interval){const std::string value(interval);const auto colon=value.find(':');
            if(colon!=std::string::npos){
                const auto a=std::from_chars(value.data(),value.data()+colon,first_);
                const auto b=std::from_chars(value.data()+colon+1,value.data()+value.size(),last_);
                enabled_=a.ec==std::errc{}&&a.ptr==value.data()+colon&&b.ec==std::errc{}&&b.ptr==value.data()+value.size()&&first_<=last_;
            }
        }
        if(!enabled_)std::fprintf(stderr,"[%s] disabled: explicit decimal first:last frame interval required\n",diagnostic_.c_str());
    }
    BoundedJsonlSink(const BoundedJsonlSink&)=delete;
    BoundedJsonlSink& operator=(const BoundedJsonlSink&)=delete;
    void close(const char *why) {
        if(file_){std::fprintf(file_,"{\"type\":\"end\",\"reason\":\"%s\",\"records\":%llu,\"coverage_complete\":false}\n",why,static_cast<unsigned long long>(records_));std::fclose(file_);file_=nullptr;}
        finished_=true;
    }
    ~BoundedJsonlSink(){close("process_exit");}
    template<class Header,class Row>
    void write(std::uint64_t now,Header &&header,Row &&make_row) {
        if(!enabled_||finished_||now<first_)return;
        if(now>last_){close("frame_interval_end");return;}
        if(!file_){
            file_=std::fopen(path_.c_str(),"wbx");
            if(!file_){std::fprintf(stderr,"[%s] disabled: cannot create exclusive output\n",diagnostic_.c_str());finished_=true;return;}
            std::setvbuf(file_,nullptr,_IOFBF,65536);
            header(file_,first_,last_,limit_);
        }
        const auto row=make_row(records_+1)+"\n";
        if(std::fwrite(row.data(),1,row.size(),file_)!=row.size()){std::fprintf(stderr,"[%s] output failure; diagnostic stopped\n",diagnostic_.c_str());close("output_failure");return;}
        if(++records_==limit_)close("record_limit");
    }
};
}
