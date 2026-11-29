"""Focused exact-retail target body/selector/commit consumer. CPU only, no game/GPU."""
from __future__ import annotations
import ast
import hashlib
import importlib.util
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import unittest

P = Path(__file__).resolve().parents[1]
RUNTIME = P / 'upstream/runtime'
PRIVATE = Path(os.environ.get('AT1_PRIVATE_ROOT', '/home/xipong/agent-work-main/builds/ArTonelicoNative/private'))
G = PRIVATE/'generated/retail-2f0a3fe2-text-ascii'
ELF = PRIVATE/'retail-files/SLPS_256.04'
sys.path.insert(0, str(P/'tools'))
import instrument_battle_pointer_units as ins

TARGET = r'''
constexpr unsigned T=B+bp::target_offset,E1=A+35904,E2=A+71808,CTX=0x600000,PACKET=0x610000;
void target_build(Cpu&,unsigned,unsigned);void target_setter(Cpu&,unsigned,unsigned);
void target_input(Cpu&,unsigned,unsigned);void target_accept(Cpu&,unsigned,unsigned);
void actor_body(Cpu&,unsigned,unsigned);void sprite_body(Cpu&,unsigned,unsigned);
void sprite_render(Cpu&,unsigned,unsigned);
void target_query(Cpu&,unsigned,unsigned);void target_commit(Cpu&,unsigned,unsigned);
void clear_lists(Cpu&,unsigned,unsigned);void clear_cache(Cpu&,unsigned,unsigned);
void list_build(Cpu&,unsigned,unsigned);void eligible(Cpu&,unsigned,unsigned);
void iterate(Cpu&,unsigned,unsigned);void actor_index(Cpu&,unsigned,unsigned);void actor_lookup(Cpu&,unsigned,unsigned);
void committed_iterator(Cpu&,unsigned,unsigned);
struct AttackReceipt {};
bool target_click=false, poison_body_packet=false;unsigned body_captures=0;
void float_at(unsigned p,float v){st32(p,std::bit_cast<unsigned>(v));}
void identity(unsigned p){for(unsigned i=0;i<16;++i)float_at(p+i*4,i%5==0?1.f:0.f);}
void call_target(Cpu &c,void(*fn)(Cpu&,unsigned,unsigned),unsigned a0,unsigned a1=0){
 c={};c.budget=1000000;c.r[4].w[0]=a0;c.r[5].w[0]=a1;c.r[29].w[0]=SP;c.r[31].w[0]=0x77777770;
 fn(c,0,0);check(c.pc==0x77777770,"target original continuation");
}
void target_fixture(){
 fixture();st16(A+598,0);st16(A+606,0);st16(B+0x1a8000+6340,0);st16(B+0x1a8000+6342,0);
 st16(B+0x1a8000+6304,3);
 for(unsigned a:{E1,E2}){
  st32(a+32,1);st32(a+36,a==E1?201:202);st8(a+8,1);st8(a+35817,1);st8(a+35792,1);st8(a+35793,1);
  float_at(a+512,a==E1?100.f:300.f);float_at(a+520,a==E1?0.f:1.f);
 }
 Cpu c{};call_target(c,target_build,T,0);call_target(c,target_setter,T,201);
 check(ld16(T+84)==2&&ld16(T+86)==2&&ld16(T+4)==201&&ld16(T+6)==202&&ld16(T+44)==202,"original native Z/X list order, not slot ordinal");
 live={B,A,2,bp::Stage::target,true};body_captures=0;
}
void render_target(unsigned actor=E2,bool capture=true,unsigned output=0x620000,bool rectangle=false){
 check(bridge.begin_draw(ram(),live,10,{0,0,640,448,7}),"target draw state");
 // One admitted native multipart sprite descriptor. Original sprite arithmetic,
 // native projection, packet allocation/copy and actual body consumer all execute.
 std::memset(g_ram+0x500000,0,0x600);
 const unsigned d=actor+28080;
 float_at(actor+12,1);float_at(actor+16,1);float_at(actor+20,1);float_at(actor+24,1);
 st64(actor+28064+184,1ull<<48);st8(actor+28064+135,1);
 st32(d+8,0x500000);st8(d+119,128);st8(d+131,1);st16(d+124,0);st16(d+126,0);
 st16(d+52,0);st32(0xadeae0,0xffffffffu);st16(0xadeaf0,0);
 st32(0x500004,0x500100);st32(0x50000c,0x500200);st32(0x500010,0x500300);
 st16(0x500100,0);st16(0x500106,128);st16(0x500108,128);st8(0x500200,1);st32(0x500300,0x500400);
 st16(0x50040c,64);st16(0x50040e,96);st16(0x500418,4096);st16(0x50041a,4096);
 identity(CTX+144);identity(actor+30064);float_at(CTX+144+48,1728+300);float_at(CTX+144+52,1824+100);
 st32(CTX,PACKET);st32(CTX+1156,rectangle);st32(PACKET,output);st32(PACKET+48,0);
 Cpu c{};c.budget=1000000;c.r[4].w[0]=CTX;c.r[5].w[0]=actor;c.r[29].w[0]=SP;c.r[31].w[0]=0x77777770;
 c.vu0.vf[0].f[3]=1;
 if(capture) actor_body(c,0,0);
 check(!capture || c.pc==0x77777770,"original body draw continuation");
 const bool done=bridge.finish_draw(ram(),live,snapshot);
 check(done==capture,"missing body must not reuse prior snapshot");
 if(capture)check(snapshot.body_count==1&&snapshot.bodies[0].ordinal==1&&body_captures==1,"native target quad tied to visible enemy ordinal");
}
bp::Action target_handle(bp::EventKind kind,double x=320,double y=140){
 st32(SP-8,0x1cf874);
 return bridge.activate({kind,x,y,snapshot.frame,7},snapshot,live,ram(),{0x1e2704,T,SP-48},env);
}
void focus_target(Cpu &c,bp::Action action){
 check(action.setter_pc==0x1e268c&&action.ring==T&&action.target_id==202&&action.ordinal==1,"target action identity");
 const auto saved=c;c.r[4].sd[0]=T;c.r[5].sd[0]=action.target_id;c.r[31].sd[0]=0x77777774;
 const auto budget=c.budget;target_setter(c,0,0);check(c.pc==0x77777774&&budget>c.budget&&budget-c.budget<=ps2::kernel::battle_target_pointer_setter_budget,"original target setter charges bounded budget");
 const auto charged=c.budget;c=saved;c.budget=charged;
}
void target_observe(Cpu &c,bp::Seam seam){
 if(seam==bp::Seam::body_enter){bridge.body_enter(ram(),{0x1d573c,c.r[5].w[0],c.r[29].w[0]});return;}
 if(seam==bp::Seam::body_renderer){bridge.body_enter(ram(),{0x1db800,c.r[5].w[0],c.r[29].w[0]});return;}
 if(seam==bp::Seam::body_drawn){
  if(poison_body_packet){st32(c.r[12].w[0]+44,0);st32(c.r[16].w[0],0);}
  if(bridge.body_draw(ram(),{c.r[29].w[0],c.r[20].w[0],c.r[19].w[0]}))++body_captures;
  return;
 }
 if(seam==bp::Seam::before_target_selector&&target_click){
  target_click=false;
  const bp::Update u{0x1e2704,c.r[4].w[0],c.r[29].w[0]};
  const auto e=bp::Event{bp::EventKind::primary_down,320,140,snapshot.frame,7};
  const auto action=bridge.activate(e,snapshot,live,ram(),u,env);
  check(action.kind==bp::ActionKind::confirm,"target activate");focus_target(c,action);return;
 }
 observe(c,seam);
}
unsigned target_pressed(Cpu &c,unsigned original){
 if(live.stage==bp::Stage::command)return pressed(c,original);
 return bridge.pressed_read(ram(),live,{0x1e2710,c.r[4].w[0],c.r[29].w[0],c.r[31].w[0]},env,original);
}
void target_evaluate(unsigned pad=0){
 st32(0xadea30,pad);Cpu c{};c.budget=100000;c.r[4].w[0]=B;c.r[29].w[0]=SP;c.r[31].w[0]=0x1cf874;
 target_accept(c,0,0);check(c.pc==0x1cf874,"original target evaluator caller");
 check(ld32(0xadea30)==pad&&ld32(0xadea28)==0,"target confirm is not global pad pulse");
}
int main(int argc,char**argv){try{
 check(argc==2,"ELF");std::ifstream file(argv[1],std::ios::binary);std::vector<char> elf((std::istreambuf_iterator<char>(file)),{});
 check(elf.size()==9974324,"ELF size");std::memcpy(g_ram+0x100000,elf.data()+0x1000,9938616);
 bp::set_hooks({target_observe,target_pressed,nullptr,nullptr,nullptr,nullptr,
                [](const Cpu &body){bridge.body_projected(ram(),body);}});
 // Reuse prior Attack producer and ORIGINAL consumer, then actual target list,
 // body projection, original target setter, operand, and target command commit.
 fixture();draw();click_pending=true;accept();check(ld16(A+598)==0,"Attack original consumer");
 Cpu c{};c.budget=1000000;c.r[4].w[0]=A;c.r[29].w[0]=SP;c.r[31].w[0]=0x77777770;attack_native(c,0,0);check(native_stage==6,"Attack native target request");
 target_fixture();poison_body_packet=true;render_target();poison_body_packet=false;target_click=true;target_evaluate();
 check(ld16(T)==1&&ld16(T+2)==0&&ld16(T+104)==1&&ld16(T+88)==202,"original target confirm committed clicked enemy, not old201");
 call_target(c,committed_iterator,T,0x500500);check(c.r[2].w[0]==E2&&ld32(0x500500)==1,"original execution target iterator consumes exact committed enemy");
 // Execute the original normal-Attack dispatch and consumer until its native
 // command receipt is written. Later animation/HP/GPU work is NOT simulated.
 st8(A+35793,1);bool receipt=false;
 try{call_target(c,execute_attack,B);}catch(const AttackReceipt&){receipt=true;}
 check(receipt&&ld16(A+600)==99&&ld16(A+604)==0&&ld16(T+88)==202,
       "original normal Attack consumer receipt (resource99, actor77, target202)");
 target_fixture();poison_body_packet=true;render_target(E2,true,0x620000,true);poison_body_packet=false;
 target_click=true;target_evaluate();
 check(ld16(T+88)==202&&ld16(T+104)==1,"native two-corner hit drives the original selector without packet evidence");
 target_fixture();render_target();target_evaluate(0x2000);check(ld16(T+88)==201,"native keyboard/controller retains its own target");
 target_fixture();render_target();target_evaluate(0x4000);check(ld16(T+104)==0,"native cancel does not commit");
 for(int guard=0;guard<10;++guard){
  target_fixture();render_target();auto before=std::vector<unsigned char>(g_ram,g_ram+kRamSize);
  if(guard==0)env.now=13;
  if(guard==1)env.viewport_revision=8;
  if(guard==2)env.focused=false;
  if(guard==3)env.exclusive=false;
  if(guard==4)++live.generation;
  if(guard==5)st32(E2+36,203);
  if(guard==6)st8(E2+35793,0);
  if(guard==7)st16(B+0x1a8000+6340,4);
  if(guard==8)st32(0xadea28,0x20);
  if(guard==9)st32(0x863dd0,B+16);
  st32(SP-8,0x1cf874);before.assign(g_ram,g_ram+kRamSize);check(target_handle(bp::EventKind::primary_down).kind==bp::ActionKind::none,"unsafe target context refused");
  check(std::equal(before.begin(),before.end(),g_ram),"target refusal wrote RAM");
 }
 target_fixture();render_target();target_handle(bp::EventKind::primary_down);bridge.cancel();
 check(target_handle(bp::EventKind::primary_up).kind==bp::ActionKind::none,"button release is not another activation");
 target_fixture();render_target();env.now=12;
 auto action=target_handle(bp::EventKind::primary_down);check(action.kind==bp::ActionKind::confirm,"target age2 admitted");
 c={};c.budget=1000;focus_target(c,action);
 st32(SP-8,0x1cf874);check(bridge.pressed_read(ram(),live,{0x1e2710,T,SP-64,0x1d14f8},env,0)==0x2000,"target exact single operand");
 check(bridge.pressed_read(ram(),live,{0x1e2710,T,SP-64,0x1d14f8},env,0)==0,"target no double confirm");
 target_fixture();render_target();action=target_handle(bp::EventKind::primary_down);
 c={};c.budget=1000;focus_target(c,action);st32(E2+36,203);
 check(bridge.pressed_read(ram(),live,{0x1e2710,T,SP-64,0x1d14f8},env,0)==0,"post-setter native target drift refuses operand");
 target_fixture();render_target();action=target_handle(bp::EventKind::primary_down);
 c={};c.budget=1000;focus_target(c,action);
 check(bridge.pressed_read(ram(),live,{0x1e2710,T,SP-64,0x1d14fc},env,0)==0,"foreign target selector caller refused");
 target_fixture();render_target();render_target(E2,false);
 // The real original actor/sprite producer supports EE scratchpad packets too.
 // RAM-only admission must not lose an otherwise certified target surface.
 target_fixture();render_target(E2,true,kScratchpadBase+0x100);
 target_fixture();render_target(E2,true,kScratchpadBase+kScratchpadSize-176);
 target_fixture();render_target(E2,true,kRamSize-176);
 for(unsigned n:{112u,176u}){
  check(bp::sprite_packet_memory(ram(),{g_spr,kScratchpadSize},kRamSize-n,n).data()==g_ram+kRamSize-n,"exact RAM end admitted");
  check(bp::sprite_packet_memory(ram(),{g_spr,kScratchpadSize},kScratchpadBase+kScratchpadSize-n,n).data()==g_spr+kScratchpadSize-n,"exact SPR end admitted");
  check(bp::sprite_packet_memory(ram(),{g_spr,kScratchpadSize},kScratchpadBase+kScratchpadSize-n+1,n).empty(),"SPR crossing refused");
  check(bp::sprite_packet_memory(ram(),{g_spr,kScratchpadSize},kRamSize-n+1,n).empty(),"RAM crossing refused");
  check(bp::sprite_packet_memory(ram(),{},kScratchpadBase,n).empty(),"missing SPR refused");
  check(bp::sprite_packet_memory(ram(),{g_spr,n-1},kScratchpadBase,n).empty(),"short SPR refused");
  for(unsigned p:{0u,0x1f800000u,0x80000000u,0xfffffff0u})
   check(bp::sprite_packet_memory(ram(),{g_spr,kScratchpadSize},p,n).empty(),"unknown/zero/wrapping domain refused");
 }
 check(bp::sprite_packet_memory(ram(),{g_spr,kScratchpadSize},0x620000,128).empty(),"unknown packet shape refused");
 std::cout<<"original Attack -> native body geometry -> native target setter/confirm/commit -> original normal-Attack command receipt PASS; RAM/SPR producer and packet boundaries PASS\n";return 0;
 }catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
'''


def build_source():
    spec = importlib.util.spec_from_file_location('command_fixture', P/'tests/test_native_battle_pointer.py')
    f = importlib.util.module_from_spec(spec); spec.loader.exec_module(f)
    tree = ast.parse((P/'tests/test_native_battle_pointer.py').read_text())
    method = next(n for n in ast.walk(tree) if isinstance(n, ast.FunctionDef) and n.name == 'test_transformed_native_chain')
    values = {n.targets[0].id: n.value for n in method.body if isinstance(n, ast.Assign) and isinstance(n.targets[0], ast.Name)}
    source = {n: ins.transform_unit(n, (G/n).read_text()) for n in ins.UNIT_SHA256}
    u7,u6e,ub,u34 = [source[n] for n in ['unit_0007.cpp','unit_006E.cpp','unit_000B.cpp','unit_0034.cpp']]
    u37 = (G/'unit_0037.cpp').read_text(); u0f = (G/'unit_000F.cpp').read_text()
    assert hashlib.sha256(u37.encode()).hexdigest() == 'c38d595c157d2da945a30fccd6aa1144b95d3313b3d2f19e318032c1be9e837d'
    assert hashlib.sha256(u0f.encode()).hexdigest() == '1906c1a609a5072574c26a225e2b30d93f13a4026809f4ebe65bd25c52229e85'
    part,wrap = f.part,f.wrap
    attack = part(u37,0x1dfd28,0x1dfdc0)+part(u37,0x1dffa4,0x1dffac)
    attack,count = re.subn(r'\{ const std::uint32_t t = c\.r\[15\]\.w\[0\];  c\.pc = t; if \(t - .*?return dispatch\(c, 0u, depth\); \}',
                         'if(c.r[15].w[0]!=0x1dfd88)throw std::runtime_error("foreign Attack branch");goto L_001DFD88;',attack)
    assert count == 1
    bodies = eval(compile(ast.Expression(values['bodies']), '<command bodies>', 'eval'), {}, locals())
    headers = ast.literal_eval(values['headers'])
    headers = re.sub(r'void unit_0038\([^\n]+\n', '', headers)
    headers = headers.replace('if(e==337){', 'if(e==433){iterate(c,0,d);return;}if(e==425){actor_index(c,0,d);return;}if(e==429){actor_lookup(c,0,d);return;}if(e==337){')
    headers = headers.replace('void unit_0034(Cpu &c,unsigned e,unsigned d)', 'void unit_0034(Cpu &c,unsigned e,unsigned d)')
    # Remove old kind callback only; dispatch new original target closures below.
    headers = headers.replace('if(e==139){', 'if(e==288){c.pc=c.r[31].w[0];return;}if(e==139){')
    headers = headers.replace('if(e==337){', 'if(e==323||e==258){c.pc=c.r[31].w[0];return;}if(e==337){')
    headers = headers.replace('if(e!=430)', 'if(e==429||e==447){c.pc=c.r[31].w[0];return;}if(e!=430)')
    headers += r'''
void unit_0038(Cpu &c,unsigned e,unsigned d){
 switch(e){case 304:set32(c.r[2],0);c.pc=c.r[31].w[0];return; // weapon descriptor boundary, normal single enemy
 case 222:clear_all(c,0,d);return;
 case 225:clear_lists(c,0,d);return;case 228:clear_cache(c,0,d);return;
 case 254:list_build(c,0,d);return;case 319:target_setter(c,0,d);return;
 case 295:committed_first(c,0,d);return;case 5:set32(c.r[2],150);c.pc=c.r[31].w[0];return;
 case 322:target_input(c,0,d);return;case 272:target_query(c,0,d);return;case 294:target_commit(c,0,d);return;
 default:throw std::runtime_error("unselected target dependency");}}
void unit_0035(Cpu &c,unsigned e,unsigned d){
 if(e==202){eligible(c,0,d);return;}
 if(e==65||e==213||e==150||e==194||e==196){c.pc=c.r[31].w[0];return;} // shadow and non-body attachments boundary
 throw std::runtime_error("unselected actor render dependency");}
void unit_0036(Cpu &c,unsigned e,unsigned d){if(e==339){sprite_body(c,0,d);return;}throw std::runtime_error("unselected body dependency");}
void unit_0009(Cpu &c,unsigned e,unsigned d){if(e==198){sprite_gate(c,0,d);return;}if(e==200){sprite_render(c,0,d);return;}throw std::runtime_error("unselected sprite dependency");}
void unit_000A(Cpu &c,unsigned e,unsigned){
 if(e!=54)throw std::runtime_error("unselected projection dependency");
 at1_scene_lists::project_actor(c,at1_scene_lists::ActorProjectionEntry::begin);
}
void unit_0003(Cpu &c,unsigned e,unsigned){if(e!=231&&e!=92&&e!=209&&e!=249&&e!=175&&e!=227&&e!=225)throw std::runtime_error("unselected GS state boundary");c.pc=c.r[31].w[0];}
void unit_0001(Cpu&,unsigned,unsigned){throw std::runtime_error("unexpected packet flush");}
void unit_003B(Cpu&,unsigned,unsigned){throw std::runtime_error("unselected attachment");}
void unit_001F(Cpu&,unsigned,unsigned){throw std::runtime_error("unsupported alternate body renderer");}
void unit_0081(Cpu &c,unsigned e,unsigned){if(e==100){set32(c.r[2],0);c.pc=c.r[31].w[0];return;}throw std::runtime_error("unselected texture override");}
void unit_0044(Cpu &c,unsigned e,unsigned){if(e==290){set32(c.r[2],0);c.pc=c.r[31].w[0];return;}throw std::runtime_error("unselected target eligibility");}
void unit_00B2(Cpu&,unsigned,unsigned){throw std::runtime_error("unselected rotated sprite");}
void unit_006F(Cpu&,unsigned,unsigned){throw std::runtime_error("unselected item action");}
void unit_00B5(Cpu&,unsigned,unsigned){throw std::runtime_error("unselected counter chance");}
void unit_003C(Cpu &c,unsigned e,unsigned d){if(e==501){attack_consumer(c,0,d);return;}if(e==506){attack_receipt(c,0,d);return;}throw std::runtime_error("unselected attack consumer");}
'''
    # Existing unit0039 sound/counter boundary is sufficient until execution fixtures extend it.
    u38=source['unit_0038.cpp']; ua=source['unit_000A.cpp']; u35=source['unit_0035.cpp']; u36=source['unit_0036.cpp']
    u9=(G/'unit_0009.cpp').read_text()
    assert hashlib.sha256(u9.encode()).hexdigest() == '558487100037d16ad62720edff311d2019a7a3d303c5327199f9893178f27818'
    def join_units(body):
        # Exact cross-unit tail entries are replaced by intra-slice gotos. Every
        # unselected tail and missing label traps, including omitted fallthroughs.
        entries={4:'00128080',1:'00128000',26:'00128728',27:'00128740'}
        def sub(m):
            unit,entry=m.group(1),int(m.group(2))
            if unit=='000A' and entry in entries:return 'goto L_'+entries[entry]+';'
            return 'throw std::runtime_error("unselected native cross-unit tail '+unit+':'+str(entry)+'");'
        return re.sub(r'\[\[clang::musttail\]\] return unit_([0-9A-F]+)\(c, (\d+)u, depth\);',sub,body)
    sprite=join_units(part(u9,0x127abc,0x128000) if 'L_00128000:' in u9 else u9[u9.index('L_00127ABC:'):u9.index('\n}\n\n}',u9.index('L_00127ABC:'))])+'\n'+part(ua,0x128000,0x1287d8)
    # Stop at the actual next function 1287d8; no omitted fallthrough is executable.
    target_builder=part(u38,0x1e1b5c,0x1e1cf8)
    indirect=r'\{ const std::uint32_t t = c\.r\[15\]\.w\[0\];  c\.pc = t; if \(t - .*?return dispatch\(c, 0u, depth\); \}'
    target_builder,count=re.subn(indirect,'if(c.r[15].w[0]!=0x1e1bac)throw std::runtime_error("foreign target kind");goto L_001E1BAC;',target_builder)
    assert count==1
    u3c=(G/'unit_003C.cpp').read_text()
    assert hashlib.sha256(u3c.encode()).hexdigest() == 'a99d5909adbd71e143646845d69d20205a71460f7fed9ec521a670510d0f3776'
    data=ELF.read_bytes()
    assert int.from_bytes(data[0xa23e9c-0xff000:0xa23ea0-0xff000], 'little')==0x1e17c8
    execute=part(u38,0x1e15fc,0x1e1800)+part(u38,0x1e181c,0x1e1824)
    execute,count=re.subn(indirect,'if(c.r[15].w[0]!=0x1e17c8)throw std::runtime_error("foreign attack execute");goto L_001E17C8;',execute)
    assert count==1
    rows=[('execute_attack',execute),('attack_consumer',part(u3c,0x1f3b84,0x1f3c08)),
          ('attack_receipt',part(u3c,0x1f3c08,0x1f3c68)),('committed_first',part(u38,0x1e2468,0x1e2470)),
          ('target_build',target_builder),('target_setter',part(u38,0x1e268c,0x1e2704)),
          ('target_input',part(u38,0x1e2704,0x1e2988)),('target_accept',part(u34,0x1d14bc,0x1d15e8)),
          ('target_query',part(u38,0x1e2214,0x1e2228)),('target_commit',part(u38,0x1e2448,0x1e2468)),
          ('clear_all',part(u38,0x1e1a54,0x1e1a80)),('clear_lists',part(u38,0x1e1a80,0x1e1ae8)),('clear_cache',part(u38,0x1e1ae8,0x1e1b18)),
          ('list_build',part(u38,0x1e1cf8,0x1e2034)),('eligible',part(u35,0x1d632c,0x1d6628)),
          ('iterate',part(u34,0x1d3968,0x1d3ad4)),('actor_index',part(u34,0x1d3710,0x1d3778)),
          ('actor_lookup',part(u34,0x1d385c,0x1d38b0)),('actor_body',part(u35,0x1d573c,0x1d59e8)),
          ('sprite_body',part(u36,0x1db800,0x1db958)),('sprite_gate',part(u9,0x127a88,0x127abc)),('sprite_render',sprite),
          ('committed_iterator',part(u38,0x1e1b18,0x1e1b5c))]
    decls=''.join(f'void {name}(Cpu&,unsigned,unsigned);\n' for name,_ in rows)
    prefix=f.HARNESS[:f.HARNESS.index('int main(')]
    target=TARGET[:TARGET.index('int main(')]
    main=TARGET[TARGET.index('int main('):]
    return prefix+'\n#include <bit>\n#include "at1_scene_lists.hpp"\n'+decls+target+headers+bodies+''.join(wrap(name,body, 'check(c.r[18].w[0]==A&&c.r[22].w[0]==E2&&c.r[21].w[0]==99,"native attack command receipt identities");throw AttackReceipt{};\n' if name=='attack_receipt' else '') for name,body in rows)+main


class TargetTests(unittest.TestCase):
    def test_original_target_consumer(self):
        if not ELF.exists() or not G.exists():self.skipTest('private exact retail unavailable; NOT native/game PASS')
        out=Path(os.environ['AGENT_OUT_DIR']);ins.elf_binding(ELF)
        cxx=os.environ.get('CXX') or shutil.which('clang++')
        if not cxx:self.skipTest('existing Clang unavailable')
        source=out/'target-private.cpp';source.write_text(build_source());binary=out/'target-private'
        for cmd in [[cxx,'-std=c++20','-O1','-Wall','-Wextra','-Werror','-Wno-unused-label','-Wno-unused-parameter',
                     '-I'+str(P/'native'),'-I'+str(RUNTIME/'runtime/include'),'-I'+str(RUNTIME/'engine/include'),P/'native/at1_battle_pointer.cpp',source,'-o',binary],
                    [binary,ELF]]:
            result=subprocess.run(list(map(str,cmd)),capture_output=True,text=True,timeout=120)
            self.assertEqual(result.returncode,0,result.stdout+result.stderr)
            print(result.stdout,end='')

if __name__=='__main__':unittest.main(verbosity=2)
