#include "at1_host_input.hpp"
#include "at1_native_ui.hpp"
#ifdef _WIN32
// COFF resolves the guest prompt reader even in the keycap-only executable.
#include "../fixtures/ee_ram_only.hpp"
#endif
#include <cassert>
#include <iostream>
#include <map>

namespace ip = ps2::at1_input_prompts;
using at1_host_input::key_label;

int main() {
    unsigned tested=0, missing=0;
    std::map<std::vector<std::uint32_t>,std::string> seen;
    const auto test=[&](int input) {
        auto keys=keymap::defaults();
        std::vector<int> changed;
        assert(keymap::assign_input(keys,keymap::Triangle,input,changed));
        const auto saved=keymap::edited_file_text(keymap::default_file_text(),keys,changed);
        auto loaded=keymap::defaults();std::vector<std::string> problems;
        keymap::parse(saved,loaded,problems);
        assert(problems.empty()&&loaded.inputs[keymap::Triangle]==std::vector<int>{input});
        desktop_input::Snapshot down;down.set(input);
        assert(desktop_input::project_source_pad(desktop_input::resolve_actions(loaded,down))==0x1000);
        // Publish via the production host-to-native consumer. The actual
        // page-number icon and menu footer use the same bitmap painter.
        at1_host_input::publish(loaded);
        const auto label=ip::label(ip::snapshot(),3);
        auto image=ip::load_keyboard_page_icon();
        if(!image) {
            std::cerr<<"No PC icon for "<<keymap::input_name(input)<<" ("<<input<<")\n";
            ++missing;
        } else {
            assert(image->width==20&&image->height==22&&image->blocks.size()==440);
            assert(std::count(image->blocks.begin(),image->blocks.end(),0x80ffffffu)>0);
            std::vector<std::uint32_t> pixels(image->blocks.begin(),image->blocks.end());
            auto [it,inserted]=seen.emplace(std::move(pixels),label.text);
            // Two different physical keys should not advertise identical
            // visible controls (e.g. Application versus Menu).
            if(!inserted)std::cerr<<"Duplicate legend "<<label.text<<" vs "<<it->second<<"\n";
            assert(inserted);
        }
        // Confirm also drives the Russian title caption. It must not
        // silently advertise Start because a bound glyph was rejected.
        assert(keymap::assign_input(loaded,keymap::Circle,input,changed));
        at1_host_input::publish(loaded);
        const auto confirm=key_label(loaded,keymap::Circle);
        if(!ip::title_key(confirm.text)||ip::title_keyboard.load()!=ip::title_key(confirm.text)) {
            std::cerr<<"Title lost binding "<<keymap::input_name(input)<<"\n";
            ++missing;
        }
        ++tested;
    };
    for(int input=1;input<SDL_NUM_SCANCODES;++input)
        if(!keymap::is_reserved(input)&&*SDL_GetScancodeName(SDL_Scancode(input)))test(input);
    for(int input:{keymap::kMouseMiddle,keymap::kMouseX1,keymap::kMouseX2,keymap::kWheelUp,keymap::kWheelDown})
        test(input);
    std::cout<<"PC rebind via SDL -> keys.ini -> pad and native prompt: "<<tested
             <<" bindings, "<<missing<<" missing glyph/title publications"<<std::endl;
    assert(tested>=200&&missing==0);
}
