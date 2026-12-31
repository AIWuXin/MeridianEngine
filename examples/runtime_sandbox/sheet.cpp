#include "art.hpp"
#include <algorithm>
#include <array>
#include <cmath>

namespace river::art {
namespace {
using namespace meridian::pixels;
// All material indices fit a single 16-entry palette. Air is transparent.
constexpr Byte ink=0,slate=1,blue=2,glass=3,stone=4,sand=5,cream=6,ox=7,red=8,
               coral=9,amber=10,sun=11,fir=12,leaf=13,lime=14,white=15;
struct Pen {
    Sheet& sheet;
    Tile tile;
    U state=0x2aa79d21;
    int noise(int n) {
        state=state*1664525u+1013904223u;
        return static_cast<int>((state>>9)%static_cast<U>(n));
    }
    void p(int x,int y,Byte c) {
        x+=64;y+=101;
        if (x>=0 && y>=0 && x<128 && y<128)
            sheet.indices[static_cast<U>(y)*Sheet::w*tiles+tile*Sheet::w+static_cast<U>(x)]=c;
    }
    void rect(int x,int y,int w,int h,Byte c) {
        for (int j=0;j<h;++j) for (int i=0;i<w;++i) p(x+i,y+j,c);
    }
    void line(int x,int y,int a,int b,Byte c) {
        const int n=std::max({1,std::abs(a-x),std::abs(b-y)});
        for (int i=0;i<=n;++i) p(x+(a-x)*i/n,y+(b-y)*i/n,c);
    }
    void oval(int x,int y,int w,int h,Byte c) {
        for (int i=-h;i<=h;++i) {
            const int d=static_cast<int>(w*std::sqrt(1.-double(i*i)/(h*h)));
            rect(x-d,y+i,2*d+1,1,c);
        }
    }
    void poly(std::initializer_list<Pos> shape,Byte c) {
        int top=1000,bottom=-1000;
        for (auto a:shape){top=std::min(top,a.y);bottom=std::max(bottom,a.y);}
        for (int y=top;y<=bottom;++y) {
            int l=1000,r=-1000;
            Pos a=*(shape.end()-1);
            for (auto b:shape) {
                if (a.y!=b.y && y>=std::min(a.y,b.y) && y<=std::max(a.y,b.y)) {
                    const int x=a.x+(b.x-a.x)*(y-a.y)/(b.y-a.y);
                    l=std::min(l,x);r=std::max(r,x);
                }
                a=b;
            }
            if (l<=r) rect(l,y,r-l+1,1,c);
        }
    }
    void pennant(int x,int y) {
        rect(x,y,2,18,ox);
        rect(x,y,1,18,amber);
        poly({{x+1,y},{x+8,y+1},{x+16,y-2},{x+10,y+5},{x+1,y+6}},red);
        line(x+2,y,x+9,y+1,coral);
        rect(x-1,y-2,3,2,sun);
    }
    void window(int x,int y,int side,bool lit) {
        for (int j=-3;j<=3;++j) {
            const auto base=y-j*side/2;
            rect(x+j,base-9,1,10,ink);
            if (std::abs(j)<3) rect(x+j,base-8,1,7,lit?amber:blue);
            if (j==-1 || j==1) rect(x+j,base-7,1,3,lit?sun:glass);
            p(x+j,base-5,slate);
            if (!j) rect(x,base-9,1,9,ink);
            rect(x+j,base+1,1,2,side<0?sand:stone);
            p(x+j,base,white);
        }
        rect(x-5,y-7+side*2,2,7,side<0?blue:slate);
        rect(x+4,y-7-side*2,2,7,side<0?blue:slate);
    }
    void house(int w,int h,bool shop,bool lit) {
        const int d=w/2,roof=w/2,base=d-h;
        // Distinct lit and shadow planes, stepped footings and lintels.
        for (int x=-w;x<=w;++x) {
            const int y=d-std::abs(x)/2;
            rect(x,y-h,1,h,x<=0?cream:sand);
            rect(x,y-3,1,3,x<=0?sand:stone);
            p(x,y,slate);
            p(x,y-4,white);
            rect(x,y-h,1,3,x<=0?stone:ox);
            if (h>=30) {
                rect(x,y-17,1,2,x<=0?sand:stone);
                p(x,y-18,white);
            }
            if (noise(4)==0) p(x,y-5-noise(h-10),x<=0?sand:stone);
        }
        for (int i=0;i<h-5;i+=5) {
            rect(-3,d-6-i,3,2,sand);rect(0,d-6-i,2,2,stone);
            p(-1,d-6-i,white);
        }
        const int hinge=-d,door=d/2-2;
        for (int x=-5;x<=5;++x) {
            const int y=door+x/2;
            rect(hinge+x,y-13,1,15,ox);
            rect(hinge+x,y-12,1,11,ink);
            if (std::abs(x)<5) rect(hinge+x,y-10,1,11,lit?coral:blue);
            if (x%3==0) rect(hinge+x,y-9,1,9,lit?amber:slate);
            rect(hinge+x,y+1,1,2,stone);
            p(hinge+x,y+1,white);
        }
        p(hinge+2,door-4,sun);
        for (int x=7;x<w-4;x+=11) {
            window(x,d-x/2-6,1,lit);
            if (h>30) window(x,d-x/2-21,1,false);
        }
        if (w>=30) {
            window(-w+6,3-6,-1,false);window(-6,d-9,-1,false);
            if (h>30) {window(-w+6,3-21,-1,false);window(-6,d-24,-1,true);}
        }
        const Pos peak{-d,base-d/2-roof};
        poly({{-w,-h},{0,base},{peak.x,peak.y}},cream);
        // A tiled roof with its ridge parallel to the long wall.
        const int rise=roof+d/2;
        poly({{peak.x,peak.y},{d,peak.y-d},{w+2,-h},{1,base+1}},ox);
        for (int y=1;y<=rise;++y) {
            const int left=1-y*(d+1)/rise;
            for (int u=0;u<=w+1;++u) {
                const int v=u+(y/4%2)*3;
                Byte c=y%4==0?red:coral;
                if (v%6==0) c=red;
                else if (v%6==2 && y%4<2) c=amber;
                else if (noise(11)==0) c=red;
                p(left+u,base-y-u/2,c);
            }
        }
        for (int j=-2;j<=1;++j) {
            const Byte c=j==1?ox:j==-2?amber:red;
            line(-w-2,-h+1+j,peak.x,peak.y+j,c);
            line(peak.x,peak.y+j,1,base+2+j,c);
            line(peak.x,peak.y+j,d+2,peak.y-d+j,c);
        }
        line(1,base+1,w+3,-h,ox);
        line(1,base+2,w+3,-h+1,slate);
        if (w>24) {
            const int f=peak.y+roof-2;
            oval(peak.x,f,6,6,ox);oval(peak.x,f,5,5,amber);
            oval(peak.x,f,4,4,white);
            line(peak.x,f,peak.x,f-3,ink);line(peak.x,f,peak.x+2,f+1,ink);
            const int cx=w/3,cy=peak.y-5;
            rect(cx,cy,7,14,stone);rect(cx,cy,4,12,cream);
            rect(cx-1,cy,9,3,ox);rect(cx-1,cy,8,1,amber);
            rect(cx,cy+3,3,1,sun);
        }
        if (shop) {
            for (int i=0;i<25;++i) {
                const int x=-d-12+i,y=door+i/2-22;
                const bool bright=(i/4)%2!=0;
                for (int j=0;j<8;++j) p(x-j,y+j/2,bright?white:coral);
                rect(x-7,y+4,1,4,bright?sand:red);
                p(x-7,y+8,ox);
            }
            for (int i=-1;i<=1;++i) {
                const int x=-d-10+i*6,y=door+3+i*3;
                rect(x,y-4,6,6,ox);rect(x,y-4,5,4,amber);
                rect(x,y-4,3,1,sun);
            }
        }
    }
    void lighthouse() {
        for (int y=0;y<64;++y) {
            const int r=14-y/12;
            const bool stripe=y/11%2;
            oval(0,-y,r,4,stripe?ox:stone);
            oval(-3,-y,r-3,4,stripe?red:cream);
            rect(-r+2,-y,3,1,stripe?coral:white);
        }
        for (int y:{-15,-37,-57}) {
            rect(-2,y,5,8,ox);rect(-1,y+1,3,6,ink);p(-1,y+2,glass);
        }
        oval(0,-63,18,6,ink);oval(0,-66,18,5,slate);
        oval(0,-68,17,4,white);oval(0,-69,16,4,blue);
        rect(-9,-84,19,16,ink);
        for (int x:{-8,-2,4}) {rect(x,-83,5,14,amber);rect(x+1,-82,3,10,sun);}
        poly({{-14,-84},{0,-95},{14,-84}},red);
        poly({{-12,-84},{0,-95},{-3,-84}},amber);
        rect(-14,-85,29,2,ox);rect(0,-99,1,6,slate);
        rect(-1,-100,3,3,sun);
        for (int x=-16;x<17;x+=4) rect(x,-70,1,7,slate);
        line(-16,-70,0,-67,slate);line(0,-67,16,-70,slate);
    }
    void tree(bool tall) {
        rect(-2,-12,5,13,ox);rect(-1,-11,2,11,amber);
        if (tall) {
            for (int y=-50;y<-6;++y) {
                const int w=std::min((y+51)/4,(-y+2)/2);
                for (int x=-w;x<=w;++x) {
                    const int tone=x*2+noise(6);
                    p(x,y,tone<-4?lime:tone<2?leaf:tone<10?fir:ink);
                }
            }
        } else {
            for (int i=0;i<12;++i) {
                const int x=noise(21)-10,y=-12-i;
                oval(x,y,8,7,fir);oval(x-1,y-2,7,5,leaf);
                oval(x-3,y-4,4,3,lime);
                for (int j=0;j<10;++j) p(x-5+noise(10),y-noise(6),noise(3)?leaf:sun);
            }
        }
    }
    void package(int x,int y) {
        rect(x-5,y-9,11,10,ox);rect(x-4,y-8,9,8,coral);
        rect(x-4,y-7,6,7,amber);rect(x-4,y-8,9,2,sun);
        rect(x-1,y-8,2,8,sand);rect(x+2,y-2,2,1,red);
    }
    void carrier(bool loaded) {
        rect(-4,-5,3,6,ink);rect(1,-5,4,6,ink);
        rect(-5,-11,10,8,ink);rect(-4,-10,8,6,blue);
        rect(-4,-10,2,5,glass);rect(1,-10,1,6,sun);
        rect(-6,-8,2,4,cream);rect(-5,-9,10,2,ox);
        oval(0,-15,6,6,ink);rect(-4,-17,9,7,sand);
        rect(-4,-16,7,5,cream);rect(0,-15,1,2,ink);rect(4,-15,1,2,ink);
        rect(1,-11,2,1,coral);
        oval(-1,-19,6,4,ink);oval(-1,-19,5,3,blue);
        line(-4,-21,1,-21,glass);rect(-6,-18,13,2,slate);rect(0,-19,3,2,sun);
        if (loaded) {package(-6,-4);rect(-7,-8,3,2,cream);}
    }
    void boat() {
        poly({{-27,3},{-15,9},{10,7},{27,-5},{12,0}},slate);
        poly({{-27,0},{-12,7},{10,5},{27,-7},{1,-8}},ox);
        poly({{-26,-2},{-12,4},{9,2},{26,-9},{10,-11}},coral);
        line(-27,-3,-11,4,cream);line(-11,4,9,2,white);line(9,2,28,-10,white);
        rect(0,-43,2,42,ox);
        poly({{-1,-42},{-2,-8},{-22,-4}},cream);
        poly({{3,-38},{20,-12},{4,-9}},white);
        line(-20,-5,-1,-9,sand);
        poly({{-1,-43},{-13,-41},{-1,-38}},red);
        for (int x=-20;x<12;x+=6) rect(x,6+x/8,2,1,glass);
    }
    void blades() {
        for (auto a:std::array<Pos,4>{{{24,11},{-11,24},{-24,-11},{11,-24}}}) {
            const int x=-6,y=-38,u=a.x/4,v=a.y/4;
            poly({{x+u,y+v},{x+a.x,y+a.y},{x+a.x-v,y+a.y+u},{x+u-v,y+v+u}},white);
            line(x,y,x+a.x,y+a.y,ox);
            line(x+u-v,y+v+u,x+a.x-v,y+a.y+u,sand);
            line(x+u*3,y+v*3,x+u*3-v,y+v*3+u,stone);
        }
        oval(-6,-38,4,4,ox);oval(-7,-39,2,2,amber);
    }
};
}
Sheet::Sheet():indices(static_cast<std::size_t>(w)*h*tiles,meridian::pixels::clear) {
    for (U i=0;i<tiles;++i) {
        auto& pal=colors[i];
        pal={0x192c48,0x334d73,0x236da5,0x6ed3e9,0xab8180,0xe7b894,0xffe4b8,0x803c46,
             0xcd4137,0xf36338,0xffad4a,0xffe58c,0x155952,0x469451,0xafd550,0xfff5d9};
        if (i==store || i==annex) {
            pal[7]=0x283959;pal[8]=0x185477;pal[9]=0x127ba6;pal[10]=0x3bb2c3;
        }
        if (i==lit_oven) {pal[3]=0xffcb59;pal[6]=0xffeda2;}
        for (auto& c:pal) c=meridian::pixels::rgba(c);
    }
    Pen{*this,store}.house(34,34,false,false);
    Pen{*this,oven_house}.house(34,28,true,false);
    Pen{*this,lit_oven}.house(34,28,true,true);
    Pen wind{*this,mill_house};
    wind.house(22,29,false,false);wind.blades();
    Pen{*this,tower}.lighthouse();
    Pen{*this,annex}.house(18,20,false,false);
    Pen{*this,pine}.tree(true);
    Pen{*this,oak}.tree(false);
    Pen stack{*this,crate};
    stack.package(2,-4);stack.package(-4,0);stack.package(5,1);
    Pen{*this,skiff}.boat();
    Pen{*this,cart}.carrier(true);
    Pen{*this,porter}.carrier(false);
    Pen{*this,flag}.pennant(0,-20);
}
} // namespace river::art
