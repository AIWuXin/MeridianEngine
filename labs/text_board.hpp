#pragma once
#include "metrics.hpp"
#include <meridian/d3d11.hpp>
#include <map>
#include <memory>
#include <string>

// GDI creates text only in this Windows lab. The renderer accepts an
// ordinary RGBA array. All sizes are known before creating the bitmap.
namespace lab {
template<int width,int height>
struct TextBoard {
    using U32=std::uint32_t;
    HDC dc=CreateCompatibleDC(nullptr);
    HBITMAP dib{};
    HGDIOBJ prior{};
    U32* bits{};
    std::map<std::pair<int,bool>,HFONT> fonts;
    TextBoard() {
        require(dc!=nullptr,"cannot prepare inspector");
        BITMAPINFO spec{};
        auto& h=spec.bmiHeader;
        h.biSize=sizeof(h); h.biWidth=width; h.biHeight=-height;
        h.biPlanes=1; h.biBitCount=32; h.biCompression=BI_RGB;
        void* data=nullptr;
        dib=CreateDIBSection(dc,&spec,DIB_RGB_COLORS,&data,nullptr,0);
        if (!dib) { DeleteDC(dc); throw std::runtime_error("inspector bitmap"); }
        prior=SelectObject(dc,dib);
        if (!prior) {
            DeleteObject(dib); DeleteDC(dc);
            throw std::runtime_error("cannot select HUD image");
        }
        bits=static_cast<U32*>(data);
        SetBkMode(dc,TRANSPARENT);
    }
    TextBoard(const TextBoard&)=delete;
    TextBoard& operator=(const TextBoard&)=delete;
    ~TextBoard() {
        SelectObject(dc,prior);
        DeleteObject(dib);
        DeleteDC(dc);
        for (auto& entry:fonts) if (entry.second) DeleteObject(entry.second);
    }
    static COLORREF color(U32 value) {return meridian::pixels::rgba(value)&0xffffffu;}
    void fill(int x,int y,int w,int h,U32 ink) {
        RECT region{x,y,x+w,y+h};
        SetBkColor(dc,color(ink));
        ExtTextOutW(dc,0,0,ETO_OPAQUE,&region,nullptr,0,nullptr);
    }
    void label(int x,int y,const std::wstring& line,U32 ink,int size=15,bool bold=false,
               UINT align=TA_LEFT) {
        auto& font=fonts[{size,bold}];
        if (!font) font=CreateFontW(-size,0,0,0,bold?FW_BOLD:FW_NORMAL,FALSE,FALSE,FALSE,
            DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,
            DEFAULT_PITCH,L"Microsoft YaHei UI");
        require(font!=nullptr,"inspector font");
        auto old=SelectObject(dc,font);
        require(old!=nullptr && old!=HGDI_ERROR,"cannot select inspector font");
        SetTextColor(dc,color(ink));
        SetTextAlign(dc,align|TA_TOP);
        const auto ok=TextOutW(dc,x,y,line.c_str(),static_cast<int>(line.size()));
        SelectObject(dc,old);
        // fonts owns this handle until the board is retired. Every size
        // and weight can occur many times in a single redraw.
        require(ok!=0,"cannot paint inspector label");
    }
    void finish() {
        require(GdiFlush()!=FALSE,"cannot flush inspector labels");
        for (int i=0;i<width*height;++i) bits[i]=meridian::pixels::rgba(bits[i]&0xffffffu);
        for (int y=0;y<5 && y<height;++y) for (int x=0;x<5-y && x<width;++x) {
            bits[y*width+x]=bits[(y+1)*width-x-1]=0;
            bits[(height-y-1)*width+x]=bits[(height-y)*width-x-1]=0;
        }
    }
};
} // namespace lab
