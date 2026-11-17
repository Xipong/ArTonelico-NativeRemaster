// Include the actual implementation to observe its private stream adapter,
// without adding performance counters to the production public API.
#include "native_lossless_music.cpp"
#include <cassert>
#include <iostream>
struct CountedBuffer : std::stringbuf {
    unsigned seeks=0;
    explicit CountedBuffer(const std::string&s):std::stringbuf(s,std::ios::in){}
    pos_type seekoff(off_type off,std::ios::seekdir dir,std::ios::openmode mode) override {
        ++seeks;return std::stringbuf::seekoff(off,dir,mode);
    }
    pos_type seekpos(pos_type pos,std::ios::openmode mode) override {
        ++seeks;return std::stringbuf::seekpos(pos,mode);
    }
};
int main(){
    CountedBuffer buffer("abcdefghijklmnop");
    ps2::iop::native_music::Source source;
    static_cast<std::istream&>(source.file).rdbuf(&buffer);
    unsigned char out[8]{};
    assert(source.read(1,out,3)&&std::string(reinterpret_cast<char*>(out),3)=="bcd");
    assert(buffer.seeks==1);
    assert(source.read(4,out,4)&&std::string(reinterpret_cast<char*>(out),4)=="efgh");
    assert(source.read(8,out,4)&&std::string(reinterpret_cast<char*>(out),4)=="ijkl");
    assert(buffer.seeks==1); // no seek on either contiguous PCM request
    assert(source.read(2,out,4)&&std::string(reinterpret_cast<char*>(out),4)=="cdef");
    assert(buffer.seeks==2); // an actual loop/source-window jump
    assert(!source.read(15,out,4));assert(!source.next_read_offset);
    const auto before=buffer.seeks;
    assert(source.read(0,out,4)&&std::string(reinterpret_cast<char*>(out),4)=="abcd");
    assert(buffer.seeks==before+1); // failed stream state is cleared on recovery
    source.close();assert(!source.next_read_offset);
    const auto closed=buffer.seeks;assert(source.read(4,out,2));assert(buffer.seeks==closed+1);
    assert(!source.read(UINT64_MAX,out,1));assert(!source.next_read_offset);
    std::cout<<"native WAV contiguous buffering, jumps and failure recovery PASS\n";
}
