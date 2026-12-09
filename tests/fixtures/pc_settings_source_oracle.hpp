#pragma once
// Historical English expectations exercise all semantic states alongside the
// native RU/JP presentation. This reference is test-only, never guest storage.
#include "../../native/at1_pc_settings_model.hpp"
namespace pc_settings_source_oracle {
using namespace at1::pc_settings;
struct Page : at1::pc_settings::Page {
    std::array<std::string,row_count> rows;
    std::string title,note,entry;
};
inline Page build(const View &view,unsigned selected,bool waiting=false,bool root=false) {
    Page result;static_cast<at1::pc_settings::Page&>(result)=at1::pc_settings::build(view,selected,waiting,root);
    const auto line=[&](unsigned index) {
        std::u32string text;
        if(!caption(index,result,text,Locale::source))throw std::runtime_error("source reference missing");
        text.resize(std::min<std::size_t>(source_line_glyphs,text.size()));
        return std::string(text.begin(),text.end());
    };
    result.entry=line(row_count+2);
    if(!root) {
        result.title=line(0);result.note=line(row_count+1);
        for(unsigned i=0;i<row_count;++i)result.rows[i]=line(i+1);
    }
    return result;
}
}
