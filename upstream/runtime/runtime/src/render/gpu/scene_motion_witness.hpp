#pragma once

#include "present_capture.hpp"
#include "at1/scene_motion.hpp"

namespace ps2::renderer::gpu {
// Optional one-shot readback of the exact three native targets. The caller
// puts the copies in the selected interior blit, then acknowledges only a
// successful SurfacePresent. Readback and file I/O wait until route shutdown.
class SceneMotionWitness {
public:
    explicit SceneMotionWitness(std::string_view range) noexcept {
        const auto sep=range.find(',');
        if (sep==range.npos) return;
        const auto parse=[](std::string_view s, std::uint64_t &n) {
            const auto result=std::from_chars(s.data(),s.data()+s.size(),n);
            return result.ec==std::errc{} && result.ptr==s.data()+s.size() && n;
        };
        if (!parse(range.substr(0,sep),first_) || !parse(range.substr(sep+1),last_) ||
            last_<=first_ || last_-first_>=4096) first_=last_=0;
    }
    bool requested(std::uint64_t before,std::uint64_t after) const noexcept {
        return first_ && !attempted_ && first_<=before && after<=last_ && after>before && after-before<=2;
    }
    bool encode(At1HalDevice device,At1HalEncoder encoder,const std::array<At1HalTexture,3> &textures,
                std::uint64_t max_buffer,std::uint64_t before,std::uint64_t after,unsigned ordinal,
                std::int64_t numerator,std::int64_t denominator,bool hud, bool held_hud=false) noexcept try {
        const bool held_world=after>before && after-before==2;
        const auto max_ordinal=held_world ? ::at1::scene_motion::max_interior_slots : ::at1::scene_motion::max_single_source_slots;
        if (!requested(before,after) || !device || !encoder || !ordinal || ordinal>max_ordinal ||
            (held_hud && (!held_world || !hud)) ||
            numerator<=0 || numerator>=denominator) return false;
        attempted_=true;
        if (!textures[0] || !textures[1] || !textures[2] || textures[0]==textures[1] ||
            textures[0]==textures[2] || textures[1]==textures[2]) return false;
        width_=at1HalTextureGetWidth(textures[0]); height_=at1HalTextureGetHeight(textures[0]);
        const auto format=at1HalTextureGetFormat(textures[0]);
        // 32 MiB per texture, less than 96 MiB total; no scaled substitute.
        const auto limit=std::min<std::uint64_t>(max_buffer,32ull<<20);
        for (const auto tex:textures) if (at1HalTextureGetWidth(tex)!=width_ ||
            at1HalTextureGetHeight(tex)!=height_ || at1HalTextureGetFormat(tex)!=format ||
            at1HalTextureGetSampleCount(tex)!=1 || !(at1HalTextureGetUsage(tex)&At1HalTextureUsage_CopySrc)) return false;
        const std::uint32_t identity[8]{width_,height_,0,0,0,width_,height_,0};
        const std::uint64_t tokens[]{before,before,after};
        // The launcher enters the explicit isolated user-data directory before
        // invoking the renderer. No caller-supplied output path or name.
        directory_=ps2::os::utf8(std::filesystem::current_path());
        for (unsigned i=0;i<3;++i) capture_[i].select_scene_texture(directory_,tokens[i],names_[i]);
        for (unsigned i=0;i<3;++i) {
            capture_[i].encode(device,encoder,textures[i],tokens[i],identity,limit);
            if (!capture_[i].pending()) { discard(); return false; }
        }
        device_=device; at1HalDeviceAddRef(device_);
        before_=before; after_=after; ordinal_=ordinal; numerator_=numerator; denominator_=denominator; hud_=hud; held_hud_=held_hud;
        return true;
    } catch (...) { discard(); return false; }
    void presented(At1HalStatus status,At1HalSubmissionIndex submission) noexcept {
        submission_=submission;shown_=device_ && submission && status==At1HalStatus_Success;
    }
    void finish(At1HalDevice current) noexcept try {
        if (!shown_ || !device_ || current!=device_) { discard(); return; }
        const auto directory=ps2::os::path(directory_);
        if (!ps2::os::path_without_links(directory)) { discard(); return; }
        for (auto &image:capture_) if (!image.complete(device_,submission_,true)) { discard(); return; }
        // Published last: absence of a complete receipt means no valid triple.
        if (auto *file=ps2::os::open(ps2::os::utf8(directory / "motion-witness.json"),"wbx")) {
            std::fprintf(file,"{\"format\":\"at1-motion-witness-v1\",\"left\":%llu,\"right\":%llu,"
                "\"slot\":%u,\"numerator\":%lld,\"denominator\":%lld,\"width\":%u,\"height\":%u,"
                "\"presented\":true,\"stage\":\"native-scene-before-window-hud\",\"window_hud\":\"%s\"}\n",
                static_cast<unsigned long long>(before_),static_cast<unsigned long long>(after_),ordinal_,
                static_cast<long long>(numerator_),static_cast<long long>(denominator_),width_,height_,
                held_hud_ ? "frozen-held" : hud_ ? "frozen-left" : "absent");
            std::fclose(file);
        }
        discard();
    } catch (...) { discard(); }
    ~SceneMotionWitness() { discard(); }
    SceneMotionWitness(const SceneMotionWitness &)=delete;
    SceneMotionWitness &operator=(const SceneMotionWitness &)=delete;
private:
    void discard() noexcept {
        for (auto &image:capture_) image.complete(device_,0,false);
        if (device_) at1HalDeviceRelease(device_);
        device_=nullptr; shown_=false;
    }
    static constexpr const char *names_[3]{"motion-left.ppm","motion-middle.ppm","motion-right.ppm"};
    std::string directory_;
    std::array<present_capture::Capture,3> capture_;
    At1HalDevice device_{};
    At1HalSubmissionIndex submission_{};
    std::uint64_t first_{},last_{},before_{},after_{};
    std::int64_t numerator_{},denominator_{};
    unsigned ordinal_{},width_{},height_{};
    bool attempted_{},shown_{},hud_{},held_hud_{};
};
} // namespace ps2::renderer::gpu
