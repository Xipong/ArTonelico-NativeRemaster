#include "replay_journal.hpp"

#include <cassert>
#include <fstream>
#include <iterator>

#ifdef AT1_TEST_PIPE_ERRORS
enum class Fault { none, create, write, read, flush };
static Fault fault;
static std::FILE *temporary;
extern "C" {
std::FILE *__real_tmpfile();
std::size_t __real_fwrite(const void *,std::size_t,std::size_t,std::FILE *);
std::size_t __real_fread(void *,std::size_t,std::size_t,std::FILE *);
int __real_fflush(std::FILE *);
std::FILE *__wrap_tmpfile() {
    if(fault==Fault::create) {errno=ENOSPC;return nullptr;}
    return temporary=__real_tmpfile();
}
std::size_t __wrap_fwrite(const void *data,std::size_t size,std::size_t count,std::FILE *file) {
    if(file==temporary && fault==Fault::write) {errno=ENOSPC;return 0;}
    return __real_fwrite(data,size,count,file);
}
std::size_t __wrap_fread(void *data,std::size_t size,std::size_t count,std::FILE *file) {
    if(file==temporary && fault==Fault::read) {errno=EIO;return 0;}
    return __real_fread(data,size,count,file);
}
int __wrap_fflush(std::FILE *file) {
    if(file==temporary && fault==Fault::flush) {errno=ENOSPC;return EOF;}
    return __real_fflush(file);
}
}

static void failed_storage(std::FILE *out) {
    for(auto failure:{Fault::create,Fault::write,Fault::flush,Fault::read}) {
        ps2::quick::ReplayJournal stalled;
        stalled.checkpoint(15);stalled.buffer.append(100'000,'p');
        temporary=nullptr;fault=failure;
        try {stalled.flush(out,false);assert(false);}
        catch(const std::system_error &error) {
            assert(error.code().value()==(failure==Fault::read ? EIO : ENOSPC));
        }
        fault=Fault::none;temporary=nullptr;
    }
}
#endif

int main(int argc, char **argv) {
    assert(argc == 2);
    auto *file = std::fopen(argv[1], "wb");
    assert(file);
    ps2::quick::ReplayJournal journal;
    const auto contents = [&] {
        std::ifstream in(argv[1], std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    journal.buffer = "p1 1 FFFF 128 128 128 128 0 0 1\n";
    journal.checkpoint(15);
    assert(journal.complete(file, 15, 0x10203040));
    journal.checkpoint(30);
    journal.buffer += "p2 31 FFFE 128 128 128 128 0 0 1\n";
    journal.checkpoint(45);
    journal.checkpoint(60);
    assert(journal.flush(file));
    const std::string head = "p1 1 FFFF 128 128 128 128 0 0 1\nh 15 10203040\n";
    const std::string pad = "p2 31 FFFE 128 128 128 128 0 0 1\n";
    assert(contents() == head + "e 30 --------\n" + pad + "e 45 --------\ne 60 --------\n");
    // A second periodic flush only appends, even if the oldest hash is still waiting.
    journal.checkpoint(75);
    assert(journal.flush(file));
    journal.checkpoint(90);
    assert(journal.complete(file, 30, 0xabcdef01));
    assert(journal.complete(file, 45, 0x98765432));
    assert(journal.complete(file, 60, 0x000abcde));
    assert(journal.complete(file, 75, 0x07070707));
    assert(journal.complete(file, 90, 0x12345678));
    journal.buffer += "e 91\n";
    assert(journal.flush(file));
    assert(std::fclose(file) == 0);
    assert(contents() == head + "h 30 abcdef01\n" + pad +
           "h 45 98765432\nh 60 000abcde\nh 75 07070707\nh 90 12345678\ne 91\n");
    file=std::fopen(argv[1],"wb");
    assert(file);
    journal.buffer="p1 1\n";
    journal.checkpoint(15);
    journal.buffer+="p2 16\n";
    journal.checkpoint(30);
    assert(journal.flush(file,false) && contents()=="p1 1\n");
    assert(journal.flush(file,false) && contents()=="p1 1\n");
    assert(journal.complete(file,15,0xabc));
    assert(journal.flush(file,false) && contents()=="p1 1\nh 15 00000abc\np2 16\n");
    assert(journal.complete(file,30,0xdef));
    assert(journal.flush(file,false) && std::fclose(file)==0);
    assert(contents()=="p1 1\nh 15 00000abc\np2 16\nh 30 00000def\n");

    // Hold the first hash across hundreds of flushes. Interleave new writes
    // with completions, exercise multiple disk generations and compare every
    // pad byte, including text resembling a provisional marker.
    file=std::fopen(argv[1],"wb");assert(file);
    journal.buffer="header\n";
    std::string expected="header\n";
    const std::string text="p1 raw\ne 37 --------\n"+std::string(319,'x')+"\n";
    unsigned next=1;
    const auto finish=[&](unsigned i) {
        assert(journal.complete(file,i,0xabc));
    };
    for(unsigned i=1;i<=2500;++i) {
        journal.checkpoint(i);journal.buffer+=text;
        expected+="h "+std::to_string(i)+" 00000abc\n"+text;
        if(i%9==0) {
            assert(journal.flush(file,false));
            assert(journal.buffer.size()<=64*1024);
        }
        if(i==900)assert(contents()=="header\n" && journal.buffer.empty());
        if(i>=901 && i<=1700)finish(next++);
    }
    while(next<=2500)finish(next++);
    journal.buffer+="e 2500\n";expected+="e 2500\n";
    assert(journal.flush(file,false) && std::fclose(file)==0);
    assert(contents()==expected);
#ifdef AT1_TEST_PIPE_ERRORS
    file=std::fopen(argv[1],"wb");assert(file);
    failed_storage(file);
    assert(std::fclose(file)==0);
#endif

}
