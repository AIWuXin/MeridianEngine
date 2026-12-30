#pragma once
#include "street_session.hpp"
#include "text_board.hpp"

namespace lab::city {
class StreetPanel {
    static constexpr int width=346,height=263;
    using Board=TextBoard<width,height>;
    std::unique_ptr<Board> bitmap_;
    static constexpr U32 navy=0x102336,inner=0x183348,rule=0x304960,bright=0xfff5d9,
        muted=0xa4bbce,mint=0x69e2c7,gold=0xffbf5a,coral=0xff9269;
    pixels::Instance box{};
    bool uploaded{};
    U32 tick=UINT32_MAX,selection=no_node,rate=0,progress=0;
    U32 watched=UINT32_MAX;
    StreetFrame::Team team{};
    bool planned{};
    StreetJob job=StreetJob::none;
    U64 revision=0;
    static std::wstring n(U64 value) {
        auto s=std::to_wstring(value);
        for (auto k=static_cast<int>(s.size())-3;k>0;k-=3) s.insert(k,L",");
        return s;
    }
    static void paint(Board& b,const StreetFrame* frame,U32 selected,U32 speed,StreetStatus state) {
        const auto right=[&](int y,const std::wstring& s,U32 ink,int size=14,bool bold=false) {
            b.label(width-16,y,s,ink,size,bold,TA_RIGHT);
        };
        b.fill(0,0,width,height,navy);
        b.fill(5,0,width-10,3,mint);
        const bool global=frame && frame->team.goal;
        b.label(16,13,global?L"双岸  ·  全球联动":L"双岸  ·  十万人通勤",bright,19,true);
        b.fill(16,45,width-32,1,rule);
        b.fill(0,223,width,height-223,inner);
        if (!frame || state.busy!=StreetJob::none) {
            auto op=state.busy;
            b.label(16,65,op==StreetJob::compare?L"正在重放另一种通行方案":
                op==StreetJob::seek?L"正在按原有顺序推进交通":
                op==StreetJob::save?L"正在保存行程":op==StreetJob::load?L"正在核对存档":
                L"正在连接住宅、街道和桥梁",bright,17,true);
            if (state.goal) {
                b.label(16,106,n(state.processed)+L" / "+n(state.goal)+L" 步",mint,16);
                b.fill(16,145,width-32,6,rule);
                int w=static_cast<int>(std::min(state.processed,state.goal)*(width-32)/state.goal);
                if (w) b.fill(16,145,w,6,mint);
            }
            b.label(16,234,L"可继续移动镜头",muted,14);
            return;
        }
        auto& f=*frame;
        const bool done=!global && f.tick==StreetDay::duration;
        const auto date=global?L"   "+n(f.tick?(f.tick-1)/6000+1:1)+L" 天  "+n(f.tick?(f.tick-1)%6000+1:0)+L" 步":L"   第 "+n(f.tick)+L" 步";
        right(17,done?L"全员到家":(speed==recording?L"实录":speed?n(speed)+L"×":L"暂停")+date,muted);
        b.label(16,57,f.leg?L"返家":L"上工",bright,16,true);
        right(57,f.closed?L"主桥封闭 · 绕行北桥":f.disruption?L"主桥开放 · 临时封桥组":L"主桥全程开放",
            f.closed?coral:gold,15,true);
        b.label(16,85,L"行进  "+n(f.count.moving),mint,16,true);
        right(85,L"排队  "+n(f.count.queued),coral,16,true);
        b.fill(16,113,width-32,5,rule);
        const auto extent=[&](U32 count) {
            return static_cast<int>((width-32)*U64{count}/std::max(1u,f.residents()));
        };
        auto arrived=extent(f.arrived),sent=extent(f.sent);
        if (arrived) b.fill(16,113,arrived,5,mint);
        if (sent>arrived) b.fill(16+arrived,113,sent-arrived,5,gold);
        b.label(16,124,(f.leg?L"已回家  ":L"已到岗  ")+n(f.arrived),bright,14);
        right(124,L"未出发  "+n(f.residents()-f.sent),muted);
        b.fill(16,151,width-32,1,rule);
        if (selected<f.residents()) {
            auto& d=f.addresses->at(selected);
            b.label(16,161,L"居民  "+n(selected+1),bright,16,true);
            const auto* m=f.find(selected);
            auto place=m?(m->queued()?L"排队":L"在途"):f.at_job(selected)?L"已到岗":L"在家";
            auto waited=m?m->waited:f.watch==selected?f.watched.wait:0;
            right(161,std::wstring(place)+(waited?L"   等候 "+n(waited)+L" 步":L""),gold,15,true);
            b.label(16,190,L"住处 #"+std::to_wstring(d.house)+L"    工位 #"+std::to_wstring(d.work),muted,14);
            if (global && f.watch==selected) {
                const auto& w=f.team;
                auto label=L"组 "+n(w.id+1)+L"   到岗 "+n(w.arrived)+L"/4   ";
                if (w.finish) label+=(w.finish>w.due?L"迟交 ":L"完工 ")+n(w.finish);
                else if (w.value) label+=n(w.value)+L" / "+n(w.goal);
                else if (w.ticket) label+=L"运单 #"+n(w.ticket);
                else label+=L"等待开工";
                b.label(16,234,label,w.finish>w.due?coral:mint,14,true);
            } else b.label(16,234,L"Tab  换人     T  跟随     X  返回统计",mint,14,true);
        } else {
            b.label(16,162,L"主桥队列  "+n(f.lines[0]+f.lines[1]),bright,15,true);
            right(162,L"北桥队列  "+n(f.lines[2]+f.lines[3]),bright,15,true);
            if (global) {
                b.label(16,190,L"四万名通勤者  ·  一万组协作工序",muted,14);
                b.label(16,234,L"T  跟随居民    N  乡镇    4  星球    W  退出",mint,14,true);
            } else {
                b.label(16,190,L"本程已抵达者共等候  "+n(f.totals.waits)+L"  人步",muted,14);
                b.label(16,234,L"8  北桥     9  返程     C  对照     7  退出",mint,14,true);
            }
        }
    }
public:
    static constexpr U32 recording=UINT32_MAX;
    void invalidate() noexcept {uploaded=false;}
    bool contains(Point p) const noexcept {
        return uploaded && p.x>=box.x && p.y>=box.y && p.x<box.x+box.width && p.y<box.y+box.height;
    }
    void render(d3d11::Renderer& gpu,Viewport view,const StreetFrame* f,U32 chosen,U32 speed,
                StreetStatus state={StreetJob::none}) {
        if (!uploaded || tick!=(f?f->tick:UINT32_MAX) || chosen!=selection || rate!=speed ||
            state.busy!=job || state.revision!=revision || progress!=state.processed ||
            (f && (f->watch!=watched || f->team!=team || f->disruption!=planned))) {
            if (!bitmap_) bitmap_=std::make_unique<Board>();
            auto& b=*bitmap_;
            paint(b,f,chosen,speed,state);
            b.finish();
            if (uploaded) gpu.update_canvas({0,0,width,height},{b.bits,width*height});
            else gpu.canvas(width,height,{b.bits,width*height});
            tick=f?f->tick:UINT32_MAX;
            watched=f?f->watch:UINT32_MAX;
            team=f?f->team:StreetFrame::Team{};
            planned=f && f->disruption;
            selection=chosen;
            rate=speed;
            job=state.busy;
            revision=state.revision;
            progress=state.processed;
            uploaded=true;
        }
        auto s=std::min({1.,std::max(1.,view.width*.49-8)/width,std::max(1.,view.height*.65-8)/height});
        box={12,12,static_cast<float>(std::max(1.,std::round(width*s))),
            static_cast<float>(std::max(1.,std::round(height*s))),{0,0,width,height},0,1};
        gpu.overlay({&box,1});
    }
};
} // namespace lab::city
