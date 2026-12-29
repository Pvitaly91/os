// Pack our own MASM boot sector and a statically linked PE32 image.
// No Windows loader runs in the guest. Only section contents enter the flat image.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>
#include "x86/modules.hpp"
#include "core/app_metadata.hpp"
using Bytes = std::vector<unsigned char>;
static constexpr unsigned sector = 2048;
static void require(bool v, const char* reason) {
    if (!v) throw std::runtime_error(reason);
}
static Bytes load(const char* name) {
    std::ifstream f(name,std::ios::binary);
    require(bool(f),"missing input");
    return Bytes(std::istreambuf_iterator<char>(f), {});
}
static unsigned get(const Bytes& b, size_t i, unsigned n=4) {
    unsigned x=0;
    for (unsigned j=0; j<n; ++j) x|=unsigned(b.at(i+j))<<(8*j);
    return x;
}
static void put(Bytes& b, size_t i, unsigned x, unsigned n=4, bool big=false) {
    for (unsigned j=0; j<n; ++j) b.at(i+(big?n-1-j:j))=(unsigned char)(x>>(8*j));
}
static void both(Bytes& b, size_t i, unsigned x, unsigned n=4) {
    put(b,i,x,n);
    put(b,i+n,x,n,true);
}
static void copy(Bytes& b,size_t i,const char* s) { std::memcpy(b.data()+i,s,std::strlen(s)); }
// Resident libraries are rebased once. For a movable program retain only the
// sorted RVA list, never PE sections or a PE parser in the guest.
static void relocate(Bytes& flat,unsigned start,unsigned length,unsigned from,unsigned to,bool preserve) {
    require(start>=4096 && start<=flat.size() && length>=8 && length<=flat.size()-start,
            "missing or invalid relocation directory");
    const unsigned end=start+length;
    std::vector<unsigned> sites;
    for (unsigned block=start;block<end;) {
        require(end-block>=8,"short relocation block");
        const unsigned page=get(flat,block), size=get(flat,block+4);
        require(!(page&4095) && page<flat.size() && size>=8 && !(size&3) && size<=end-block,
                "invalid relocation block");
        for (unsigned p=block+8;p<block+size;p+=2) {
            const unsigned item=get(flat,p,2);
            if (!(item>>12)) continue; // IMAGE_REL_BASED_ABSOLUTE padding
            const unsigned offset=page+(item&4095);
            require((item>>12)==3 && offset>=4096 && offset<=flat.size()-4 &&
                    (offset+4<=start || offset>=end),"expected i386 HIGHLOW relocation");
            const unsigned value=get(flat,offset);
            require(value>=from && value-from<flat.size(),"non-local relocation");
            sites.push_back(offset);
            if (from!=to) put(flat,offset,to+(value-from));
        }
        block+=size;
    }
    require(!sites.empty(),"no relocation targets");
    std::fill(flat.begin()+start,flat.begin()+end,0);
    if (preserve) {
        namespace m=os::module;
        require(sites.size()<=m::MaxFixups,"too many program relocations");
        std::sort(sites.begin(),sites.end());
        put(flat,m::FixupCount*4,(unsigned)sites.size());
        for (size_t i=0;i<sites.size();++i) put(flat,(m::Fixups+i)*4,sites[i]);
    }
}
static Bytes flatten(const Bytes& pe, unsigned& entry,const os::module::Spec* spec=nullptr) {
    namespace mod=os::module;
    const unsigned base=spec ? spec->base : mod::KernelBase;
    const unsigned linkBase=spec ? spec->linkBase() : base;
    const unsigned limit=spec ? spec->capacity() : mod::KernelLimit;
    unsigned nt=get(pe,0x3c), opt=nt+24;
    require(get(pe,nt)==0x4550 && get(pe,nt+4,2)==0x14c && get(pe,opt,2)==0x10b,
            "expected i386 PE32");
    require(get(pe,opt+28)==linkBase && !get(pe,opt+104) && !get(pe,opt+108) &&
            !get(pe,opt+96+9*8) && !get(pe,opt+96+13*8),"unexpected base/imports/TLS");
    unsigned size=get(pe,opt+56);
    const bool movable=spec && (spec->role==mod::Role::Program || mod::userLibrary(spec->id));
    // A dedicated trailing PE relocation page is discarded after packing
    // fixups into the first OSM page. Bound the input separately; only the
    // final loaded image may use the module's actual capacity.
    require(size && size<=limit+(movable?4096u:0u) && get(pe,opt+16)<size,"image exceeds its module size limit");
    entry=base+get(pe,opt+16);
    Bytes flat(size);
    bool executable=false;
    unsigned programEnd=size, writable=size;
    unsigned section=opt+get(pe,nt+20,2);
    for (unsigned i=0; i<get(pe,nt+6,2); ++i,section+=40) {
        unsigned rva=get(pe,section+12), len=get(pe,section+16), raw=get(pe,section+20);
        require(rva>=4096 && rva<=size && len<=size-rva && raw<=pe.size() && len<=pe.size()-raw,
                "invalid section");
        // Only strip a dedicated trailing relocation section, never an
        // all-zero .bss belonging to the program.
        if (movable && i+1==get(pe,nt+6,2) &&
            !std::memcmp(pe.data()+section,".reloc",7) && rva==get(pe,opt+96+5*8) &&
            get(pe,section+8)==get(pe,opt+100+5*8) && !(rva&4095))
            programEnd=rva;
        require(get(pe,section)!=0x5452432e,"unexpected .CRT constructors");
        if (get(pe,section+36)&0x80000000u) {
            require(!(rva&4095),"unaligned writable section");
            writable=std::min(writable,rva);
        }
        if ((get(pe,section+36)&0x20000000u) && entry-base>=rva && entry-base-rva<len)
            executable=true;
        std::copy_n(pe.begin()+raw,len,flat.begin()+rva);
    }
    // LINK writes wall-clock seconds into the COFF debug directory in .rdata,
    // even without /DEBUG. Normalize only its TimeDateStamp fields.
    unsigned debug=get(pe,opt+96+6*8), bytes=get(pe,opt+100+6*8);
    require(debug<=size && bytes<=size-debug && bytes%28==0,"invalid debug directory");
    for (unsigned i=0; i<bytes; i+=28) put(flat,debug+i+4,0);
    if (base!=linkBase || movable) {
        relocate(flat,get(pe,opt+96+5*8),get(pe,opt+100+5*8),linkBase,base,movable);
        flat.resize(programEnd);
        size=programEnd;
    }
    require(size<=limit,"packed image exceeds its module size limit");
    // The first PE page has no mapped sections. Keep all RVA and BSS offsets.
    // This same flat payload boots from either medium. Sum of LE DWORDs is zero.
    require(size%512==0 && entry>=base+4096 && executable,"invalid alignment or entry point");
    writable=std::min(writable,size);
    require(writable>=8192 && !(writable&4095) && entry-base<writable,"invalid writable section boundary");
    if (spec) {
        put(flat,mod::WritableRva*4,writable);
        put(flat,mod::Signature*4,mod::Magic);
        put(flat,mod::Version*4,mod::Abi);
        put(flat,mod::Machine*4,mod::I386);
        put(flat,mod::Identity*4,unsigned(spec->id));
        put(flat,mod::Kind*4,unsigned(spec->role));
        put(flat,mod::Base*4,base);
    } else { copy(flat,0,"OS32"); put(flat,16,writable); }
    put(flat,4,size);
    put(flat,8,entry);
    unsigned sum=0;
    for (size_t i=0; i<size; i+=4) sum+=get(flat,i);
    put(flat,12,0u-sum);
    if (spec) require(mod::valid(*spec,flat.data(),flat.size()),"module validation failed");
    return flat;
}
static void save(const char* path,const Bytes& data) {
    std::ofstream out(path,std::ios::binary);
    out.write(reinterpret_cast<const char*>(data.data()),data.size());
    out.close();
    require(bool(out),"artifact write failed");
}
static size_t record(Bytes& iso, size_t p, unsigned lba, unsigned bytes,
                     const char* name, unsigned len, bool dir) {
    unsigned size=33+len+(len%2==0);
    iso[p]=(unsigned char)size;
    both(iso,p+2,lba);
    both(iso,p+10,bytes);
    iso[p+18]=125; iso[p+19]=1; iso[p+20]=1;
    iso[p+25]=dir?2:0;
    both(iso,p+28,1,2);
    iso[p+32]=(unsigned char)len;
    std::memcpy(&iso[p+33],name,len);
    return p+size;
}
int main(int argc,char** argv) try {
    if((argc==4 || argc==6 || argc==9) && !std::strcmp(argv[1],"user-app")) {
        unsigned entry;
        auto payload=flatten(load(argv[2]),entry,&os::module::external);
        if(argc==6 || argc==9){
            namespace m=os::module;
            const size_t len=std::strlen(argv[4]);
            const int art=std::stoi(argv[5]);
            require(len && len<sizeof(m::PortableMetadata::name) && art>=-1 && art<m::ArtCount,"invalid app metadata");
            require(get(payload,m::FixupCount*4)<=(m::MetadataOffset-44)/4,"no room for app metadata");
            const unsigned at=m::MetadataOffset;
            put(payload,at,m::MetadataMagic);put(payload,at+4,argc==9?2:1);put(payload,at+8,unsigned(art));
            unsigned pos=at+16;
            auto field=[&](const char* s){const auto n=std::strlen(s)+1;require(n<=at+m::MetadataBytes-pos,"app metadata exceeds first-page capacity");std::memcpy(payload.data()+pos,s,n);pos+=unsigned(n);};
            field(argv[4]);if(argc==9){field(argv[6]);field(argv[7]);field(argv[8]);}
            m::PortableMetadata parsed{};
            require(m::portableMetadata(payload.data(),payload.size(),parsed),"invalid app title");
            put(payload,m::Checksum*4,0);
            unsigned sum=0;for(size_t i=0;i<payload.size();i+=4)sum+=get(payload,i);
            put(payload,m::Checksum*4,0u-sum);
            require(m::valid(m::external,payload.data(),payload.size()),"metadata checksum");
        }
        save(argv[3],payload);
        std::printf("Portable user application %zu bytes entry=%08x\n",payload.size(),entry);
        return 0;
    }
    if (argc==5 && !std::strcmp(argv[1],"module")) {
        for (const auto& spec : os::module::all) if (!std::strcmp(argv[2],spec.name)) {
            unsigned entry;
            auto payload=flatten(load(argv[3]),entry,&spec);
            save(argv[4],payload);
            std::printf("%s %zu bytes base=%08x entry=%08x\n",spec.name,payload.size(),spec.base,entry);
            return 0;
        }
        throw std::runtime_error("unregistered module");
    }
    require(argc==7,"usage: mkiso boot.obj kernel.exe os.iso diskboot.obj diskboot.bin kernel.bin");
    auto obj=load(argv[1]);
    require(get(obj,20)==0x544f4f42 && get(obj,36)==512 && !get(obj,52,2),
            "need a relocation-free BOOT section");
    unsigned raw=get(obj,40);
    require(get(obj,raw+510,2)==0xaa55,"invalid boot signature");
    unsigned entry;
    Bytes kernel=flatten(load(argv[2]),entry);
    auto disk=load(argv[4]);
    require(get(disk,20)==0x544f4f42 && get(disk,36)==2560 && !get(disk,52,2),
            "need a relocation-free 5-sector BOOT section");
    unsigned d=get(disk,40);
    require(d<=disk.size() && disk.size()-d>=2560 && get(disk,d,3)==0x9058eb &&
            get(disk,d+510,2)==0xaa55,"invalid HDD bootstrap");
    save(argv[5],Bytes(disk.begin()+d,disk.begin()+d+2560));
    save(argv[6],kernel);
    unsigned count=((unsigned)kernel.size()+sector-1)/sector;
    enum { PVD=16, BR=17, END=18, LITTLE=19, BIG=20, ROOT=21, CAT=22, BOOT=23, KERNEL=24 };
    unsigned sectors=KERNEL+count;
    Bytes iso(sectors*sector);
    for (int s=PVD; s<=END; ++s) {
        iso[s*sector]=(s==PVD?1:s==BR?0:255);
        copy(iso,s*sector+1,"CD001");
        iso[s*sector+6]=1;
    }
    size_t p=PVD*sector;
    std::fill_n(&iso[p+8],64,' ');
    copy(iso,p+8,"OS"); copy(iso,p+40,"OS_MANAGER");
    both(iso,p+80,sectors);
    both(iso,p+120,1,2); both(iso,p+124,1,2); both(iso,p+128,sector,2);
    both(iso,p+132,10); put(iso,p+140,LITTLE); put(iso,p+148,BIG,4,true);
    record(iso,p+156,ROOT,sector,"\0",1,true);
    std::fill_n(&iso[p+190],623,' ');
    for (int i=0; i<4; ++i) copy(iso,p+813+i*17,"0000000000000000");
    iso[p+881]=1;
    for (int s=LITTLE; s<=BIG; ++s) {
        iso[s*sector]=1;
        put(iso,s*sector+2,ROOT,4,s==BIG);
        put(iso,s*sector+6,1,2,s==BIG);
    }
    p=record(iso,ROOT*sector,ROOT,sector,"\0",1,true);
    p=record(iso,p,ROOT,sector,"\1",1,true);
    p=record(iso,p,CAT,sector,"BOOT.CAT;1",10,false);
    p=record(iso,p,BOOT,sector,"BOOT.BIN;1",10,false);
    record(iso,p,KERNEL,(unsigned)kernel.size(),"KERNEL.BIN;1",12,false);
    copy(iso,BR*sector+7,"EL TORITO SPECIFICATION");
    put(iso,BR*sector+71,CAT);
    p=CAT*sector;
    iso[p]=1;
    put(iso,p+30,0xaa55,2);
    put(iso,p+28,0x10000-0xaa56,2);
    iso[p+32]=0x88;
    put(iso,p+38,4,2);
    put(iso,p+40,BOOT);
    p=BOOT*sector;
    std::copy_n(obj.begin()+raw,512,iso.begin()+p);
    put(iso,p+496,count,2);
    put(iso,p+498,KERNEL);
    put(iso,p+502,entry);
    std::copy(kernel.begin(),kernel.end(),iso.begin()+KERNEL*sector);
    save(argv[3],iso);
    std::printf("ISO %zu bytes, flat kernel %zu bytes, entry %08x, no imports\n",
                iso.size(),kernel.size(),entry);
    return 0;
} catch(const std::exception& e) {
    std::fprintf(stderr,"mkiso: %s\n",e.what());
    return 1;
}
