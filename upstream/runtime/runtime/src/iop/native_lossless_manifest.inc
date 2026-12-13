// Bounded manifest helpers; private to the original catalog TU.
namespace {
// Bound the bytes actually read, not only a racy pre-open filesystem size.
// A Windows UTF-8 BOM is accepted only at the first header, never inside paths.
enum class ManifestLine { line, end, row_limit, total_limit, read_error };
ManifestLine manifest_line(std::istream& input,std::string& line,std::size_t& consumed) {
    line.clear();char ch;
    while(input.get(ch)) {
        if(++consumed>1024*1024)return ManifestLine::total_limit;
        if(ch=='\n')break;
        if(line.size()>=4097)return ManifestLine::row_limit;
        line.push_back(ch);
    }
    if(input.bad()||(input.fail()&&!input.eof()))return ManifestLine::read_error;
    if(input.eof()&&line.empty())return ManifestLine::end;
    if(!line.empty()&&line.back()=='\r')line.pop_back();
    return line.size()>4096?ManifestLine::row_limit:ManifestLine::line;
}
}
// Publish the complete catalog after all tracks have been validated.
bool LosslessMusicCatalog::load_manifest(const std::filesystem::path& manifest,std::string *error) {
    if(error)error->clear();
    std::size_t line_number=0;
    const auto fail=[&](const char *why){if(error)*error="line "+std::to_string(line_number)+": "+why;return false;};
    std::error_code ec;
    const auto bytes=std::filesystem::file_size(manifest,ec);
    if(ec||bytes>1024*1024)return fail("manifest inaccessible or larger than 1 MiB");
    auto root=std::filesystem::canonical(manifest,ec).parent_path();
    if(ec)return fail("manifest path cannot be resolved");
    std::ifstream input(manifest,std::ios::binary);
    std::string line;std::size_t consumed=0;
    auto status=manifest_line(input,line,consumed);
    if(status!=ManifestLine::line)return fail("manifest header is empty, unreadable or oversized");
    ++line_number;
    if(line.starts_with("\xef\xbb\xbf"))line.erase(0,3);
    if(line!="AT1_LOSSLESS_MUSIC_V3")return fail("expected AT1_LOSSLESS_MUSIC_V3 header (UTF-8, optional BOM)");
    LosslessMusicCatalog pending;
    std::size_t count=0;
    auto number=[](const std::string& text,auto& out) {
        const auto result=std::from_chars(text.data(),text.data()+text.size(),out);
        return result.ec==std::errc{}&&result.ptr==text.data()+text.size();
    };
    while((status=manifest_line(input,line,consumed))==ManifestLine::line) {
        ++line_number;
        if(line.size()>4096||line.find('\0')!=std::string::npos)return fail("row exceeds 4096 bytes or contains NUL");
        if(line.empty()||line[0]=='#')continue;
        if(++count>4096)return fail("manifest exceeds 4096 tracks");
        std::istringstream fields(line);
        std::string a,m,name,begin,end,source_begin,source_end,extra;
        if(!(fields>>a>>m>>std::quoted(name)>>begin>>end>>source_begin>>source_end)||(fields>>extra))
            return fail("expected archive member quoted-relative-path loop-begin loop-end source-begin source-end");
        std::optional<SourceWindow> window;
        if(source_begin!="-"||source_end!="-") {
            SourceWindow range{};
            if(!number(source_begin,range.begin)||!number(source_end,range.end))return fail("source window must be unsigned frame numbers or both dash markers");
            window=range;
        }
        TrackKey track{};
        if(!number(a,track.archive)||!number(m,track.member)||name.empty())return fail("invalid unsigned 32-bit track identity or empty path");
        if(!at1::utf8::valid(name))return fail("source path is not valid UTF-8");
        std::filesystem::path relative;
        try{relative=std::filesystem::path(std::u8string(name.begin(),name.end()));}catch(const std::exception&){return fail("source path is not valid UTF-8");}
        if(relative.is_absolute()||relative.has_root_name())return fail("source path must be relative");
        for(const auto& component:relative)if(component=="..")return fail("parent path traversal is forbidden");
        const auto resolved=std::filesystem::canonical(root/relative,ec);
        if(ec)return fail("source file is missing or inaccessible");
        auto rit=root.begin(),pit=resolved.begin();
        for(;rit!=root.end();++rit,++pit)if(pit==resolved.end()||*pit!=*rit)return fail("source resolves outside pack directory");
        std::optional<FrameLoop> loop;
        if(begin!="-"||end!="-") {
            FrameLoop range{};
            if(!number(begin,range.begin)||!number(end,range.end))return fail("loop points must both be unsigned frame numbers or both '-' ");
            loop=range;
        }
        if(pending.describe(track))return fail("duplicate archive/member identity");
        if(!pending.add(track,resolved,loop,window))return fail("invalid source, window or loop bounds; expected PCM16/24 stereo 48000-Hz WAV/FLAC");
    }
    if(status!=ManifestLine::end) {
        ++line_number;
        if(status==ManifestLine::row_limit)return fail("row exceeds 4096 bytes");
        if(status==ManifestLine::total_limit)return fail("manifest exceeds 1 MiB while reading");
        return fail("manifest read failed");
    }
    if(!count)return fail("manifest contains no tracks");
    impl_.swap(pending.impl_);return true;
}
