#pragma once

#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace bg3se::dx11_pixel_mask
{
// Retail DXBC checksum. The block rounds are MD5 (RFC 1321). The final
// block layout follows Microsoft's DxilHash.cpp ComputeHashRetail.
// https://github.com/microsoft/DirectXShaderCompiler/blob/main/lib/DxilHash/DxilHash.cpp
inline std::array<uint32_t, 4> Checksum(std::span<std::byte const> body)
{
    constexpr uint32_t shifts[4][4] = {{7,12,17,22},{5,9,14,20},{4,11,16,23},{6,10,15,21}};
    static auto const constants = [] {
        std::array<uint32_t,64> words{};
        for (uint32_t i=0;i<64;++i) words[i]=static_cast<uint32_t>(std::abs(std::sin(i+1.0))*4294967296.0);
        return words;
    }();
    std::array<uint32_t,4> state{0x67452301,0xefcdab89,0x98badcfe,0x10325476};
    auto compress=[&](std::array<uint32_t,16> const& block) {
        auto [a,b,c,d]=state;
        for (uint32_t i=0;i<64;++i) {
            auto j=i/16;
            uint32_t mix{}, word{};
            switch (j) {
                case 0: mix=(b&c)|(~b&d); word=i; break;
                case 1: mix=(d&b)|(~d&c); word=(5*i+1)%16; break;
                case 2: mix=b^c^d; word=(3*i+5)%16; break;
                case 3: mix=c^(b|~d); word=(7*i)%16; break;
            }
            auto next=b+std::rotl(a+mix+constants[i]+block[word],static_cast<int>(shifts[j][i%4]));
            a=d; d=c; c=b; b=next;
        }
        state[0]+=a; state[1]+=b; state[2]+=c; state[3]+=d;
    };
    auto tail=body;
    while(tail.size()>=64) {
        std::array<uint32_t,16> block{};
        std::memcpy(block.data(),tail.data(),64);
        compress(block);
        tail=tail.subspan(64);
    }
    std::array<uint32_t,16> end{};
    if(tail.size()>=56) {
        std::array<uint32_t,16> pad{};
        std::memcpy(pad.data(),tail.data(),tail.size());
        reinterpret_cast<std::byte*>(pad.data())[tail.size()]=std::byte{0x80};
        compress(pad);
    } else {
        if(!tail.empty()) std::memcpy(end.data()+1,tail.data(),tail.size());
        reinterpret_cast<std::byte*>(end.data())[4+tail.size()]=std::byte{0x80};
    }
    auto size=static_cast<uint32_t>(body.size());
    end[0]=size<<3;
    end[15]=(size<<1)|1;
    compress(end);
    return state;
}
}
