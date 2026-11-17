#include "../native/at1_texture_labels.cpp"
#include <cassert>
#include <iostream>
int main() {
    auto label=[](const std::string &text){
        return ps2::at1_texture_labels::utf8({reinterpret_cast<const std::uint8_t*>(text.data()),text.size()});
    };
    assert(label("Справка\nA Ёё")==U"Справка\nA Ёё");
    assert(label(std::string(120,'a')).size()==120);
    // Valid Unicode does not expand the authenticated label font repertoire.
    for(const auto &text:std::vector<std::string>{"日本語","😀","…","\xed\xa0\x80","\xc0\xaf","\xd0!",
            "\t","\nA","A\n","A\n\nB",std::string(121,'a'),std::string("A\0B",3)}) {
        bool refused=false;try{label(text);}catch(const std::runtime_error&){refused=true;}assert(refused);
    }
    std::cout<<"PASS actual native label UTF-8 decoder and existing font/control boundaries\n";
}
