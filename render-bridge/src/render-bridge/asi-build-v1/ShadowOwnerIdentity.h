#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <initializer_list>

namespace shadow_owner {
enum class Reason : unsigned { Accepted, MissingOwner, Unreadable, OtherMaterial,
    WrongTexture, WrongMemory, WrongVram, SurfaceMismatch, Descriptor, Changed, PixelsUnreadable, ListCycle, ListLimit, ListAmbiguous };
struct Identity {
    uint32_t listHead=0, record=0, material=0, texture=0, memory=0, pixels=0, vram=0, surface=0;
    uint32_t listCount=0, listIndex=0, nodes[64]={}, next[64]={}, materials[64]={};
    uint32_t active=0, opacity=0, attenuation=0, poseObject=0, currentMaterial=0;
    uint32_t shadowProjectionBits[12]={};
};
static_assert(sizeof(Identity)==876,"Identity padding must be deterministic");
struct Fingerprint {
    uint64_t packedFnv=0, rgbaFnv=0;
    uint32_t alpha[16]={}, nonzeroRgb=0, nonzeroBorder=0;
};
inline uint64_t ByteHash(uint64_t h,uint8_t b) { return (h^b)*UINT64_C(1099511628211); }
template<class Read> bool Word(Read& read,uint32_t address,uint32_t& out) {
    return address>=0x10000 && !(address&3) && address<=UINT32_MAX-4 && read(address,&out,4);
}
template<class Read> Reason Identify(Read& read,uint32_t rootAddress,uint32_t materialAddress,Identity& out) {
    Identity i;uint32_t current=0,flags=0,role=0,type=0,link=0,memoryRole=0,vramRole=0;
    if(!Word(read,rootAddress,i.listHead) || !Word(read,materialAddress,current))return Reason::Unreadable;
    i.currentMaterial=current;out=i;
    if(!i.listHead)return Reason::MissingOwner;
    if(!current)return Reason::OtherMaterial;
    uint32_t node=i.listHead,matches=0;
    while(node) {
        for(uint32_t n=0;n<i.listCount;n++)if(i.nodes[n]==node)return Reason::ListCycle;
        if(i.listCount==64)return Reason::ListLimit;
        if(node<0x10000 || node>UINT32_MAX-0x4ac || (node&3))return Reason::Unreadable;
        const uint32_t n=i.listCount++;
        i.nodes[n]=node;
        if(!Word(read,node+4,i.next[n]) || !Word(read,node+0x460,i.materials[n]))return Reason::Unreadable;
        if(i.materials[n]==current) { ++matches;i.record=node;i.listIndex=n;i.material=current; }
        node=i.next[n];
    }
    out=i;
    // Full-list uniqueness and point-in-time consistency; never stop at first match.
    if(matches>1)return Reason::ListAmbiguous;
    if(!matches)return Reason::OtherMaterial;
    uint32_t repeat=0;
    if(!Word(read,rootAddress,repeat) || repeat!=i.listHead ||
       !Word(read,materialAddress,repeat) || repeat!=current)return Reason::Changed;
    for(uint32_t n=0;n<i.listCount;n++) {
        if(!Word(read,i.nodes[n]+4,repeat) || repeat!=i.next[n] ||
           !Word(read,i.nodes[n]+0x460,repeat) || repeat!=i.materials[n])return Reason::Changed;
    }
    if(!Word(read,i.record+0x45c,i.texture))return Reason::Unreadable;
    if(i.texture>UINT32_MAX-0x140 || i.material>UINT32_MAX-0x10 ||
       !Word(read,i.material,type) || !Word(read,i.material+8,link) ||
       !Word(read,i.texture+0x10,flags) || !Word(read,i.texture+0x14,role) ||
       !Word(read,i.texture,i.memory) || !Word(read,i.texture+4,i.vram))return Reason::Unreadable;
    if(type!=6 || link!=i.texture || flags!=0xc4 || role!=2)return Reason::WrongTexture;
    if(i.memory>UINT32_MAX-0x14 || !Word(read,i.memory,link) ||
       !Word(read,i.memory+8,i.pixels) || !Word(read,i.memory+0x10,memoryRole))return Reason::Unreadable;
    if(link!=i.texture || memoryRole!=2 || i.pixels<0x10000 || i.pixels>UINT32_MAX-2048)
        return Reason::WrongMemory;
    if(i.vram>UINT32_MAX-0x20 || !Word(read,i.vram,i.surface) ||
       !Word(read,i.vram+4,link) || !Word(read,i.vram+0x1c,vramRole))return Reason::Unreadable;
    if(link!=i.texture || vramRole!=2 || i.surface<0x10000 || (i.surface&3))return Reason::WrongVram;
    if(!Word(read,i.record+8,i.active) || !Word(read,i.record+0x10,i.opacity) ||
       !Word(read,i.record+0x14,i.attenuation) || !Word(read,i.record+0x464,i.poseObject) ||
       !read(i.record+0x468,i.shadowProjectionBits,sizeof(i.shadowProjectionBits)))return Reason::Unreadable;
    out=i;return Reason::Accepted;
}
template<class Read> Reason CopyFingerprint(Read& read,const Identity& before,
        uint32_t rootAddress,uint32_t materialAddress,Fingerprint& out) {
    // Owned CPU storage, not a DirectDraw mapping. Never write it or retain its pointer.
    uint8_t bytes[2048],repeat[2048];Identity after;
    if(!read(before.pixels,bytes,sizeof(bytes)) || !read(before.pixels,repeat,sizeof(repeat)))
        return Reason::PixelsUnreadable;
    if(Identify(read,rootAddress,materialAddress,after)!=Reason::Accepted ||
       std::memcmp(&before,&after,sizeof(before)) || std::memcmp(bytes,repeat,sizeof(bytes)))return Reason::Changed;
    Fingerprint f;f.packedFnv=f.rgbaFnv=UINT64_C(14695981039346656037);
    for(unsigned n=0;n<1024;n++) {
        const uint16_t value=uint16_t(bytes[n*2])|(uint16_t(bytes[n*2+1])<<8);
        f.packedFnv=ByteHash(ByteHash(f.packedFnv,bytes[n*2]),bytes[n*2+1]);
        for(unsigned shift: {8u,4u,0u,12u})f.rgbaFnv=ByteHash(f.rgbaFnv,uint8_t(((value>>shift)&15)*17));
        ++f.alpha[value>>12];if(value&0xfff)++f.nonzeroRgb;
        const unsigned x=n&31,y=n>>5;
        if((x==0 || x==31 || y==0 || y==31) && value)++f.nonzeroBorder;
    }
    out=f;return Reason::Accepted;
}
inline const char* Name(Reason r) {
    constexpr const char* names[]={"accepted","missing-list","unreadable","material-not-listed",
        "wrong-texture","wrong-memory","wrong-vram","surface-mismatch","descriptor","changed","pixels-unreadable","list-cycle","list-limit","list-ambiguous"};
    const unsigned n=unsigned(r);return n<sizeof(names)/sizeof(names[0])?names[n]:"unknown";
}
}
