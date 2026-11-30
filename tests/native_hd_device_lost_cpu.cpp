// Existing fake C API is reused; production callback and owner guards are intact.
#define main upload_fixture_main
#include "gpu_upload_batch_cpu.cpp"
#undef main
int main(int argc,char **argv) {
    using namespace ps2::gs::gpu;
    fake::check(argc==2,"guard operation required");
    At1HalStringView message{"synthetic device-loss diagnostic",AT1_HAL_STRLEN};
    on_device_lost(nullptr,At1HalDeviceLostReason_CallbackCancelled,message,nullptr);
    fake::check(!g_device_lost.load(),"cancelled callback marked terminal");
    on_device_lost(nullptr,At1HalDeviceLostReason_FailedCreation,message,nullptr);
    fake::check(!g_device_lost.load(),"failed candidate creation poisoned current device");
    on_device_lost(nullptr,At1HalDeviceLostReason_Unknown,message,nullptr);
    fake::check(g_device_lost.load(std::memory_order_acquire),"loss not published");
    fake::check(fake::submits==0 && fake::pictures.empty(),"unexpected CAPI work before loss guard");
    const std::string op(argv[1]);
    if(op=="submit") submit();
    else if(op=="configure") configure_surface();
    else if(op=="present") { DisplaySource s{};present(s,{42}); }
    else if(op=="redraw") present_again();
    else if(op=="worker") { post::Job j;post::run(j); }
    else if(op=="threaded") { auto &j=post::slot();j.enc=reinterpret_cast<At1HalEncoder>(11);post::go();post::drain(); }
    else fake::forbidden();
    return 99; // every owner must terminate rather than call a lost device
}
