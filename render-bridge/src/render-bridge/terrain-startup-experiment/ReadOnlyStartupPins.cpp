#include "ReadOnlyStartupPins.h"

namespace bw_startup_pin {
static const std::uint32_t K[64] = {
  0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
  0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
  0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
  0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
  0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
  0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
  0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
  0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
};
static std::uint32_t R(std::uint32_t x, unsigned n) noexcept {
    return (x >> n) | (x << (32 - n));
}
void Sha256::Reset() noexcept {
    const std::uint32_t initial[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
                                    0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    for (unsigned i=0;i<8;++i) state[i]=initial[i];
    bytesLow=bytesHigh=used=0;
}
void Sha256::Transform() noexcept {
    std::uint32_t w[64];
    for (unsigned i=0;i<16;++i) {
        const unsigned p=i*4;
        w[i]=(std::uint32_t(block[p])<<24)|(std::uint32_t(block[p+1])<<16)|
             (std::uint32_t(block[p+2])<<8)|std::uint32_t(block[p+3]);
    }
    for (unsigned i=16;i<64;++i) {
        const std::uint32_t s0=R(w[i-15],7)^R(w[i-15],18)^(w[i-15]>>3);
        const std::uint32_t s1=R(w[i-2],17)^R(w[i-2],19)^(w[i-2]>>10);
        w[i]=w[i-16]+s0+w[i-7]+s1;
    }
    std::uint32_t a=state[0],b=state[1],c=state[2],d=state[3];
    std::uint32_t e=state[4],f=state[5],g=state[6],h=state[7];
    for (unsigned i=0;i<64;++i) {
        const std::uint32_t t1=h+(R(e,6)^R(e,11)^R(e,25))+((e&f)^(~e&g))+K[i]+w[i];
        const std::uint32_t t2=(R(a,2)^R(a,13)^R(a,22))+((a&b)^(a&c)^(b&c));
        h=g;g=f;f=e;e=d+t1;d=c;c=b;b=a;a=t1+t2;
    }
    state[0]+=a;state[1]+=b;state[2]+=c;state[3]+=d;
    state[4]+=e;state[5]+=f;state[6]+=g;state[7]+=h;
}
bool Sha256::Update(const void* data,DWORD size) noexcept {
    if (!data && size) return false;
    const auto* p=static_cast<const unsigned char*>(data);
    const std::uint32_t previous=bytesLow;
    bytesLow+=size;
    if (bytesLow<previous) ++bytesHigh;
    while (size) {
        DWORD n=64-used;
        if (n>size) n=size;
        for (DWORD i=0;i<n;++i) block[used+i]=p[i];
        used+=n;p+=n;size-=n;
        if (used==64) {Transform();used=0;}
    }
    return true;
}
void Sha256::Finish(unsigned char digest[32]) noexcept {
    const std::uint32_t lowBits=bytesLow<<3;
    const std::uint32_t highBits=(bytesHigh<<3)|(bytesLow>>29);
    volatile unsigned char* padding=block;
    padding[used++]=0x80;
    if (used>56) {
        while (used<64) padding[used++]=0;
        Transform();used=0;
    }
    while (used<56) padding[used++]=0;
    for (unsigned i=0;i<4;++i) {
        block[56+i]=static_cast<unsigned char>(highBits>>(24-i*8));
        block[60+i]=static_cast<unsigned char>(lowBits>>(24-i*8));
    }
    Transform();used=0;
    for (unsigned i=0;i<32;++i)
        digest[i]=static_cast<unsigned char>(state[i/4]>>(24-(i%4)*8));
}
static bool SameFile(const BY_HANDLE_FILE_INFORMATION& a,const BY_HANDLE_FILE_INFORMATION& b) noexcept {
    return a.dwVolumeSerialNumber==b.dwVolumeSerialNumber &&
        a.nFileIndexHigh==b.nFileIndexHigh && a.nFileIndexLow==b.nFileIndexLow &&
        a.nFileSizeHigh==b.nFileSizeHigh && a.nFileSizeLow==b.nFileSizeLow &&
        a.ftLastWriteTime.dwHighDateTime==b.ftLastWriteTime.dwHighDateTime &&
        a.ftLastWriteTime.dwLowDateTime==b.ftLastWriteTime.dwLowDateTime;
}
PinResult VerifyFile(const wchar_t* path,DWORD expectedBytes,const unsigned char expected[32]) noexcept {
    PinResult r;r.status=PinStatus::InvalidArgument;r.win32Error=r.bytesRead=0;
    volatile unsigned char* digestZero=r.digest;
    for (unsigned i=0;i<32;++i) digestZero[i]=0;
    if (!path || !expected || !expectedBytes || expectedBytes>16*1024*1024) return r;
    HANDLE file=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                            FILE_ATTRIBUTE_NORMAL|FILE_FLAG_SEQUENTIAL_SCAN,nullptr);
    if (file==INVALID_HANDLE_VALUE) {r.status=PinStatus::OpenFailed;r.win32Error=GetLastError();return r;}
    BY_HANDLE_FILE_INFORMATION before,after;
    if (!GetFileInformationByHandle(file,&before)) {
        r.status=PinStatus::MetadataFailed;r.win32Error=GetLastError();CloseHandle(file);return r;
    }
    if (before.nFileSizeHigh || before.nFileSizeLow!=expectedBytes ||
        (before.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)) {
        r.status=PinStatus::SizeMismatch;CloseHandle(file);return r;
    }
    Sha256 hash;hash.Reset();
    unsigned char buffer[4096];
    r.status=PinStatus::Match;
    while (r.bytesRead<expectedBytes) {
        DWORD ask=expectedBytes-r.bytesRead;
        if (ask>sizeof(buffer)) ask=sizeof(buffer);
        DWORD got=0;
        if (!ReadFile(file,buffer,ask,&got,nullptr)) {
            r.status=PinStatus::ReadFailed;r.win32Error=GetLastError();break;
        }
        if (!got || got>ask) {r.status=PinStatus::UnexpectedEof;break;}
        hash.Update(buffer,got);r.bytesRead+=got;
    }
    if (r.status==PinStatus::Match && !GetFileInformationByHandle(file,&after)) {
        r.status=PinStatus::MetadataFailed;r.win32Error=GetLastError();
    }
    if (r.status==PinStatus::Match && !SameFile(before,after)) r.status=PinStatus::MetadataChanged;
    if (r.status==PinStatus::Match) {
        hash.Finish(r.digest);
        unsigned different=0;
        for (unsigned i=0;i<32;++i) different|=r.digest[i]^expected[i];
        if (different) r.status=PinStatus::DigestMismatch;
    }
    if (!CloseHandle(file) && r.status==PinStatus::Match) {
        r.status=PinStatus::MetadataFailed;r.win32Error=GetLastError();
    }
    return r;
}
}
