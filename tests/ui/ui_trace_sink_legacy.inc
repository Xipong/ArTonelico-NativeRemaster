    struct Writer {
        std::string path;std::uint64_t first{},last{},records{};std::FILE *file{};bool enabled{},finished{};
        Writer() {
            const char *p=std::getenv("PS2_AT1_ART_TRACE");if(!p||!*p)return;path=p;
            const char *r=std::getenv("PS2_AT1_ART_TRACE_FRAMES");
            if(r){const std::string value(r);const auto colon=value.find(':');
                if(colon!=std::string::npos){
                    const auto a=std::from_chars(value.data(),value.data()+colon,first);
                    const auto b=std::from_chars(value.data()+colon+1,value.data()+value.size(),last);
                    enabled=a.ec==std::errc{}&&a.ptr==value.data()+colon&&b.ec==std::errc{}&&b.ptr==value.data()+value.size()&&first<=last;
                }
            }
            if(!enabled)std::fprintf(stderr,"[art-trace] disabled: explicit decimal first:last frame interval required\n");
        }
        void close(const char *why) {
            if(file){std::fprintf(file,"{\"type\":\"end\",\"reason\":\"%s\",\"records\":%llu,\"coverage_complete\":false}\n",why,static_cast<unsigned long long>(records));std::fclose(file);file=nullptr;}
            finished=true;
        }
        ~Writer(){close("process_exit");}
        void write(const Cpu &cpu,std::span<const std::uint8_t> bytes,std::uint64_t now,std::span<const std::uint8_t> scratch) {
            if(!enabled||finished||now<first)return;
            if(now>last){close("frame_interval_end");return;}
            if(!file){
                file=std::fopen(path.c_str(),"wbx");
                if(!file){std::fprintf(stderr,"[art-trace] disabled: cannot create exclusive output\n");finished=true;return;}
                std::setvbuf(file,nullptr,_IOFBF,65536);
                std::fprintf(file,"{\"type\":\"header\",\"format\":\"AT1_ART_TRACE01\",\"first\":%llu,\"last\":%llu,\"record_limit\":4096,\"frame_domain\":\"EE clock, not presented image\"}\n",static_cast<unsigned long long>(first),static_cast<unsigned long long>(last));
            }
            const auto row=art_trace_row(cpu,bytes,now,records+1,scratch)+"\n";
            if(std::fwrite(row.data(),1,row.size(),file)!=row.size()){std::fprintf(stderr,"[art-trace] output failure; diagnostic stopped\n");close("output_failure");return;}
            if(++records==4096)close("record_limit");
        }
    };
