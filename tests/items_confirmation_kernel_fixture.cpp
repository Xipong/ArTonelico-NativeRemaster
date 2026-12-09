
void setup_confirmation(int selected){
 fixture();setup_cpu();const auto W=R+28224,S=W+28;
 st16(R,1);st16(R+2,1);st32(R+1032,2);st16(R+834,0);st32(R+36,0x2c514c);st32(R+436,0x2c5204);
 st32(W,0x417c30);st32(W+12,2);st8(W+1070,128);st32(W+1076,0x3f800000);
 st16(S+1024,2);st16(S+1026,1);st16(S+1028,0);st16(S+1030,selected);st16(S+1036,0x2700);st8(S,3);st8(S+1,3);
 g_cpu.r[4].sd[0]=W;g_cpu.r[16].sd[0]=R;g_cpu.r[29].sd[0]=R-176;g_cpu.r[31].sd[0]=0x2c5224;g_cpu.pc=0x2bec40;
 st32(R-176+16,0x13cd18);st32(R-176+64,0x2c4f90);st32(R-176+112,0x13cd18);st32(R-176+160,0x2c54b0);
}
int main(int argc,char**argv){try{
 std::ifstream f(argv[1],std::ios::binary);std::vector<char>b((std::istreambuf_iterator<char>(f)),{});check(b.size()==9974324,"ELF");std::memcpy(g_ram+0x100000,b.data()+0x1000,9938616);
 for(int selected=0;selected<2;++selected)for(int target=0;target<2;++target){
  setup_confirmation(selected);auto saved=g_cpu;const auto count=dispatch_count;
  check(kernel::select_items_confirmation(g_cpu,R,target),"confirmation setter refused");
  check(dispatch_count==count+unsigned(selected!=target)&&ld16(R+28224+28+1030)==target,"original confirmation focus");
  saved.budget=g_cpu.budget;check(!std::memcmp(&saved,&g_cpu,sizeof saved),"confirmation full ABI");check(ld32(R+29436)==104,"confirmation mutated ItemID");
 }
 for(int fault=0;fault<12;++fault){
  setup_confirmation(0);switch(fault){case 0:st32(R+1032,1);break;case 1:st16(R,0);break;case 2:st16(R+834,1);break;case 3:st32(R-112,0);break;
   case 4:g_cpu.r[29].w[0]+=16;break;case 5:g_cpu.r[31].w[0]=0;break;case 6:g_cpu.budget=191;break;case 7:st32(R+29300,0);break;case 8:st8(R+29294,0);break;
   case 9:g_cpu.r[16].w[0]=0;break;case 10:g_cpu.cop0[12]|=2;break;case 11:st8(R+28253,0);break;}
  auto saved=g_cpu;const auto count=dispatch_count;auto bytes=std::vector<std::uint8_t>(g_ram,g_ram+kRamSize);
  check(!kernel::select_items_confirmation(g_cpu,R,1),"unsafe confirmation setter accepted");check(!std::memcmp(&saved,&g_cpu,sizeof saved)&&count==dispatch_count&&std::equal(bytes.begin(),bytes.end(),g_ram),"refusal mutated state");
 }
 for(unsigned mode=1;mode<=4;++mode){setup_confirmation(0);dispatch_mode=mode;bool fatal=false;try{kernel::select_items_confirmation(g_cpu,R,1);}catch(...){fatal=true;}check(fatal&&stopped&&kernel::g_recipe_call,"partial confirmation setter not fatal");}
 std::cout<<"Items confirmation original vertical setter ABI+12guards+4fatal PASS\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
