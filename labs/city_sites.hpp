#pragma once
// A reproducible large-site fixture. All unit choices, districts, materials,
// land rules and landmarks are local to this lab, not part of Meridian.
#include "terrain.hpp"
#include "metrics.hpp"
#include <meridian/site_plan.hpp>
#include <meridian/time.hpp>
#include <array>
#include <cstdint>
#include <vector>
#include <utility>

namespace lab::city {
using U32=std::uint32_t;
using U64=std::uint64_t;
using namespace meridian;
using namespace meridian::planet;
inline constexpr IsoGrid grid{4.};
inline constexpr int radius=384,side=radius*2;
inline constexpr GridLimits budget{side*side,24*24,side*side};
inline constexpr U64 source=0x4d45545200000001ULL;
inline constexpr U32 refuge=1+32+40*64;
inline constexpr U32 street_start=3073;
inline constexpr U32 index(int x,int y) noexcept {
    return static_cast<U32>((y+radius)*side+x+radius);
}
inline constexpr bool inside(int x,int y) noexcept {
    return x>=-radius && x<radius && y>=-radius && y<radius;
}
inline Point center(const Plot& p) noexcept {
    return {p.x+.5*(p.width-1),p.y+.5*(p.height-1)};
}
enum Kind:U32 {
    house=0,         // 0..7
    pine=8,olive,hall,stall,well,
    farm=13,         // 13..15
    row=16,          // 16..19
    park=20,crown,bastion,wall_x,wall_y,gate_x,gate_y,
    street,avenue,trail,inner_street,
    kinds
};
constexpr U32 type(const SiteRecord& r) noexcept {return static_cast<U32>(r.token&255);}
constexpr U64 token(U32 paint,U32 size=1000) noexcept {return paint+(U64{size}<<8);}
inline double scale(const SiteRecord& r) noexcept {return double(r.token>>8)*.001;}
constexpr bool road(U32 t) noexcept {return t>=street && t<=inner_street;}
constexpr bool gate(U32 t) noexcept {return t==gate_x || t==gate_y;}
constexpr bool home(U32 t) noexcept {return t<8 || (t>=row && t<row+4);}
constexpr bool crop(U32 t) noexcept {return t>=farm && t<farm+3;}
constexpr bool wall(U32 t) noexcept {return t>=bastion && t<=wall_y;}
constexpr bool ground(U32 t) noexcept {return road(t) || crop(t);}

inline bool water(int x,int y) noexcept {
    const auto channel=terrain::river(y*grid.metres);
    return std::abs(x*grid.metres-channel.center)<=channel.half_width+1.85;
}
struct Layout {
    std::vector<SiteRecord> records;
    std::array<U32,kinds> counts{};
    std::vector<U32> homes,wells,gates,towers,landmarks;
    U64 digest{};
};

class Generator {
    Layout data;
    // Temporary construction mask. Authoritative occupancy is SitePlan.
    std::vector<std::uint8_t> occupied;
    std::vector<std::uint8_t> verge;
    U32 next=street_start;
    static constexpr int pitch=16,range=23;
    static constexpr int edge(int x) {return pitch*x+2;}
    static U64 hash(int x,int y,U32 band=0) {
        return draw(0x48cacf1u,static_cast<U32>(x),static_cast<U32>(y),band);
    }
    // Roofs read as districts at a distance. A family of inks dominates
    // each ward, with rarer individual accents inside it.
    static U32 roof(U64 style,U64 key) {
        constexpr U32 family[][8]{
            {0,0,5,0,5,0,2,6},{7,1,7,7,1,4,4,6},{6,6,6,6,0,2,2,4},
            {5,0,5,5,5,0,4,6},{4,4,4,4,1,7,4,6},{2,2,0,2,6,2,0,3},
            {3,3,3,6,6,3,7,2},{0,0,5,0,5,0,6,2}
        };
        return family[style%8][(key>>17)%8];
    }
    static constexpr bool inner(int i,int j) {return i>=-8 && i<8 && j>=-6 && j<6;}
    static bool enclosed(int i,int j) {
        const auto x=std::abs(i+.5),y=std::abs(j+.5);
        // The upper garrison and the south-westward market wing project
        // beyond the older rampart. Keep the north-south valley open.
        if (i>=-9 && i<=-4 && j>=-14 && j<=-10) return true;
        if (i>=-16 && i<-12 && j>=-3 && j<=4) return true;
        return x<=14 && y<=12 && x+y<=22;
    }
    static double distance(int i,int j) {
        const auto x=(i+.5)/19.,y=(j+.5)/17.;
        return std::hypot(x,y)+.09*terrain::noise(i*.25,j*.25);
    }
    // The center region is the original 64x48 crossing. Both street and
    // plot origins lie on the same four-metre integer grid as the suburbs.
    bool place(int x,int y,int w,int h,U32 kind,U32 size=1000,U32 fixed=0) {
        if (!inside(x,y) || !inside(x+w-1,y+h-1)) return false;
        for (int j=y;j<y+h;++j) for (int i=x;i<x+w;++i)
            if (occupied[index(i,j)] || (verge[index(i,j)] && !road(kind) &&
                !wall(kind) && !gate(kind) && kind!=olive && kind!=pine)) return false;
        auto id=fixed?fixed:next++;
        for (int j=y;j<y+h;++j) for (int i=x;i<x+w;++i)
            occupied[index(i,j)]=1;
        data.records.push_back({{id,x,y,static_cast<U32>(w),static_cast<U32>(h)},token(kind,size)});
        ++data.counts[kind];
        if (home(kind)) data.homes.push_back(id);
        if (kind==well) data.wells.push_back(id);
        if (gate(kind)) data.gates.push_back(id);
        if (kind==bastion) data.towers.push_back(id);
        if (kind==crown) data.landmarks.push_back(id);
        data.digest=mix64(data.digest^draw(id,static_cast<U32>(x),static_cast<U32>(y),
            static_cast<U32>(token(kind,size)))^static_cast<U32>(w*256+h));
        return true;
    }
    void crossing() {
        for (unsigned y=0;y<47;++y) for (unsigned x=0;x<63;++x) {
            if (x==31) continue;
            const auto k=draw(42,x,y,33),v=k%44;
            const auto outskirts=std::max(std::abs(x-31.)/31.,std::abs(y-23.)/23.);
            const auto style=draw(91,x/8,y/6,3);
            const bool field=outskirts>.74 && v<8;
            const bool garden=(x%13==2 && y%11<3) || v<8;
            const U32 ink=field?park:garden?(v%3?olive:pine):v==8?hall:v==9?well:
                v<12?stall:roof(style,k);
            const U32 scale=field?480u:garden?850u:v==8?420u:v==9?850u:v<12?700u:
                static_cast<U32>(1000+((k>>8)%3)*75);
            require(place(4*static_cast<int>(x)-125,4*static_cast<int>(y)-93,3,3,ink,
                scale,1+x+64*y),"overlap in the reference city");
        }
        for (int y=-94;y<=94;++y) for (int x=-126;x<=126;++x)
            if ((x+126)%4==0 || (y+94)%4==0) place(x,y,1,1,inner_street);
    }
    static bool avenue_x(int i) {return i%5==0 || i==-7 || i==7;}
    static bool avenue_y(int j) {return j%4==0;}
    void ramparts() {
        auto border=[](int x,int y,bool across) {
            return across?enclosed(x,y)!=enclosed(x,y-1):enclosed(x,y)!=enclosed(x-1,y);
        };
        for (int j=-16;j<16;++j) for (int i=-17;i<17;++i) {
            const bool horizontal=border(i,j,true) || border(i-1,j,true);
            const bool vertical=border(i,j,false) || border(i,j-1,false);
            if (!horizontal && !vertical) continue;
            const auto x=edge(i),y=edge(j);
            if (horizontal && !vertical && avenue_x(i))
                place(x-2,y-1,4,2,gate_x);
            else if (vertical && !horizontal && avenue_y(j))
                place(x-1,y-2,2,4,gate_y);
            else if (vertical==horizontal || (horizontal?i%3==0:j%3==0))
                place(x-1,y-1,3,3,bastion);
        }
        for (int j=-16;j<16;++j) for (int i=-17;i<17;++i) {
            const auto x=edge(i),y=edge(j);
            for (int k=0;k<16;++k) for (int d=-4;d<=4;++d) {
                if (border(i,j,true)) verge[index(x+k,y+d)]=1;
                if (border(i,j,false)) verge[index(x+d,y+k)]=1;
            }
            if (border(i,j,true)) for (int k=0;k<16;k+=2) place(x+k,y,2,1,wall_x);
            if (border(i,j,false)) for (int k=0;k<16;k+=2) place(x,y+k,1,2,wall_y);
        }
    }
    void roads(int i,int j) {
        const auto x=edge(i),y=edge(j);
        const bool major_x=avenue_x(i),major_y=avenue_y(j);
        const auto d=distance(i,j);
        const bool paved=enclosed(i,j) || enclosed(i,j-1) || enclosed(i-1,j);
        if (!paved && d>1.16) return;
        const auto major_surface=paved?avenue:d>.91?trail:street;
        for (int k=0;k<16;++k) {
            if (paved || major_x || (d<.96 && (hash(i,j,3)&3)))
                place(x,y+k,1,1,major_x?major_surface:paved?street:trail);
            if (paved || major_y || (d<.96 && (hash(i,j,4)&3)))
                place(x+k,y,1,1,major_y?major_surface:paved?street:trail);
            if (paved && major_x) {
                place(x-1,y+k,1,1,avenue);
                place(x+1,y+k,1,1,avenue);
            }
            if (paved && major_y) {
                place(x+k,y-1,1,1,avenue);
                place(x+k,y+1,1,1,avenue);
            }
        }
        // End field lanes in a wayside yard among the trees.
        if (!paved && d>.96 && (major_x || major_y)) {
            if (major_y && distance(i+(i>0?1:-1),j)>1.16)
                place(i>0?x+15:x-2,y-2,2,2,well);
            if (major_x && distance(i,j+(j>0?1:-1))>1.16)
                place(x-2,j>0?y+15:y-2,2,2,well);
        }
    }
    void urban(int i,int j,bool outer) {
        const auto id=hash(i,j,5);
        const auto x=edge(i),y=edge(j);
        const auto style=hash((i+32)/6,(j+32)/5,6);
        const bool capital=!outer && ((i==-10 && j==0) || (i==10 && j==-4) ||
            (i==4 && j==8) || (i==-6 && j==-10));
        const bool garden=!capital && (id%16==0 || (!outer && (i==-8 || j==7) && id%3==0));
        const bool market=!capital && !garden && (id%11==0 || (avenue_y(j) && id%3==0));
        if (capital) {
            place(x+4,y+4,8,8,crown);
            for (int k=0;k<4;++k) {
                int u=x+(k%2?13:3),v=y+(k/2?13:3);
                place(u,v,1,1,pine,820);
            }
        } else if (garden) place(x+5,y+5,6,6,park);
        if (market) {
            place(x+5,y+5,4,4,hall,560);
            for (int u:{2,10}) for (int v:{2,10}) place(x+u,y+v,3,3,stall,810);
        }
        // Water sources and some longer connected blocks break up the
        // four-cell courtyards. Keep entrances off the main thoroughfare.
        if (!capital && id%3==1) place(x+9,y+5,2,2,well);
        const int phase=((id>>17)&1)?8:4;
        for (int t=1;t<16;++t) {
            if (id&1) place(x+phase,y+t,1,1,street);
            if (id&2) place(x+t,y+8,1,1,street);
        }
        for (int v=0;v<4;++v) for (int u=0;u<4;++u) {
            const auto k=hash(i*4+u,j*4+v,7);
            const int a=x+u*4+1,b=y+v*4+1;
            const U32 c=static_cast<U32>(k%100);
            const auto variant=roof(style,k);
            if (outer && c<24) {
                place(a,b,3,3,farm+static_cast<U32>(k%3),750);
            } else if (c<(outer?50u:18u) || capital || garden) {
                place(a+1,b+1,1,1,(k&16)?pine:olive,750);
            } else if (c<34 && !outer) {
                const bool axis=(style&1)!=0;
                place(a,b,axis?2:4,axis?4:2,row+static_cast<U32>(axis)+
                    (variant==7 || variant==4 || variant==1?2:0));
            } else if (c<39 && !outer) {
                place(a,b,3,3,stall,810);
            } else {
                // Leave room against a boulevard even on a narrow lot.
                if (!place(a,b,3,3,variant)) place(a+(u==0),b+(v==0),2,2,variant,900);
            }
        }
    }
    void outskirts(int i,int j) {
        const auto seed=hash(i,j,19);
        const auto d=distance(i,j);
        if (d>1.26 || (d>.9 && seed%100<static_cast<U32>((d-.9)*220))) return;
        if (d<.94 && (seed%4==1 || avenue_y(j) || avenue_x(i))) {
            urban(i,j,true);
            return;
        }
        const auto x=edge(i),y=edge(j);
        const auto crop=static_cast<U32>(farm+((seed>>8)%7<3?0:(seed>>8)%7<6?2:1));
        const bool grove=(seed%7==0);
        for (int v=0;v<3;++v) for (int u=0;u<3;++u) {
            const auto n=hash(i*3+u,j*3+v,12);
            const int a=x+1+5*u,b=y+1+5*v;
            if (n%13==0) place(a,b,3,3,(n&64)?1:3);
            else if (grove || n%17==0) {
                place(a+1,b+1,1,1,(n&1)?pine:olive,940);
                place(a+3,b+2,1,1,olive,760);
            } else place(a,b,4,4,crop);
        }
    }
public:
    Layout build() {
        occupied.assign(side*side,0);
        verge.assign(side*side,0);
        data.records.reserve(110'000);
        for (int y=-radius;y<radius;++y) {
            const auto channel=terrain::river(y*grid.metres);
            for (int x=-radius;x<radius;++x)
                if (std::abs(x*grid.metres-channel.center)<=channel.half_width+1.85)
                    occupied[index(x,y)]=2;
        }
        crossing();
        ramparts();
        for (int j=-range;j<range;++j) for (int i=-range;i<range;++i)
            if (!inner(i,j)) roads(i,j);
        for (int j=-range;j<range;++j) for (int i=-range;i<range;++i) {
            if (inner(i,j)) continue;
            if (enclosed(i,j)) urban(i,j,false);
            else outskirts(i,j);
        }
        // Small copses leave a green belt on the outside of the walls.
        // This vegetation belongs to the site and survives camera changes.
        for (int y=-365;y<366;y+=3) for (int x=-365;x<366;x+=3) {
            const auto d=std::hypot(x/305.,y/285.);
            if (d<.61 || d>1.24) continue;
            const auto seed=hash(x,y,42);
            const int a=x+static_cast<int>(seed%3),b=y+static_cast<int>((seed>>3)%3);
            if (verge[index(a,b)]) {
                if (seed%9==0) place(a,b,1,1,seed%2?pine:olive,760);
            } else if (d>.81 && terrain::noise(x/43.,y/43.)>.12 && seed%3)
                place(a,b,1,1,seed%5?olive:pine,750+static_cast<U32>((seed>>19)%450));
        }
        require(data.landmarks.size()==4 && !data.gates.empty() && !data.wells.empty() &&
            data.records.size()<budget.plots,"invalid city generator");
        return std::move(data);
    }
};

// SitePlan belongs to a writer. Consumers publish or retain SiteView only.
// The sample also keeps the lists of id references needed by the workload.
struct District {
    Layout places;
    SitePlan plan;
    SiteView view;
    District():places(Generator{}.build()),plan(source^places.digest,std::move(places.records),budget),
        view(plan.view()) {}
    bool apply(std::span<const SiteEdit> edits) {
        if (!plan.apply(edits).accepted()) return false;
        view=plan.view();
        return true;
    }
    bool history(bool forward) {
        if (!(forward?plan.redo():plan.undo())) return false;
        view=plan.view();
        return true;
    }
    bool restore(const SitePatch& patch) {
        if (!plan.restore(patch)) return false;
        view=plan.view();
        return true;
    }
};
} // namespace lab::city
