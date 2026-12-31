#include "art.hpp"
#include <algorithm>
#include <cmath>

namespace river::art {
namespace {
using meridian::planet::Point;
using meridian::planet::dot;
int roundi(double x) {return static_cast<int>(std::lround(x));}
U hash(int a,int b) {
    U i=static_cast<U>(a)*0x8da6b343u+static_cast<U>(b)*0xd8163841u+0x753af9bdu;
    i=(i^(i>>16))*0x7feb352du;
    i=(i^(i>>15))*0x846ca68bu;
    return i^(i>>16);
}
double fade(double t) {return t*t*(3.-2.*t);}
double noise(double x,double y) {
    const int i=static_cast<int>(std::floor(x)),j=static_cast<int>(std::floor(y));
    const auto u=fade(x-i),v=fade(y-j);
    auto val=[](int a,int b) {return static_cast<double>(hash(a,b)>>16)/65535.-.5;};
    return (val(i,j)*(1-u)+val(i+1,j)*u)*(1-v)+(val(i,j+1)*(1-u)+val(i+1,j+1)*u)*v;
}
Color mix(Color a,Color b,double factor) {
    const auto k=static_cast<U>(256*std::clamp(factor,0.,1.));
    auto channel=[&](U shift) {
        return (((a>>shift&255)*(256-k)+(b>>shift&255)*k)>>8)<<shift;
    };
    return channel(16)|channel(8)|channel(0);
}
Color sea(int x,int y,double scale) {
    const int a=roundi(x/scale),b=roundi(y/scale);
    const auto v=hash(a/17,b)%89,small=hash(a/6,b)%173;
    if (v<2 && small<24) return 0xfff7cc;
    if (small<3) return 0x96ece1;
    if (small<10) return 0x42cad0;
    if (v<4) return 0x10b7c2;
    return 0x10a6b8;
}
double island(double x,double y) {
    const auto a=std::abs(x),b=std::abs(y);
    return std::min({a-2.35,14.1-a,10.9-b,22.4-a-b,
                     8.3+a-b,7.8+a+y});
}
Color bank(double x,double y,int px,int py,double scale) {
    const double edge=island(x,y);
    if (edge<0) {
        // Front faces of the sea wall and a broken line of surf.
        const auto lower=island(x-.68,y-.68);
        const auto wave=hash(px/5,py);
        if (lower>0) {
            if (lower<.1) return 0x364c74;
            if (edge>-.14) return 0xffeab7;
            const int joint=static_cast<int>(std::floor((std::abs(x-y)+24.)*6.))%9;
            return joint==0?0x896577:(edge<-.48?0x806583:(x>y?0xc18c7f:0xad7470));
        }
        if (lower>-.24) return wave%6<4?0xb5f4dd:0x57cdd4;
        if (lower>-.6 || edge>-.28) return wave%7?0x1b7595:0x68e0e0;
        if (edge>-.8 && wave%13==0) return 0xf9f3ca;
        return sea(px,py,scale);
    }
    const int i=static_cast<int>(std::floor(x*2)),j=static_cast<int>(std::floor(y*2));
    const auto grain=hash(i,j),speckle=hash(px,py);
    if (edge<.11) return 0xfff7ca;
    if (edge<.36) return (grain%5==0)?0xd49471:0xffcc8f;
    const auto a=std::abs(x);
    const bool path=std::abs(y)<1.45 || (std::abs(y+6)<1.1 && a<9) ||
        std::abs(a-3.2)<1.3 || std::abs(a-8)<1.24;
    const bool field=(!path && (a>10.6 || y>4.2 || y< -5.15)) ||
                     (!path && x>4 && x<6.55 && y>1);
    if (field) {
        if (speckle%67==1) return 0xffec84;
        if (speckle%23==1) return 0x719747;
        if (speckle%17==0) return 0xdbe467;
        return grain%9<4?0xa6c959:0xb6d35a;
    }
    if (speckle%91==0) return 0xfff6c7;
    if (grain%6==0 && (std::abs(x*2-i)<.1 || std::abs(y*2-j)<.1)) return 0xeaad7c;
    return grain%6<2?0xffd993:0xffde9d;
}
Color terrain(Vec v,double facing,double metres,U r) {
    // Several continuous spherical fields, sampled only for display.
    const double u=v.x+.71*v.z,q=v.y-.33*v.z;
    const double near=std::max(std::abs(v.x),std::abs(v.y))*radius;
    // A second projection covers the first field's tangent singularity.
    auto field=[&](double scale) {
        const auto b=noise(scale*(v.z-.31*v.y),scale*(v.x-.66*v.y));
        const auto a=noise(u*scale,q*scale);
        return .8*a+.6*b;
    };
    const auto detail=field(83.);
    const auto ridges=field(22.);
    double land=field(3.7)+.42*field(8.1)+.2*ridges+.12*detail+.04;
    if (near<900000 && v.z>0) {
        const auto x=v.x*radius,y=v.y*radius;
        const double coast=noise(x/8400,y/8400)*.3+noise(x/1200,y/1200)*.16+.08*noise(x/175,y/175);
        const double river=std::abs((x-y)*.5+coast*std::min(near,94000.))/
                           (80.+std::min(near,125000.))-.085;
        const double local=std::min({(near-73)/85.,river,.25+coast*1.6});
        const auto blend=std::min(1.,near/900000.);
        land=local*(1.-blend)+land*blend;
    }
    const double latitude=std::abs(v.y)+.10*ridges+.07*detail;
    const double elevation=land+.035*detail;
    Color c;
    if (elevation<-.20) c=0x195897;
    else if (elevation<-.08) c=0x147da4;
    else if (elevation<-.025) c=0x169fb2;
    else if (elevation<0) c=0x51cdc3;
    else if (elevation<.022) c=0xf3d38b;
    else if (elevation<.12) c=0x8ebe57;
    else if (elevation<.22) c=0x49975a;
    else if (elevation<.34) c=ridges>.1?0x87ac5e:0x28755a;
    else if (elevation<.45) c=0xaf995f;
    else if (elevation<.53) c=0xd5bc91;
    else c=0xf8ebc5;
    if (elevation>0 && latitude<.32 && ridges>.08) c=0xeabd72;
    if (latitude>.88 || (elevation>0 && latitude>.76)) c=latitude>.93?0xf9f3d6:0xbde1da;
    if (metres>6000) {
        const auto clouds=noise(u*6+v.y*1.9+1.4,q*12-1.1)+.32*detail+.27*ridges;
        if (clouds>.34) c=mix(c,0xfffbe3,clouds>.44?.96:.64);
    }
    if (near<250 && v.z>0 && land<0) c=r%73?0x10a6b8:0x48c7c6;
    const auto light=std::clamp(-.46*v.x+.52*v.y+.77*v.z+.25,0.,1.);
    c=mix(c,0x132957,.74*(1.-light));
    if (facing<.36) c=mix(c,0x89f9e8,(.36-facing)*1.9);
    return c;
}
}

Map::Map():land_(width*height),image_(width*height),
    camera_(radius,{width,height},{base_span,-1.15,17.7,2.85,8.35}) {
    sprites_.reserve(500);
}
Pos Map::pixel(Cell p) const {
    const auto xy=camera_.project(location(p)).pixel;
    return {roundi(xy.x),roundi(xy.y)};
}
void Map::background() {
    const auto& c=camera_;
    const auto f=c.frame();
    const auto same=[](Vec a,Vec b) {return a.x==b.x && a.y==b.y && a.z==b.z;};
    if (valid_ && c.zoom()==zoom_ && same(center_,f.center()) && same(up_,f.up())) return;
    valid_=true;
    zoom_=c.zoom();
    center_=f.center();
    up_=f.up();
    const auto dot0=c.project({0,0,1});
    const double step=2.5*c.pixels_per_metre(),scale=step/10;
    const double m=1./c.pixels_per_metre(),inv=m/radius,compression=c.compression();
    auto band=[&](U,meridian::Range rows) {
    for (int y=static_cast<int>(rows.begin);y<static_cast<int>(rows.end);++y) {
        const auto north=(height*.5-y)*inv/compression;
        const auto gy=(y-dot0.pixel.y)/step/compression;
        for (int x=0;x<width;++x) {
            auto& col=land_[static_cast<std::size_t>(y)*width+x];
            const auto gx=(x-dot0.pixel.x)/step;
            if (dot0.facing>0 && zoom_<4 && std::abs(gx)<31 && std::abs(gy)<31) {
                col=bank((gx+gy)*.5,(gy-gx)*.5,x,y,std::max(.5,scale));
                continue;
            }
            if (zoom_<.65 && dot0.facing>0 && std::abs(gx)<40 && std::abs(gy)<50) {
                col=sea(x,y,std::max(.5,scale));
                continue;
            }
            const auto east=(x-width*.5)*inv;
            const auto d2=north*north+east*east;
            const auto grain=hash(x,y);
            if (d2>1) {
                if (d2<1.032) col=0x6dd9e1;
                else if (d2<1.092) col=0x245682;
                else if (grain%435==1) col=grain%7?0x638499:0xffe9b0;
                else col=y<height/3?0x11223f:0x132947;
                continue;
            }
            const auto front=std::sqrt(1.-d2);
            const auto point=f.center()*front+f.right()*east+f.up()*north;
            col=terrain(point,front,m,grain);
        }
    }
    };
    painter_.run(height,16,band);
}
void Map::dot(int x,int y,Color c) {
    if (x>=0 && y>=0 && x<width && y<height) image_[static_cast<std::size_t>(y)*width+x]=c;
}
void Map::line(Pos a,Pos b,Color color,int weight) {
    const auto n=std::max({std::abs(a.x-b.x),std::abs(a.y-b.y),1});
    for (int i=0;i<=n;++i) {
        const int x=a.x+(b.x-a.x)*i/n,y=a.y+(b.y-a.y)*i/n;
        for (int m=0;m<weight;++m) for (int j=0;j<weight;++j) dot(x+j-weight/2,y+m-weight/2,color);
    }
}
void Map::street(const RoadView& road) {
    const auto a=pixel(nodes.at(road.link.from)),b=pixel(nodes.at(road.link.to));
    const auto s=camera_.pixels_per_metre()*.25;
    auto dx=[=](int n){return roundi(n*s);};
    auto shift=[&](Pos p,int x,int y) {return Pos{p.x+dx(x),p.y+dx(y)};};
    const bool over=(nodes[road.link.from].x*nodes[road.link.to].x<0);
    const bool main=road.id==bridge;
    const bool open=road.link.passage.capacity!=0;
    const auto shade=over?0x68415bu:0xb57965u;
    const auto middle=over?(main?0xf79247u:0xc69177u):0xffedb6u;
    auto band=[&](int down,int w,Color c) {
        line(shift(a,0,down),shift(b,0,down),c,std::max(1,dx(w)));
    };
    if (over) {
        for (int i:{1,3}) {
            Pos p{a.x+(b.x-a.x)*i/4,a.y+(b.y-a.y)*i/4};
            line(shift(p,0,4),shift(p,0,16),0x31536c,std::max(1,dx(9)));
            line(shift(p,-2,4),shift(p,-2,16),0xb87056,std::max(1,dx(4)));
            line(shift(p,-7,17),shift(p,3,17),0x94e7dd);
        }
        band(5,14,shade);
        band(3,14,0xa15a4c);
        band(0,15,0x593c54);
    } else band(1,13,0xeeb681);
    band(0,12,middle);
    const auto span=std::max(std::abs(b.x-a.x),std::abs(b.y-a.y));
    if (span>5) for (int i=0;i<=span;++i) {
        const Pos p{a.x+(b.x-a.x)*i/span,a.y+(b.y-a.y)*i/span};
        if (over && i%std::max(2,dx(4))==0) {
            line(shift(p,-6,3),shift(p,6,-3),main?0xbb5543:0x956f71);
            line(shift(p,-5,4),shift(p,7,-2),main?0xffcf64:0xffdfac);
        } else if (!over && i%7==0) dot(p.x,p.y,0xf3c98e);
    }
    if (!over) return;
    for (int side:{-1,1}) {
        const auto l=shift(a,-side*6,side*3),r=shift(b,-side*6,side*3);
        for (int i=0;i<=4;++i) {
            const Pos p{l.x+(r.x-l.x)*i/4,l.y+(r.y-l.y)*i/4};
            line(p,shift(p,0,-7),shade,std::max(1,dx(3)));
            line(shift(p,0,-6),shift(p,0,-8),0xffdf8b,std::max(1,dx(2)));
        }
        line(shift(l,0,-4),shift(r,0,-4),shade,std::max(1,dx(2)));
        line(shift(l,0,-5),shift(r,0,-5),0xffe7a3);
    }
    if (!open) {
        const auto gate=Pos{(a.x+b.x)/2,(a.y+b.y)/2};
        for (int i=0;i<=16;++i) {
            const auto p=shift(gate,i-8,-i/2+4);
            line(shift(p,0,-5),shift(p,0,-10),i%6<3?0xfff1bd:0xdd3627,std::max(1,dx(2)));
        }
        line(gate,shift(gate,0,-20),0x672a39,std::max(1,dx(2)));
        line(shift(gate,0,-18),shift(gate,0,-18),0x992c33,std::max(1,dx(14)));
        line(shift(gate,0,-19),shift(gate,0,-19),0xe9382b,std::max(1,dx(12)));
        line(shift(gate,-3,-19),shift(gate,3,-19),0xfff2cd,std::max(1,dx(2)));
    }
}
void Map::sprite(Pos p,Tile tile,Id token,double scale,int layer) {
    const auto s=static_cast<float>(camera_.pixels_per_metre()*.25*scale);
    const meridian::pixels::Region region{{tile*Sheet::w,0,Sheet::w,Sheet::h},64.f,101.f};
    const meridian::pixels::Order order{static_cast<U>(layer),p.y,token};
    sprites_.add({region,order,static_cast<float>(p.x),static_cast<float>(p.y),s,s,
                  tile,1.f,true,static_cast<U>(token)});
}
void Map::blit(std::span<const meridian::pixels::Instance> items) {
    for (const auto& item:items) {
        const auto& palette=sheet_.colors[item.palette];
        const int x0=static_cast<int>(item.x),y0=static_cast<int>(item.y);
        const int right=std::min(width,x0+roundi(item.width)),bottom=std::min(height,y0+roundi(item.height));
        const double inv=Sheet::w/static_cast<double>(item.width);
        for (int y=std::max(y0,0);y<bottom;++y) {
            const U ty=std::min(Sheet::h-1,static_cast<U>((y-y0+.5)*inv));
            for (int x=std::max(x0,0);x<right;++x) {
                const U tx=std::min(Sheet::w-1,static_cast<U>((x-x0+.5)*inv));
                const Byte index=sheet_.indices[ty*Sheet::w*tiles+item.texels.x+tx];
                if (index==meridian::pixels::clear) continue;
                const U rgba=palette[index];
                dot(x,y,((rgba&255)<<16)|(rgba&0xff00)|((rgba>>16)&255));
            }
        }
    }
}
Pos Map::marker(const View& v,Id id,double fraction) const {
    if (const auto* actor=v.person(id)) {
        Cell at=actor->location;
        if (actor->journey) {
            const auto& j=*actor->journey;
            if (j.stage==meridian::Stage::moving) {
                at=position(j,&v.roads.at(j.link).link,v.now,fraction);
                const double lane=(static_cast<int>(id%3)-1)*.42;
                at.y+=lane;
            } else if (j.stage==meridian::Stage::queued || j.stage==meridian::Stage::blocked) {
                at.x-=.8*static_cast<double>((id-1)%4);
                at.y+=.55*static_cast<double>(id%2);
            }
        }
        return pixel(at);
    }
    const auto* anchor=v.surface.find(id);
    if (!anchor) return {-200,-200};
    const auto pos=camera_.project(anchor->direction);
    return {roundi(pos.pixel.x),roundi(pos.pixel.y)};
}
U Map::pick(int x,int y) const {
    if (x<0 || y<0 || x>=width || y>=height) return 0;
    const auto result=sprites_.pick(static_cast<U>(x),static_cast<U>(y),sheet_.atlas());
    return result?result->token:0;
}
void Map::paint(const View& v,double fraction,Id focus) {
    sprites_.begin(width,height);
    const auto origin=camera_.project({0,0,1});
    const auto unit=camera_.pixels_per_metre()*.25;
    if (origin.facing<0 || origin.pixel.x< -700 || origin.pixel.x>width+700 ||
        origin.pixel.y< -700 || origin.pixel.y>height+700) {
        static_cast<void>(sprites_.finish());
        return;
    }
    auto shadow=[&](Pos p,int sx,int sy) {
        const int w=roundi(unit*sx),h=roundi(unit*sy);
        for (int y=0;y<=2*h;++y) {
            const int row=w-w*std::abs(y-h)/std::max(1,h);
            const int cy=p.y+y-h/2;
            if (cy<0 || cy>=height) continue;
            for (int x=p.x-row+w/5;x<=p.x+row+w/5;++x) if (x>=0 && x<width) {
                auto& c=image_[static_cast<std::size_t>(cy)*width+x];
                c=mix(c,0x63365e,.32);
            }
        }
    };
    if (zoom_<4.0) {
        for (const auto& r:v.roads) if (!r.removed) street(r);
        auto plant=[&](Cell place,Tile t,double size=1.) {
            const auto xy=pixel(place);
            if (t!=skiff) shadow(xy,8,4);
            sprite(xy,t,0,size);
        };
        for (int side:{-1,1}) {
            const double d=side;
            for (int i=0;i<8;++i) {
                plant({d*(4.5+i),-9.7},(i%3)==0?oak:pine,.8+.14*(i%3));
                if (i%2) plant({d*12.7,i-3.},i%3?pine:oak);
            }
            for (int i=0;i<6;++i) {
                plant({d*(4.7+i*.63),9.2},i%3==2?oak:pine,.66+.16*(i%3));
                if (side>0) plant({d*12.5,4.65+.61*i},i%2?pine:oak,.88);
            }
        }
        plant({-5.4,-4.5},pine);plant({-4.1,-7.6},oak);
        plant({-4.6,4.2},oak);plant({-5.4,3.3},pine);
        plant({10.5,-2.4},pine);plant({5.3,-2.7},oak,.84);
        plant({11.5,1.2},pine);plant({5.7,6.3},pine);
        plant({-9.,-6.8},crate);plant({-11.,-.2},crate);
        plant({-6.8,2.7},crate);plant({6.5,4.1},crate);
        plant({.2,8.8},skiff);plant({-1.1,-11.},skiff,.76);
        plant({-15.7,4.4},skiff,.86);plant({15.2,-6.},skiff,.79);
        plant({-3.,1.3},flag);plant({3.,-1.2},flag);
        for (auto plot:v.plots) {
            const auto item=plot.id==granary?store:plot.id==oven?(v.active?lit_oven:oven_house):
                            plot.id==mill?mill_house:plot.id==market?tower:annex;
            const auto xy=marker(v,plot.id);
            shadow(xy,item==tower?19:item==annex?21:38,item==tower?9:item==annex?10:18);
            sprite(xy,item,plot.id);
        }
        for (const auto& actor:v.people) {
            const auto xy=marker(v,actor.id,fraction);
            shadow(xy,8,3);
            const auto sprite_type=actor.journey?cart:porter;
            sprite(xy,sprite_type,actor.id,1.,actor.id==focus?2:1);
        }
        if (v.active) {
            const auto at=marker(v,oven);
            for (int k=0;k<4;++k) {
                const int y=roundi((66.+static_cast<double>((v.now+static_cast<U>(k)*4)%16))*unit);
                const int x=roundi((13+k*1.5)*unit);
                line({at.x+x,at.y-y},{at.x+x+1,at.y-y},0xfffaea,std::max(1,roundi(unit*(k%3+2))));
            }
        }
    }
    blit(sprites_.finish());
    const auto center=marker(v,focus,fraction);
    if (v.surface.find(focus) && center.x>=0 && center.x<width && center.y>=0 && center.y<height) {
        const int lift=zoom_>=3.0?6:roundi((v.person(focus)?26:focus==market?98:67)*unit)+2;
        const int y=center.y-lift;
        for (int i=0;i<8;++i) {
            line({center.x-i,y-i},{center.x+i,y-i},0x25324a);
            if (i>1 && i<7) line({center.x-i+2,y-i},{center.x+i-2,y-i},0xffd24b);
        }
        if (zoom_>2.) {
            for (int i=0;i<5;++i)
                line({center.x-i,center.y},{center.x,center.y-i},i<3?0xffed8b:0x25324a);
            line({center.x-2,center.y},{center.x+2,center.y},0xffbb48,3);
        }
    }
}
std::span<const Color> Map::render(const View& v,double part,Id focus) {
    background();
    image_=land_;
    paint(v,part,focus);
    return image_;
}
} // namespace river::art
