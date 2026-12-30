#pragma once
#include "text_board.hpp"
#include "visit_trial.hpp"
#include <optional>
#include <tuple>
#include <string>

namespace lab::visits {
enum class Button { none,close,pause,restart,well };
class Panel {
    static constexpr int w=348,h=340,bottom=291;
    using Board=TextBoard<w,h>;
    std::unique_ptr<Board> bitmap_;
    static constexpr U32 navy=0x102336,inner=0x183348,rule=0x304960,bright=0xfff5d9,
        muted=0xacc4d5,mint=0x69e2c7,gold=0xffbf5a,coral=0xff9269;
    using Stamp=std::tuple<U64,bool,U32,U32>;
    std::optional<Stamp> stamp;
    pixels::Instance box{};
    static std::wstring n(U64 number) {
        auto out=std::to_wstring(number);
        for (auto i=static_cast<int>(out.size())-3;i>0;i-=3) out.insert(i,L",");
        return out;
    }
    static void draw(Board& b,const Trial& t) {
        const auto& a=t.original;
        const auto& p=t.plan;
        const auto ac=a.flow.counts(),pc=p.flow.counts();
        const auto count=t.demand.size();
        const bool finished=!t.running();
        b.fill(0,0,w,h,navy); b.fill(6,0,w-12,3,mint);
        b.label(15,12,L"取水对照",bright,20,true);
        b.label(115,17,n(count)+L" 人  ·  "+n(t.now())+L" 步",muted,14);
        b.label(w-46,16,finished?(pc.stalled || ac.stalled?L"断路":L"完成"):
            t.paused?L"已暂停":L"试验中",finished && pc.stalled?coral:gold,14,true,TA_RIGHT);
        b.label(w-12,8,L"×",muted,24,false,TA_RIGHT);
        b.fill(15,46,w-30,1,rule);
        b.label(15,56,L"同批出发",muted,14);
        b.label(199,55,L"开启时",muted,15,true,TA_RIGHT);
        b.label(w-16,55,L"当前规划",mint,15,true,TA_RIGHT);
        auto row=[&](int y,const wchar_t* label,U64 before,U64 after,U32 color) {
            b.label(15,y,label,muted,14);
            b.label(199,y-1,n(before),bright,15,false,TA_RIGHT);
            b.label(w-16,y-1,n(after),color,15,true,TA_RIGHT);
        };
        row(85,L"已取水",a.completed,p.completed,mint);
        b.fill(15,111,w-30,4,rule);
        b.fill(15,111,static_cast<int>(U64{w-30}*p.completed/count),4,mint);
        row(126,L"在路上",ac.moving,pc.moving,bright);
        row(153,L"正排队",ac.queued,pc.queued,pc.queued?gold:bright);
        row(180,L"步行人步",a.walking,p.walking,bright);
        row(207,L"等待人步",a.waiting,p.waiting,bright);
        b.fill(15,235,w-30,1,rule);
        const auto old=a.outcome().elapsed,cur=p.outcome().elapsed;
        if (ac.stalled || pc.stalled) {
            b.label(15,244,L"断路滞留   原 "+n(ac.stalled)+L" 人   现 "+n(pc.stalled)+L" 人",coral,15,true);
        } else if (old==cur) {
            b.label(15,244,L"累计耗时相同",muted,15,true);
        } else {
            const auto save=cur<old;
            b.label(15,244,(save?L"累计节省  ":L"累计多用  ")+n(save?old-cur:cur-old)+
                L" 人步",save?mint:coral,15,true);
        }
        if (t.revised_at) b.label(w-15,246,n(t.revised_at)+L" 步变更",muted,13,false,TA_RIGHT);
        b.label(15,268,L"金条表示排队    加井会更改规划，可撤销",muted,13);
        auto button=[&](int x,int width,const wchar_t* title,U32 fill,U32 text) {
            b.fill(x,bottom,width,34,fill);
            b.label(x+width/2,bottom+6,title,text,15,true,TA_CENTER);
        };
        button(15,78,finished?L"已停止":t.paused?L"继续":L"暂停",inner,finished?muted:bright);
        button(101,105,L"两组重跑",inner,mint);
        button(214,w-229,L"加井并重跑",gold,navy);
    }
public:
    void invalidate() noexcept {stamp.reset();}
    bool contains(planet::Point p) const noexcept {
        return stamp && p.x>=box.x && p.y>=box.y &&
            p.x<box.x+box.width && p.y<box.y+box.height;
    }
    Button hit(planet::Point p) const noexcept {
        if (!contains(p)) return Button::none;
        const auto x=static_cast<int>((p.x-box.x)*w/box.width);
        const auto y=static_cast<int>((p.y-box.y)*h/box.height);
        if (x>=w-41 && y<=44) return Button::close;
        if (y<bottom || y>=bottom+34) return Button::none;
        if (x>=15 && x<93) return Button::pause;
        if (x>=101 && x<206) return Button::restart;
        if (x>=214 && x<w-15) return Button::well;
        return Button::none;
    }
    planet::Point at(double x,double y) const noexcept {
        return {box.x+x*box.width/w,box.y+y*box.height/h};
    }
    void render(d3d11::Renderer& gpu,planet::Viewport view,const Trial& trial) {
        const auto key=Stamp(trial.now(),trial.paused,trial.edits,trial.replays);
        if (!stamp || *stamp!=key) {
            if (!bitmap_) bitmap_=std::make_unique<Board>();
            auto& b=*bitmap_;
            draw(b,trial);
            b.finish();
            if (stamp) gpu.update_canvas({0,0,w,h},{b.bits,w*h});
            else gpu.canvas(w,h,{b.bits,w*h});
            stamp=key;
        }
        const auto scale=std::min({1.,std::max(1.,view.width*.46-12)/w,
            std::max(1.,view.height*.86-12)/h});
        box={12,12,static_cast<float>(std::max(1.,std::round(w*scale))),
             static_cast<float>(std::max(1.,std::round(h*scale))),{0,0,w,h},0,1};
        gpu.overlay({&box,1});
    }
};
} // namespace lab::visits
