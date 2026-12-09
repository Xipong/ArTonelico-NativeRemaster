int main(int argc,char **argv){try{
 check(argc==2,"ELF");std::ifstream file(argv[1],std::ios::binary);std::vector<char> elf((std::istreambuf_iterator<char>(file)),{});
 check(elf.size()==9974324,"ELF size");std::memcpy(g_ram+0x100000,elf.data()+0x1000,9938616);
 for(int selected=0;selected<8;++selected)for(int target=0;target<8;++target){
  if(selected==target)continue;category_setup(selected);auto before=g_cpu;const auto count=dispatch_count;
  check(kernel::select_items_category(g_cpu,R,target),"category original setter refused");
  check(dispatch_count==count+1&&g_cpu.budget<before.budget&&ld16(R+2556)==target,"original selector focus");
  before.budget=g_cpu.budget;before.r[2].sd[0]=target;
  check(!std::memcmp(&before,&g_cpu,sizeof before),"category full ABI/getter continuation");
  check(ld32(R+29432)==unsigned(selected)&&ld32(R+29436)==104,"category setter manufactured filtered list or Item ID");
 }
 for(int fault=0;fault<15;++fault){
  category_setup();unsigned owner=R;int target=1;auto *c=&g_cpu;Cpu copy=g_cpu;
  switch(fault){case 0:c=&copy;break;case 1:g_cpu.budget=191;break;case 2:g_cpu.r[31].w[0]=0x2c4ae4;break;
   case 3:g_cpu.r[2].sd[0]=1;break;case 4:g_cpu.r[4].w[0]+=4;break;case 5:st16(R,1);break;
   case 6:st32(R+1032,2);break;case 7:st8(R+1528+1,0);break;case 8:target=8;break;
   case 9:target=0;break;case 10:kernel::g_in_handler=true;break;case 11:pending_hw=1;break;
   case 12:g_cpu.r[28].w[0]=0;break;case 13:st32(0x11efbc,0);break;case 14:kernel::g_ee_thread={};break;}
  const auto saved=*c;auto memory=std::vector<std::uint8_t>(g_ram,g_ram+kRamSize);auto count=dispatch_count;
  check(!kernel::select_items_category(*c,owner,target),"unsafe category setter admitted");
  check(count==dispatch_count&&!std::memcmp(&saved,c,sizeof saved)&&std::equal(memory.begin(),memory.end(),g_ram),"category refusal mutated state");
  if(fault==13)std::memcpy(g_ram+0x11efbc,elf.data()+0x11efbc-0xff000,4);
 }
 for(unsigned mode=1;mode<=4;++mode){category_setup();dispatch_mode=mode;bool fatal=false;try{kernel::select_items_category(g_cpu,R,1);}catch(...){fatal=true;}check(fatal&&stopped&&kernel::g_recipe_call,"category partial call not fatal");}
 std::cout<<"Items category original setter:56ABI+15refusal+4fatal PASS\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
