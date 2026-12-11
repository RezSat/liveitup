#pragma once
#include <array>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <stdexcept>
#include <vector>
#include <emmintrin.h>

namespace rgbblocks {
enum Mode : uint8_t { Copy, Small, Light, Nibbles, Literal };
constexpr size_t payloadBytes[]{0,16,16,32,64};
constexpr int tolerance=2;

inline void apply(Mode mode,const uint8_t* payload,uint8_t* pixels) {
    if(mode==Copy)return;
    if(mode==Literal){std::memcpy(pixels,payload,64);return;}
    static const auto channelDeltas=[]{
        std::array<uint32_t,64> lut{};
        for(uint32_t i=0;i<64;++i)for(unsigned c=0;c<3;++c)
            lut[i]|=static_cast<uint32_t>(static_cast<uint8_t>((int((i>>(2*c))&3)-1)*4))<<(8*c);
        return lut;
    }();
    for(unsigned i=0;i<16;i+=4) {
        __m128i delta;
        if(mode==Nibbles) {
            const auto packed=_mm_loadl_epi64(reinterpret_cast<const __m128i*>(payload+i*2));
            const auto mask=_mm_set1_epi8(15);
            const auto q=_mm_unpacklo_epi8(_mm_and_si128(packed,mask),_mm_and_si128(_mm_srli_epi16(packed,4),mask));
            delta=_mm_sub_epi8(_mm_slli_epi16(q,2),_mm_set1_epi8(32));
        } else if(mode==Small) {
            delta=_mm_setr_epi32(channelDeltas[payload[i]&63],channelDeltas[payload[i+1]&63],channelDeltas[payload[i+2]&63],channelDeltas[payload[i+3]&63]);
        } else {
            delta=_mm_setr_epi32(payload[i]*0x10101,payload[i+1]*0x10101,payload[i+2]*0x10101,payload[i+3]*0x10101);
        }
        auto p=reinterpret_cast<__m128i*>(pixels+i*4);
        _mm_storeu_si128(p,_mm_add_epi8(_mm_loadu_si128(p),delta));
    }
}

inline Mode encode(const uint8_t* target,uint8_t* reference,uint8_t* payload) {
    bool copy=true,fitsSmall=true,light=true,nibbles=true;
    uint8_t s[16]{},l[16]{},n[32]{};
    for(int i=0;i<16;++i){
        const auto* a=target+4*i;const auto* b=reference+4*i;
        const int dg=int(a[1])-b[1];
        l[i]=static_cast<uint8_t>(dg);
        for(int c=0;c<4;++c){
            const int d=int(a[c])-b[c];
            copy &= std::abs(d)<=tolerance;
            if(c<3)light &= std::abs(int(a[c])-static_cast<uint8_t>(b[c]+dg))<=tolerance;
            const int q=d>=0?(d+2)/4:-((-d+2)/4);
            auto valid=[&](int value){return std::abs(int(a[c])-static_cast<uint8_t>(b[c]+4*value))<=tolerance;};
            const int q4=std::clamp(q,-8,7);
            nibbles &= valid(q4);
            n[2*i+c/2]|=static_cast<uint8_t>((q4+8)<<((c%2)*4));
            if(c<3){
                const int q2=std::clamp(q,-1,2);
                fitsSmall &= valid(q2);
                s[i]|=static_cast<uint8_t>((q2+1)<<(2*c));
            }
        }
    }
    const Mode mode=copy?Copy:fitsSmall?Small:light?Light:nibbles?Nibbles:Literal;
    if(mode!=Copy){
        const auto* data=mode==Small?s:mode==Light?l:mode==Nibbles?n:target;
        std::memcpy(payload,data,payloadBytes[mode]);
        apply(mode,payload,reference);
    }
    return mode;
}

inline bool decodeBand(const uint8_t* bytes,size_t size,uint8_t* pixels,size_t groups) {
    if(size<groups)return false;
    size_t pos=groups;
    for(size_t i=0;i<groups;++i){
        const auto tag=bytes[i];
        if(tag>Literal || payloadBytes[tag]>size-pos)return false;
        apply(static_cast<Mode>(tag),bytes+pos,pixels+64*i);
        pos+=payloadBytes[tag];
    }
    return pos==size;
}

inline bool selfTest(){
    std::array<uint8_t,64> ref{},target{},replay{},data{};
    std::array<bool,5> used{};
    uint32_t seed=13;
    auto random=[&](){seed=1664525*seed+1013904223;return seed>>24;};
    for(int t=0;t<750;++t){
        for(int i=0;i<16;++i){
            int d=int(random()%125)-62;
            for(int c=0;c<3;++c){
                int v=ref[4*i+c];
                switch(t%5){
                    case 0: v+=int(random()%5)-2;break;
                    case 1: v+=4*(int(random()%4)-1);break;
                    case 2: v+=d;break;
                    case 3: v+=4*(int(random()%16)-8);break;
                    default:v=int(random());
                }
                target[4*i+c]=static_cast<uint8_t>(std::clamp(v,0,255));
            }
        }
        auto mode=encode(target.data(),ref.data(),data.data());used[mode]=true;
        std::array<uint8_t,65> band{};band[0]=mode;
        std::memcpy(band.data()+1,data.data(),payloadBytes[mode]);
        if(!decodeBand(band.data(),1+payloadBytes[mode],replay.data(),1)||replay!=ref)return false;
        for(size_t i=0;i<64;++i)if(std::abs(int(replay[i])-target[i])>tolerance)return false;
        if(mode!=Copy && decodeBand(band.data(),payloadBytes[mode],replay.data(),1))return false;
    }
    uint8_t bad=255;
    return std::all_of(used.begin(),used.end(),[](bool b){return b;}) && !decodeBand(&bad,1,replay.data(),1);
}
}
