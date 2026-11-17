#include "at1_presented_history.hpp"
#include <array>
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <iostream>
struct Image {std::uint64_t frame{},owner{},payload{};bool operator==(const Image&)const=default;};
struct Old {
 std::array<Image,3> records{};unsigned next{};
 void remember(Image x){records[next]=x;next=(next+1)%records.size();}
 void clear(){records={};next=0;}
 template<class P>const Image *find(P p)const{auto i=std::find_if(records.begin(),records.end(),p);return i==records.end()?nullptr:&*i;}
};
int main(){
 at1::input::PresentedHistory<Image,3> actual;Old old;
 auto same=[&](auto predicate){auto a=actual.find(predicate),b=old.find(predicate);assert(bool(a)==bool(b));if(a)assert(*a==*b);};
 std::uint32_t seed=0x5e7831;
 auto next=[&]{seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;return seed;};
 for(unsigned step=0;step<100000;++step){
  if(next()%9==0){actual.clear();old.clear();}
  else {Image i{next()%32,next()%7,step+1};actual.remember(i);old.remember(i);}
  const auto frame=next()%32,owner=next()%7;
  same([&](auto i){return i.frame&&i.frame==frame&&i.owner==owner;});
  same([&](auto i){return i.frame==frame;});same([](auto){return true;});
 }
 actual.clear();actual.remember({9,1,10});actual.remember({9,1,20});actual.remember({9,2,30});
 auto key=[](auto i){return i.frame==9&&i.owner==1;};assert(actual.find(key)->payload==10);
 actual.remember({9,1,40});assert(actual.find(key)->payload==40); // physical first, not newest policy
 actual.remember({9,1,50});assert(actual.find(key)->payload==40);
 assert(!actual.find([](auto i){return i.frame==99;}));
 actual.clear();assert(!actual.find([](auto i){return i.frame!=0;}));actual.remember({10,3,60});
 assert(actual.find([](auto){return true;})->payload==60); // reset insertion cursor
 at1::input::PresentedHistory<Image,1> single;single.remember({1,1,1});single.remember({2,2,2});assert(single.find([](auto){return true;})->payload==2);
 std::cout<<"presented history exact old physical-slot lookup/overwrite/clear policy PASS\n";
}
