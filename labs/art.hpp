#pragma once
#include "metrics.hpp"
#include "terrain.hpp"
#include <meridian/d3d11.hpp>
#include <meridian/mip_atlas.hpp>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>

namespace lab {
using namespace meridian;
struct Art {
    using U32 = std::uint32_t;
    std::map<std::string,pixels::Region,std::less<>> sprites;
    static constexpr U32 rim=18;
    std::array<pixels::Palette,rim+1> banks;
    std::array<pixels::Region,16> inks{};
    std::array<pixels::Region,3> guides{};
    std::array<pixels::Region,4> beacons{};
    pixels::MipAtlas mips;
    pixels::AtlasView view() const { return mips.view(banks); }
    const pixels::Region& operator[](std::string_view name) const {
        auto it = sprites.find(name);
        if (it == sprites.end()) throw std::invalid_argument("missing art region");
        return it->second;
    }

    Art(d3d11::Renderer& gpu, const std::filesystem::path& path) {
        std::ifstream in(path,std::ios::binary);
        require(in.good(),"missing coast.atlas next to the lab executable");
        auto read = [&] {
            U32 n{};
            in.read(reinterpret_cast<char*>(&n),4);
            require(in.good(),"short fixture");
            return n;
        };
        require(read()==0x3141524d,"invalid atlas signature");
        auto width = read(), height = read(), count = read(), regions = read();
        require(width >= 136 && width <= 4096 && height && height <= 4096 &&
            count == 3 && regions == 159,"invalid fixture dimensions");
        for (U32 i = 0; i < count; ++i)
            for (auto& color : banks[i]) color = pixels::rgba(read());
        banks[3] = terrain::day;
        for (U32 i = 0; i < 16; ++i) {
            auto c = banks[3][i];
            auto grade = [c](double r, double g, double b) {
                return 0xff000000u | static_cast<U32>((c&255)*r) |
                    (static_cast<U32>(((c>>8)&255)*g)<<8) |
                    (static_cast<U32>(((c>>16)&255)*b)<<16);
            };
            banks[4][i] = grade(.96,.64,.79);
            banks[5][i] = grade(.39,.49,.68);
        }
        for (U32 i = 0; i < count; ++i) banks[i+3][4] = banks[i][14];
        // Swap the three fabric inks only. Skin, parcel and environment
        // use the same graded inks in each lighting theme.
        constexpr unsigned fabric[4][3]{{11,12,4},{7,8,9},{10,14,15},{8,9,4}};
        for (U32 i=0;i<4;++i) for (U32 light=0;light<3;++light) {
            auto& p=banks[6+i*3+light];
            p=banks[light];
            for (U32 j=0;j<3;++j) p[13+j]=banks[light][fabric[i][j]];
        }
        banks[rim].fill(banks[0][5]);
        gpu.palettes(banks);
        for (U32 i = 0; i < regions; ++i) {
            char name[17]{};
            in.read(name,16);
            pixels::Rect r{read(),read(),read(),read()};
            auto x = static_cast<std::int32_t>(read());
            auto y = static_cast<std::int32_t>(read());
            require(r.width && r.height && r.x < width && r.width <= width-r.x && r.y < height && r.height <= height-r.y,
                "invalid fixture region");
            sprites.emplace(name,pixels::Region{r,static_cast<float>(x),static_cast<float>(y)});
        }
        std::vector<std::uint8_t> pixels(width*height);
        in.read(reinterpret_cast<char*>(pixels.data()),static_cast<std::streamsize>(pixels.size()));
        require(in.good() && sprites.size()==regions,"invalid fixture data");
        pixels.resize(width*(height+28),std::uint8_t{255});
        for (U32 i=0; i<16; ++i) {
            pixels[height*width+i] = static_cast<std::uint8_t>(i);
            inks[i] = {{i,height,1,1},.5f,.5f};
        }
        // Native 32x16 grid diamonds. Keep their outline legible on
        // both light and dark ground in the live placement preview.
        for (U32 style=0;style<3;++style) {
            guides[style]={{style*32,height+1,32,16},16.f,8.f};
            for (U32 y=0;y<16;++y) for (U32 x=0;x<32;++x) {
                const int d=std::abs(static_cast<int>(2*x)-31)+
                    2*std::abs(static_cast<int>(2*y)-15);
                auto& color=pixels[(height+1+y)*width+style*32+x];
                if (d>32) continue;
                if (d>=28 || (style && (x+2*y)%5==0))
                    color=static_cast<std::uint8_t>(style==0?5:style==1?15:7);
                else if (d>=24 && style) color=0;
            }
        }
        // Chart symbols use the same indexed palette as the port. Small
        // settlements get a mint bead, clusters an ivory core and large
        // centers a gold diamond. No filtered outlines at standard scale.
        for (U32 style=0;style<4;++style) {
            const U32 side=style==0?7u:style==1?9u:11u;
            const U32 left=style*12;
            constexpr U32 offset=17;
            beacons[style]={{left,height+offset,side,side},side*.5f,side*.5f};
            const int r=static_cast<int>(side/2);
            for (U32 y=0;y<side;++y) for (U32 x=0;x<side;++x) {
                const int u=std::abs(static_cast<int>(x)-r);
                const int v=std::abs(static_cast<int>(y)-r);
                const int d=u+v;
                if (d>r+1 || u>r || v>r) continue;
                const U32 color=d>r || (d==r && (u==0 || v==0))?0:
                    d<=r-3?5:style==0?15:style==1?4:style==2?9:8;
                pixels[(height+offset+y)*width+left+x]=static_cast<std::uint8_t>(color);
            }
        }
        // A small timber landing uses existing port inks. The diamond is
        // 36 x 18 native pixels with four raised posts and a shaded rim.
        sprites.emplace("landing",meridian::pixels::Region{{96,height,40,28},20.f,14.f});
        auto plank=[&](int x,int y,unsigned c) {
            pixels[(height+static_cast<U32>(14+y))*width+96+static_cast<U32>(20+x)]=
                static_cast<std::uint8_t>(c);
        };
        for (int x=-17;x<=17;++x) {
            const auto h=(17-std::abs(x))/2;
            for (int y=-h;y<=h+3;++y) {
                auto board=(x+2*y+40)%8;
                unsigned c=board<2?6u:board<4?9u:8u;
                if (y==-h) c=4;
                if (y==h) c=6;
                if (y>h) c=y==h+3?0u:x>0?6u:1u;
                plank(x,y,c);
            }
        }
        for (int i=0;i<4;++i) {
            const auto x=i<2?(i?-15:15):0;
            const auto y=i<2?0:(i==2?7:-7);
            for (int j=-4;j<=3;++j) {
                plank(x-1,y+j,j==-4?5:1);
                plank(x,y+j,j==-4?4:8);
                plank(x+1,y+j,j==-4?9:0);
            }
        }
        std::vector<meridian::pixels::Rect> rects;
        for (const auto& entry:sprites) rects.push_back(entry.second.texels);
        mips=meridian::pixels::MipAtlas({width,height+28,pixels,banks},rects);
        auto atlas=view();
        gpu.atlas(atlas.width,atlas.height,atlas.indices);
    }
};
} // namespace lab
