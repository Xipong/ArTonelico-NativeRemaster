#include "at1_published_lease.hpp"
#include <array>
#include <atomic>
#include <barrier>
#include <cstdlib>
#include <iostream>
#include <latch>
#include <thread>

static void check(bool result,const char *why) {
    if(!result) {std::cerr<<why<<'\n';std::exit(1);}
}

static void retained_observation() {
    ps2::PublishedLease<unsigned> channel,other;
    ps2::PublishedLease<unsigned>::Observer observer;
    check(channel.refresh(observer) && !observer.value(),"empty channel was not admitted");
    check(!channel.refresh(observer),"unchanged empty channel was republished");
    auto first=std::make_shared<const unsigned>(7);
    channel.publish(first);
    check(channel.refresh(observer) && observer.value()==first,"observer did not acquire the published owner");
    for(unsigned i=0;i<10000;++i)check(!channel.refresh(observer),"stable owner required another acquisition");
    const auto held=observer.value();
    for(unsigned i=0;i<512;++i) {
        channel.publish(std::make_shared<const unsigned>(i));
        check(channel.refresh(observer) && *observer.value()==i,"recycled slot hid a new publication");
    }
    check(*held==7,"observer refresh modified a prior lease");
    other.publish(std::make_shared<const unsigned>(41));
    check(other.refresh(observer) && *observer.value()==41,"observation crossed channel ownership");
    channel.publish(nullptr);
    check(channel.refresh(observer) && !observer.value(),"empty publication left the previous owner selected");
    std::weak_ptr<const unsigned> alias=first;
    channel.publish(std::shared_ptr<const unsigned>(first,nullptr));
    check(channel.refresh(observer) && !observer.value() && observer.value().use_count(),
          "observer discarded an owning null alias");
    check(!channel.refresh(observer),"owning null alias was confused with an empty channel");
    channel.publish(nullptr);
    check(channel.refresh(observer) && !observer.value().use_count(),"empty publication retained an alias");
    std::cout<<"unchanged_catalog_observations=10000 new_acquisitions=0\n";
}

static void concurrent_readers() {
    struct Value {
        std::atomic<unsigned> &retired;
        unsigned value,complement;
        Value(std::atomic<unsigned> &retired,unsigned value):retired(retired),value(value),complement(~value) {}
        ~Value(){retired.fetch_add(1,std::memory_order_relaxed);}
    };
    std::atomic<unsigned> retired{},errors{};
    ps2::PublishedLease<Value> channel;
    std::barrier start(6);
    std::array<std::thread,6> threads;
    for(unsigned n=0;n<threads.size();++n)threads[n]=std::thread([&,n] {
        ps2::PublishedLease<Value>::Observer observer;
        start.arrive_and_wait();
        for(unsigned i=0;i<5000;++i) {
            if(n<2)channel.publish(std::make_shared<const Value>(retired,5000*n+i));
            else if(n==2) {
                const auto value=channel.lease();
                if(value && value->value!=~value->complement)++errors;
            } else {
                channel.refresh(observer);
                const auto &value=observer.value();
                if(value && value->value!=~value->complement)++errors;
            }
        }
    });
    for(auto &thread:threads)thread.join();
    channel.publish(nullptr);
    check(!errors.load() && retired.load()==10000,"concurrent observation corrupted or retained a retired version");
}

static void moved_observation() {
    using Observer=ps2::PublishedLease<unsigned>::Observer;
    ps2::PublishedLease<unsigned> channel;
    const auto value=std::make_shared<const unsigned>(17);
    channel.publish(value);
    Observer original;
    check(channel.refresh(original),"original observer did not admit its publication");
    Observer moved(std::move(original));
    check(moved.value()==value && !channel.refresh(moved),"move construction lost the admitted publication");
    check(!original.value() && channel.refresh(original) && original.value()==value,
          "move construction left the empty source marked current");
    Observer assigned;
    assigned=std::move(moved);
    check(assigned.value()==value && !channel.refresh(assigned),"move assignment lost the admitted publication");
    check(!moved.value() && channel.refresh(moved) && moved.value()==value,
          "move assignment left the empty source marked current");
    auto *same=&assigned;
    assigned=std::move(*same);
    check(assigned.value()==value && !channel.refresh(assigned),"self move lost the admitted publication");
    channel.publish(nullptr);
    check(channel.refresh(original) && channel.refresh(moved) && channel.refresh(assigned) &&
          !original.value() && !moved.value() && !assigned.value(),"moved observers retained a retired publication");
}

static void stopped_destructor() {
    ps2::PublishedLease<unsigned> channel;
    ps2::PublishedLease<unsigned>::Observer observer;
    std::latch deleting(1),resume(1);
    channel.publish(std::shared_ptr<const unsigned>(new unsigned(7),[&](const unsigned *value) {
        deleting.count_down();resume.wait();delete value;
    }));
    channel.refresh(observer);
    channel.publish(std::make_shared<const unsigned>(8));
    std::thread reader([&]{channel.refresh(observer);});
    deleting.wait();
    for(unsigned i=9;i<100;++i) {
        channel.publish(std::make_shared<const unsigned>(i));
        check(*channel.lease()==i,"stopped old snapshot destruction blocked a new publication");
    }
    resume.count_down();reader.join();
    check(*observer.value()==8,"stopped refresh lost its selected immutable snapshot");
    check(channel.refresh(observer) && *observer.value()==99,"observer did not catch up after destruction resumed");
}

int main() {
    retained_observation();concurrent_readers();moved_observation();stopped_destructor();
    std::cout<<"PUBLISHED_LEASE PASS\n";
}
