#include "bozo/libs/libraries.h"
#include <cassert>
#include <vector>
int main(){
 using namespace bozo::libs;
 std::vector<uint8_t> ram(0x2000000); Libraries libs(ram.data(),ram.size()); Guest guest(ram.data(),ram.size());
 uint32_t value=0x12345678;guest.write(0x80000010,&value,4);assert(*guest.in(0x20000010,4)==0x78);
 auto& mem=libs.dispatcher()->runtime().memory;
 assert(!mem.hostPointer(0x1ffffff,2));assert(!mem.hostPointer(0xffffffff,8));assert(!mem.hostPointer(0x40000000,4));
 assert(mem.hostPointer(0xa0000010,4)==ram.data()+16);
 bool threw=false;try{guest.write(0x1ffffff,&value,4);}catch(const std::out_of_range&){threw=true;}assert(threw);
 assert(ram.back()==0);libs.setEeCycle(100);assert(libs.now(guest)==100);
 Heap heap;heap.reset(0x120000,0x180000);auto a=heap.allocate(17),b=heap.allocate(16);
 assert(a==0x120000&&b==a+32);assert(heap.contains(a+31,1));assert(!heap.contains(a+31,2));assert(!heap.allocate(0xffffffff));
 assert(!heap.release(a+1));assert(heap.release(a));assert(!heap.release(a));assert(heap.release(b));assert(heap.totalFree()==0x60000);assert(heap.largestFree()==0x60000);
}
