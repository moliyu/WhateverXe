#include "kern_adls_hdmi_limit.hpp"
#include <cassert>
#include <cstdio>
#include <map>
#include <string>
#include <vector>
using mach_vm_address_t=uintptr_t;
struct Root {
 std::map<std::string,uint64_t> values;
 void setProperty(const char *key,bool value){values[key]=value;}
 void setProperty(const char *key,uint32_t value,unsigned){values[key]=value;}
} root;
struct IORegistryEntry {static Root *getRegistryRoot(){return &root;}};
bool requested=false;
bool checkKernelArgument(const char *key){assert(std::string(key)=="-wex-hdmi-clock600");return requested;}
struct Kext {size_t loadIndex=7;} kext;
struct KernelPatcher {
 struct LookupPatch {Kext *kext;const uint8_t *find,*replace;size_t size,count;};
 bool fail=false;size_t symbolOffset=ADLSHDMILimit::Function;unsigned solves=0,writes=0;
 template<class T>T solveSymbol(size_t index,const char *name,mach_vm_address_t address,size_t) {
  assert(index==7 && std::string(name)==ADLSHDMILimit::Symbol);++solves;return address+symbolOffset;
 }
 void clearError(){}
 void applyLookupPatch(LookupPatch *patch,uint8_t *site,size_t bytes) {
  ++writes;assert(patch->kext==&kext && patch->count==1 && bytes==patch->size+1);
  assert(!memcmp(site,patch->find,patch->size));if(!fail)memcpy(site,patch->replace,patch->size);
 }
};
struct XE {
 bool adlsDisplaySelected=true,adlsClockReady=true;
 Kext *currentFramebuffer=&kext;
 void processADLSHDMILimit(KernelPatcher &,size_t,mach_vm_address_t,size_t);
};
// FUNCTION
int main() {
 const size_t size=ADLSHDMILimit::Site+sizeof(ADLSHDMILimit::Find)+1;
 std::vector<uint8_t> pristine(size,0xCC);
 memcpy(pristine.data()+ADLSHDMILimit::Site,ADLSHDMILimit::Find,sizeof(ADLSHDMILimit::Find));
 assert(ADLSHDMILimit::matches(pristine.data(),size,ADLSHDMILimit::Function));
 assert(!ADLSHDMILimit::matches(nullptr,size,ADLSHDMILimit::Function));
 assert(!ADLSHDMILimit::matches(pristine.data(),ADLSHDMILimit::Site+sizeof(ADLSHDMILimit::Find)-1,ADLSHDMILimit::Function));
 assert(!ADLSHDMILimit::matches(pristine.data(),ADLSHDMILimit::Site+sizeof(ADLSHDMILimit::Find),ADLSHDMILimit::Function));
 assert(!ADLSHDMILimit::matches(pristine.data(),size,ADLSHDMILimit::Function+1));
 auto run=[&](XE &state,KernelPatcher &patcher,std::vector<uint8_t> &image,size_t index=7){
  root.values.clear();state.processADLSHDMILimit(patcher,index,reinterpret_cast<uintptr_t>(image.data()),image.size());
 };
 XE state;KernelPatcher patcher;auto image=pristine;
 run(state,patcher,image);assert(!patcher.solves && !patcher.writes && image==pristine);
 assert(root.values.at("WEXHDMIClock600Status")==0 && !root.values.at("WEXHDMIClock600Ready"));
 requested=true;
 for(unsigned fault=0;fault<4;++fault){state={};patcher={};image=pristine;
  if(fault==0)state.adlsDisplaySelected=false;
  if(fault==1)state.adlsClockReady=false;
  if(fault==2)state.currentFramebuffer=nullptr;
  run(state,patcher,image,fault==3?8:7);
  assert(!patcher.solves && !patcher.writes && image==pristine && root.values.at("WEXHDMIClock600Status")==1);
 }
 state={};patcher={};patcher.symbolOffset++;
 run(state,patcher,image);assert(!patcher.writes && image==pristine && root.values.at("WEXHDMIClock600Status")==2);
 for(unsigned i=0;i<sizeof(ADLSHDMILimit::Find);++i){state={};patcher={};image=pristine;
  image[ADLSHDMILimit::Site+i]^=1;auto before=image;run(state,patcher,image);
  assert(!patcher.writes && image==before && root.values.at("WEXHDMIClock600Status")==2);
 }
 state={};patcher={};patcher.fail=true;image=pristine;run(state,patcher,image);
 assert(patcher.writes==1 && image==pristine && !root.values.at("WEXHDMIClock600Ready") && root.values.at("WEXHDMIClock600Status")==3);
 patcher={};run(state,patcher,image);
 assert(patcher.writes==1 && root.values.at("WEXHDMIClock600Ready") && root.values.at("WEXHDMIClock600Status")==4);
 for(size_t i=0;i<size;++i)if(image[i]!=pristine[i])assert(i>=0x2E780 && i<0x2E784);
 uint32_t clock=0;memcpy(&clock,image.data()+0x2E780,4);assert(clock==600000000);
 // A repeated invocation must neither widen the match nor overwrite other bytes.
 auto changed=image;patcher={};run(state,patcher,image);assert(!patcher.writes && image==changed);
 puts("PASS ADL-S HDMI600: default-off, platform/clock/index/symbol/byte guards, failure diagnostics, exact 300->600 MHz write");
}
