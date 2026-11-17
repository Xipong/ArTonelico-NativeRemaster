#pragma once
#include "native_lossless_stream.hpp"

namespace ps2::iop::native_music {
// Explicit control-only link AFTER the caller establishes transport ownership.
// Does not observe game memory, start a stream, mute original audio or claim SIF.
// All calls share the stream/session's serialized producer owner.
class GameMusicControl final {
public:
    enum class Control { Stop, Pause, Resume };
    enum class Result { Applied, Retry, NotMatched, LostSource };
    explicit GameMusicControl(LosslessStream &stream):stream_(stream){}
    GameMusicControl(const GameMusicControl &)=delete;
    GameMusicControl &operator=(const GameMusicControl &)=delete;
    bool bind(std::uint32_t game_handle,std::uint64_t game_epoch,TrackKey key) {
        // Do not silently replace an unresolved binding.
        if(bound_ || !game_handle || !game_epoch)return false;
        const auto id=stream_.source_identity();
        if(!id || id->key.archive!=key.archive || id->key.member!=key.member)return false;
        handle_=game_handle;epoch_=game_epoch;identity_=*id;bound_=true;return true;
    }
    void detach(){bound_=false;} // never stops somebody else's source
    Result apply(std::uint32_t game_handle,std::uint64_t game_epoch,Control control) {
        if(!bound_ || game_handle!=handle_ || game_epoch!=epoch_)return Result::NotMatched;
        const auto id=stream_.source_identity();
        if(!id || id->token!=identity_.token || id->catalog_revision!=identity_.catalog_revision ||
           id->key.archive!=identity_.key.archive || id->key.member!=identity_.key.member) {
            detach();return Result::LostSource;
        }
        switch(control) {
        case Control::Stop: stream_.stop();detach();return Result::Applied;
        case Control::Pause: case Control::Resume:
            if(stream_.set_paused(control==Control::Pause))return Result::Applied;
            // Retry retains the same binding and does not advance any event/cursor.
            // Caller must retain the event and preserve order, not drop it.
            if(!stream_.source_identity()){detach();return Result::LostSource;}
            return Result::Retry;
        }
        return Result::NotMatched;
    }
private:
    LosslessStream &stream_;
    LosslessStream::Identity identity_{};
    std::uint32_t handle_=0;
    std::uint64_t epoch_=0;
    bool bound_=false;
};
}
