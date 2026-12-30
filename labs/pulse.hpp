#pragma once
#include <meridian/meters.hpp>

namespace lab::pulse {
using namespace meridian;
using U32=std::uint32_t;
using U64=std::uint64_t;
using I64=std::int64_t;
// Vary rates and overrun independently. Each row alternates directions
// with an exact cycle length and an analytically known first deadline.
struct Pulse {
    Tick first;
    U64 top,unused,speed;
    bool increasing;
    Pulse(U32 id,U32 n,U32 period,U32 layout) {
        auto x=draw(8124,id,1,1);
        speed=1+(x>>8)%17;
        unused=(x>>32)%speed;
        top=speed*period-unused;
        increasing=(x&1)!=0;
        first=layout==2?period:1+(layout?static_cast<U64>(id)*period/n:draw(54,id,0,3)%period);
    }
    Meter sample(Tick phase,bool reverse) const {
        bool rises=increasing!=reverse;
        auto value=phase*speed;
        return {rises?value:top-value,rises?top:0,(rises?1:-1)*static_cast<I64>(speed)};
    }
};
} // namespace lab::pulse
