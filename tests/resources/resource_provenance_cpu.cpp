// Real package/session admission and immutable source material selection.
// This does not claim a retail GIF producer, GPU draw or pointer lineage.
#include "native_hd_fixture.hpp"
#include "at1_native_resources.hpp"
#include "ps2/memory.hpp"
#include <iostream>
#include "../fixtures/ee_ram_only.hpp"
using namespace ps2::at1_native_resources;
#include "source_provenance_cases.hpp"
namespace {
using namespace hdtest;
using Status=at1::hd::SourceMatch::Status;
at1::hd::Consumer consumer;
owned::Registry registry;
Bytes read(const std::filesystem::path &path) {
    std::ifstream f(path,std::ios::binary);
    check(bool(f),"missing package"); return {(std::istreambuf_iterator<char>(f)),{}};
}
std::uint32_t u16(const Bytes &b,std::size_t p) { return b.at(p)|(std::uint32_t(b.at(p+1))<<8); }
std::uint32_t u32(const Bytes &b,std::size_t p) { return u16(b,p)|(u16(b,p+2)<<16); }
Bytes guest_copy(Session &session,const at1::resources::SourceAsset &asset) {
    constexpr std::uint32_t name=0x200000,out=0x200100,sp=0x1800000,dest=0x1000000,caller=0x102000;
    const auto logical=asset.logical_name();
    std::memcpy(ps2::g_ram+name,logical.data(),logical.size());
    ps2::g_ram[name+logical.size()]=0;
    ps2::Cpu cpu{}; cpu.r[4].w[0]=name;cpu.r[5].w[0]=out;cpu.r[29].w[0]=sp;cpu.r[31].w[0]=caller;
    check(session.prepare(cpu)==asset.tim2.size(),"source loader prepare");
    cpu.r[29].w[0]-=kResourceLoader.frame_bytes;
    cpu.r[17].w[0]=name;cpu.r[18].w[0]=out;cpu.r[2].w[0]=dest;
    ps2::st32(cpu.r[29].w[0]+kResourceLoader.saved_caller_offset,caller);
    check(session.finish(cpu),"source loader finish");
    return {ps2::g_ram+dest,ps2::g_ram+dest+asset.tim2.size()};
}

struct Material {at1::hd::Request request;owned::Texture texture;};
Material publish(const Bytes &bytes,unsigned owner=1) {
    const auto header=u16(bytes,28),count=u32(bytes,24),clut=u32(bytes,20);
    const auto width=u16(bytes,36),height=u16(bytes,38);
    const auto tex0=std::uint64_t(u32(bytes,40))|(std::uint64_t(u32(bytes,44))<<32);
    check(header>=48 && 16u+header+count+clut==bytes.size(),"TIM2 source extent changed");
    const auto format=unsigned((tex0>>20)&63);
    Material result{{tex0,0x8000000080ull,0,false},{}};
    result.texture=image(registry,result.request,Bytes(bytes.begin()+16+header,bytes.begin()+16+header+count),owner);
    check(result.texture.width==width && result.texture.height==height,"TIM2 native extent differs from material view");
    if (clut) {
        const bool eight=format==PSMT8;
        const auto source=registry.upload({owner,1,0},{eight?16u:8u,eight?16u:2u,PSMCT32},
            std::span(bytes).subspan(16+header+count,clut));
        check(bool(source),"TIM2 palette source incomplete");
        result.texture.palette=registry.load_palette(*source,{{},0,eight?256u:16u,0,0,
            eight?owned::PaletteOrder::index8:owned::PaletteOrder::index4});
    }
    return result;
}
auto match(const Material &material) {return consumer.source_match_native(material.request,material.texture);}
auto lookup(const Material &material,std::string *key=nullptr) {
    return consumer.lookup_native(material.request,material.texture,key);
}
void bind() {consumer.bind_sources(at1::resources::source_catalog.lease());}
void source_override(const std::filesystem::path &directory,const Bytes &bytes,const Material &material,
                     const std::shared_ptr<const at1::resources::SourceCatalog> &catalog) {
    const auto source=match(material);check(source.asset,"missing source identity");
    const auto key="asset-"+source.asset->asset_id.substr(4);
    const auto payload=dds(u16(bytes,36),u16(bytes,38),1);
    const auto hd=directory/"hd",locale=directory/"locale",only=directory/"source-only",fixes=directory/"fixes";
    for (const auto &path:{hd,locale,only,fixes})std::filesystem::create_directories(path);
    save(fixes/(key+".dds"),payload);
    check(at1::hd::normalize_name(key+".DDS")==key && at1::hd::normalize_name(key+"0.dds").empty(),"source filename normalization changed");
    save(hd/"1-00000000.dds",payload);consumer.configure(hd.string());
    std::string filename;lookup(material,&filename);check(!filename.empty(),"source has no public filename key");
    save(hd/(filename+".dds"),payload);save(locale/(key+".dds"),payload);save(only/(key+".dds"),payload);
    consumer.configure(hd.string(),locale.string());auto selected=lookup(material);
    check(selected && selected->key==key && selected->source.layer==at1::hd::OverrideLayer::localization,
          "user filename key displaced source-key localization");
    save(locale/(key+".dds"),Bytes(128));consumer.configure(hd.string(),locale.string());
    check(!lookup(material) && consumer.stats().bad_dds==1,"corrupt source-key locale selected a lower layer");
    save(locale/(key+".dds"),payload);save(locale/(filename+".dds"),payload);
    consumer.configure(only.string(),locale.string());selected=lookup(material);
    check(selected && selected->key==filename && selected->source.layer==at1::hd::OverrideLayer::localization,
          "same-layer exact filename priority changed");
    consumer.configure(hd.string(),{},fixes.string());selected=lookup(material);
    check(selected && selected->source.layer==at1::hd::OverrideLayer::native_fix,"source-key native fix lost precedence");
    consumer.configure(only.string());selected=lookup(material);
    check(selected && selected->key==key && selected->source.layer==at1::hd::OverrideLayer::user_hd,"source-key replacement missing");
    auto relocated=material;relocated.request.tex0^=768ull|(7ull<<14)|(5120ull<<37);
    check(lookup(relocated)==selected && match(relocated).status==Status::unique_package_content,
          "source material selection used placement bits");
    auto duplicate=std::make_shared<at1::resources::SourceCatalog>(*catalog);
    duplicate->assets.push_back(*source.asset);duplicate->assets.back().asset_id="at1:"+std::string(64,'0');
    consumer.bind_sources(duplicate);
    check(!lookup(relocated) && match(relocated).status==Status::ambiguous,"ambiguous source used cached artwork");
    consumer.bind_sources(catalog);
    auto missing=material;missing.texture.images[0].reset();
    check(!lookup(missing),"missing image borrowed a source identity");
    if (material.texture.palette) {
        missing=material;missing.texture.palette.reset();
        check(!lookup(missing),"missing palette borrowed retained colors");
    }
    auto changed=bytes;changed[64]^=1;
    check(!lookup(publish(changed)),"changed original samples retained source-key artwork");
    consumer.reset();registry.clear();
    check(lookup(material)==selected,"source retirement/reset damaged a retained immutable material");
    consumer.configure("");
    std::cout<<"SOURCE_OVERRIDE PASS source_key="<<key<<" retained_owner=exact locale_priority=preserved\n";
}
void published_source_key(const std::filesystem::path &directory) {
    const auto &test=source_cases[0];Package package;Session session;std::string error;
    check(package.load(read(directory/test.file),error,test.binding),"publication fixture package invalid");
    check(session.configure(directory/test.file,kElfSha256,error,test.binding),"publication fixture session invalid");
    bind();consumer.configure("");
    const auto &asset=package.assets().front();const auto bytes=guest_copy(session,asset);
    const auto only=directory/"published-source-key";std::filesystem::create_directories(only);
    const auto key="asset-"+asset.asset_id.substr(4);save(only/(key+".dds"),dds(u16(bytes,36),u16(bytes,38),1));
    consumer.configure(only.string());const auto material=publish(bytes);const auto selected=lookup(material);
    check(selected && selected->key==key,"published catalog source key required a diagnostic observer");
    consumer.configure("");
    check(match(material).status==Status::unique_package_content,"no-pack source ownership lost identity");
    std::cout<<"SOURCE_PUBLICATION PASS checks="<<checks<<" trace=0\n";
}
void direct_color(const std::filesystem::path &directory) {
    const auto &test=source_cases[0];Package package;Session session;std::string error;
    check(package.load(read(directory/test.file),error,test.binding),"owned package load failed");
    const auto catalog=package.source_catalog();
    check(catalog && catalog->assets.size()==package.assets().size() &&
          catalog->assets.data()==package.assets().data(),"guest and graphics do not share the admitted inventory");
    check(package.source_catalog()==catalog,"source publication rebuilt the admitted inventory");
    const Package held=package;
    check(held.source_catalog()==catalog && held.assets().data()==package.assets().data(),
          "retained package copied the admitted inventory");
    check(session.configure(directory/test.file,kElfSha256,error,test.binding),"direct color session failed");bind();
    for (const auto &asset:package.assets()) {
        const auto bytes=guest_copy(session,asset);const auto format=unsigned((u32(bytes,40)>>20)&63);
        const auto key="asset-"+asset.asset_id.substr(4);
        const auto home=directory/("direct-"+std::to_string(format));
        const auto hd=home/"hd",locale=home/"locale",fixes=home/"fixes";
        for (const auto &path:{hd,locale,fixes}) {std::filesystem::create_directories(path);save(path/(key+".dds"),dds(u16(bytes,36),u16(bytes,38),1));}
        consumer.configure(hd.string(),locale.string(),fixes.string());const auto material=publish(bytes);
        check(match(material).status==Status::unique_package_content,"direct color material was not matched");
        std::string filename;auto selected=lookup(material,&filename);
        check((format==0)==!filename.empty(),"direct color intake invented an unsupported filename key");
        check(selected && selected->key==key && selected->source.layer==at1::hd::OverrideLayer::localization,
              "direct color source-key localization missing");
        const auto reads=consumer.stats().dds_read_bytes;
        const auto other_owner=publish(bytes,71);
        check(lookup(other_owner)==selected && consumer.stats().load==1 && consumer.stats().dds_read_bytes==reads,
              "same content from another owner reread DDS");
        if (format==2 || format==10) {
            auto remapped=bytes;const auto tex0=u32(bytes,40)^(8u<<20);
            for (unsigned i=0;i<4;++i)remapped[40+i]=std::uint8_t(tex0>>(i*8));
            check(lookup(publish(remapped,72))==selected,"CT16 storage representation changed logical source identity");
        }
        auto duplicate=std::make_shared<at1::resources::SourceCatalog>(*catalog);
        duplicate->assets.push_back(*match(material).asset);duplicate->assets.back().asset_id="at1:"+std::string(64,'0');
        consumer.bind_sources(duplicate);
        check(match(material).status==Status::ambiguous && !lookup(material),"ambiguous direct color reused artwork");bind();
        auto changed=bytes;changed.back()^=0x80;
        check(!lookup(publish(changed)),"changed direct color bits retained artwork");
        auto mip=material;mip.request.mipmapped=true;
        auto crop=material;crop.request.clamp=2ull|(1ull<<4)|(2ull<<14);
        check(!lookup(mip) && !lookup(crop),"source key bypassed crop/mip refusal");
        registry.clear();consumer.reset();
        check(lookup(material)==selected,"reset retired an immutable direct-color owner");
        save(locale/(key+".dds"),Bytes(128));consumer.configure(hd.string(),locale.string(),fixes.string());
        check(!lookup(material) && consumer.stats().bad_dds==1,"corrupt direct-color locale selected a lower layer");
        consumer.configure(hd.string(),{},fixes.string());selected=lookup(material);
        check(selected && selected->source.layer==at1::hd::OverrideLayer::native_fix,"direct-color native fix priority lost");
        consumer.configure(hd.string());selected=lookup(material);
        check(selected && selected->source.layer==at1::hd::OverrideLayer::user_hd,"direct-color user replacement missing");
        std::cout<<"DIRECT_COLOR psm="<<format<<" source_key=exact public_filename="<<(format==0?"supported":"unsupported")<<'\n';
    }
    const auto &first=catalog->assets.front();
    check(first.tim2.data()==package.payload(first.package_ordinal).data(),
          "catalog duplicated the immutable decoded package payload");
    auto bad=read(directory/test.file);bad.back()^=1;
    check(!package.load(std::move(bad),error,test.binding) && !package.ready() && !package.source_catalog(),
          "failed package admission retained a catalog");
    check(held.find(first.logical_name())==&first && held.payload(first.package_ordinal).data()==first.tim2.data(),
          "failed reload invalidated a retained guest or graphics record");
    check(package.load(read(directory/test.file),error,test.binding),"replacement package failed admission");
    check(package.source_catalog()!=catalog && package.assets().data()!=catalog->assets.data() &&
          held.source_catalog()==catalog && std::ranges::equal(package.payload(0),held.payload(0)),
          "successful reload mutated a retained package generation");
    std::cout<<"DIRECT_COLOR_SOURCE PASS checks="<<checks<<" gpu=NOT_RUN\n";
}
void cases(const std::filesystem::path &directory) {
    std::string error;
    for (const auto &test:source_cases) {
        const auto path=test.file[0]=='/'?std::filesystem::path(test.file):directory/test.file;
        Package package;check(package.load(read(path),error,test.binding),error.c_str());
        const auto catalog=package.source_catalog();
        check(catalog && catalog->assets.size()==package.assets().size(),"package source metadata missing");
        check(catalog->root_ordinal==test.binding.root_ordinal && catalog->root_sector==test.binding.root_sector &&
              catalog->member_table_offset==test.binding.member_table_offset,"catalog source coordinates changed");
        for (std::size_t i=0;i<catalog->assets.size();++i)
            check(catalog->assets[i].asset_id==test.ids[i] && catalog->assets[i].container==test.binding.root_name,
                  "C++ source identity differs from independently authored package coordinates");
        Session session;check(session.configure(path,kElfSha256,error,test.binding),"session source publication failed");
        bind();consumer.configure("");unsigned resolved=0,unknown=0;bool override_checked=false;
        for (const auto &asset:package.assets()) {
            const auto bytes=guest_copy(session,asset);const auto material=publish(bytes);const auto result=match(material);
            const bool supported=u16(bytes,30)==(bytes[35]==5?256u:bytes[35]==4?16u:0u);
            check(result.status==(supported?Status::unique_package_content:Status::unresolved),"wrong source content proof");
            if (!supported) {++unknown;continue;}
            ++resolved;check(result.asset && result.asset->asset_id==asset.asset_id,"wrong source identity");
            if (!override_checked) {source_override(directory/("replacement-"+std::to_string(test.binding.root_ordinal)),bytes,material,catalog);override_checked=true;}
            check(match(material).asset && match(material).asset->asset_id==result.asset->asset_id,
                  "catalog replacement changed immutable source identity");
            auto mip=material;mip.request.mipmapped=true;check(match(mip).status==Status::unresolved,"mip source inferred");
            auto crop=material;crop.request.clamp=2ull|(1ull<<4)|(2ull<<14);check(match(crop).status==Status::unresolved,"partial source inferred");
            auto duplicate=std::make_shared<at1::resources::SourceCatalog>(*catalog);
            duplicate->assets.push_back(*result.asset);duplicate->assets.back().asset_id="another-source";
            consumer.bind_sources(duplicate);check(match(material).status==Status::ambiguous,"duplicate content invented identity");consumer.bind_sources(catalog);
            auto missing=material;missing.texture.images[0].reset();check(match(missing).status==Status::unresolved,"missing source reused identity");
            if (material.texture.palette) {
                auto recolored=material;auto entries=recolored.texture.palette->entries;entries[0]^=0x01;
                recolored.texture.palette=registry.intern_palette(entries,recolored.texture.palette->valid);
                check(match(recolored).status==Status::unresolved && match(material).status==Status::unique_package_content,
                      "palette revision changed retained source identity");
            }
            registry.clear();consumer.reset();check(match(material).status==Status::unique_package_content,"reset invalidated retained source proof");
        }
        std::cout<<"SOURCE_PACKAGE "<<test.file<<" resolved="<<resolved<<" unsupported="<<unknown<<'\n';
        auto missing=test.binding;missing.root_name={};Package unbound;
        check(!unbound.load(read(path),error,missing) && !unbound.ready() && !unbound.source_catalog(),
              "accepted a package without source ancestry");
        check(!session.configure(path,"wrong-elf",error,test.binding) && !at1::resources::source_catalog.lease(),"failed session retained catalog");
    }
}
}
int main(int argc,char **argv) {
    try {
        check(argc==2 || argc==3,"fixture directory and optional mode required");
        if (argc==3) {
            const std::string_view mode=argv[2];
            if (mode=="--direct-color") direct_color(argv[1]);
            else if (mode=="--source-keys") published_source_key(argv[1]);
            else throw std::runtime_error("unknown fixture mode");
        } else {cases(argv[1]);std::cout<<"RESOURCE_PROVENANCE PASS checks="<<checks<<" gpu=NOT_RUN pointer_lineage=UNRESOLVED\n";}
        return 0;
    } catch (const std::exception &error) {std::cerr<<error.what()<<'\n';return 1;}
}
