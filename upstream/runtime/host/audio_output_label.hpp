#pragma once
#include "at1_settings_types.hpp"
#include "ps2/utf8.hpp"
#include "audio_output_device.hpp"

namespace ps2sound {
inline ps2::at1_system_menu::AudioOutputLabel output_choice_label(const std::vector<std::string>& choices,
                                                                  const std::string& exact) {
    ps2::at1_system_menu::AudioOutputLabel label;
    if(exact.empty())return label;
    if(!choices.empty()) {
        label.count=unsigned(choices.size()-1);
        const auto found=std::find(choices.begin()+1,choices.end(),exact);
        if(found!=choices.end())label.index=unsigned(found-choices.begin());
    }
    // Preserve Unicode scalars, never split UTF-8, and keep invisible control
    // characters from determining a label's extent. Missing atlas glyphs
    // fall back at paint time; the ordinal still distinguishes outputs.
    std::size_t n=0;
    for(std::size_t at=0;at<exact.size() && n+1<label.name.size();) {
        const auto scalar=::ps2::utf8::next(exact,at);
        at+=scalar.bytes;
        const auto cp=scalar.value;
        const bool printable=scalar.valid && cp>=32 && !(cp>=0x7f&&cp<=0x9f)
            && !(cp>=0x200b&&cp<=0x200f) && !(cp>=0x2028&&cp<=0x202e)
            && !(cp>=0x2060&&cp<=0x206f) && cp!=0xfeff;
        label.name[n++]=printable?cp:U'?';
    }
    return label;
}
} // namespace ps2sound
