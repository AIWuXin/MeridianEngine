#pragma once

#include "reasons.hpp"
#include "text_board.hpp"
#include <meridian/d3d11.hpp>
#include <algorithm>
#include <cmath>
#include <future>
#include <memory>
#include <string>

// Host-side text rasterization only. The public renderer only sees a
// straight-alpha canvas. Nothing in the SDK knows about a test city.
namespace lab {
class ProofPanel {
    static constexpr int width=428,height=456,rows=193,controls=405;
    static constexpr U32 navy=0x102336,inner=0x172e44,rule=0x304960,bright=0xfff5d9,
        muted=0xa4bbce,mint=0x69e2c7,gold=0xffbf5a,coral=0xff9269;
    std::future<std::unique_ptr<reasons::PolicyPair>> task_;
    std::unique_ptr<reasons::PolicyPair> pair_;
    U32 worker_=UINT32_MAX,painted_=UINT32_MAX;
    bool dirty_{true},shown_{};
    pixels::Instance box_{};
    using Board=TextBoard<width,height>;
    std::unique_ptr<Board> bitmap_;
    static std::wstring n(U64 value) {return std::to_wstring(value);}
    static std::wstring difference(U64 a,U64 b) {
        if (a==b) return L"0";
        return b>a?L"+"+n(b-a):L"−"+n(a-b);
    }
    static std::wstring name(LinkId edge) {return edge==0?L"主桥":edge==2?L"北桥":L"渡口";}
    void draw(Board& b) const {
        b.fill(0,0,width,height,0x081423);
        b.fill(2,2,width-4,height-4,rule);
        b.fill(3,3,width-6,height-6,navy);
        b.fill(21,21,5,17,mint);
        b.fill(30,15,5,23,gold);
        b.fill(39,25,5,13,coral);
        b.label(55,12,L"工序追溯",bright,21,true);
        b.label(163,19,L"双岸  /  同一天的两次重放",muted,13);
        b.label(400,11,L"×",muted,23,false,TA_CENTER);
        if (!pair_) {
            b.label(width/2,188,L"正在重放四万人的通勤…",bright,18,true,TA_CENTER);
            b.label(width/2,225,L"只比较主桥开闭，当前模拟继续运行",muted,14,false,TA_CENTER);
            return;
        }
        const auto team=worker_/4;
        const auto open=pair_->open.describe(team),closed=pair_->closed.describe(team);
        b.label(21,52,L"第 "+n(team+1)+L" 组    ·    目标 "+n(open.target),bright,15,true);
        b.label(406,53,L"期限  "+n(reasons::deadline)+L" 步",gold,14,true,TA_RIGHT);
        const auto span=std::max<U64>({1000,open.finish+30,closed.finish+30});
        auto offset=[&](U64 at){return static_cast<int>(206*at/span);};
        for (int i=0;i<2;++i) {
            const auto t=i?closed.finish:open.finish;
            const auto y=88+32*i;
            const auto ink=t>reasons::deadline?coral:mint;
            b.label(21,y-8,i?L"途中封桥":L"全程通行",muted,14);
            b.fill(95,y,206,8,rule);
            b.fill(95,y,offset(t),8,ink);
            b.label(348,y-9,n(t),bright,16,true,TA_RIGHT);
            const auto delta=difference(reasons::deadline,t);
            b.label(406,y-8,delta,ink,15,true,TA_RIGHT);
        }
        b.fill(95+offset(reasons::deadline),82,2,52,gold);
        b.fill(20,148,388,1,rule);
        b.label(25,160,L"运单",muted,14);
        b.label(147,160,L"通行时到岗",muted,14,false,TA_CENTER);
        b.label(268,160,L"封桥后到岗",muted,14,false,TA_CENTER);
        b.label(402,160,L"相差",muted,14,false,TA_RIGHT);
        for (U32 i=0;i<4;++i) {
            const auto& a=open.people[i];
            const auto& c=closed.people[i];
            const bool marked=worker_%4==i;
            const int y=rows+static_cast<int>(i)*33;
            if (marked) {b.fill(13,y-5,402,32,0x23435a);b.fill(13,y-5,3,32,gold);}
            if (c.lost_place) b.fill(81,y+7,5,5,coral);
            b.label(25,y,L"#"+n(team*4+i+1),marked?gold:bright,14,marked);
            b.label(147,y,name(a.link)+L"  "+n(a.joined),bright,15,false,TA_CENTER);
            b.label(268,y,name(c.link)+L"  "+n(c.joined),bright,15,false,TA_CENTER);
            const auto ink=c.joined>a.joined?coral:c.joined<a.joined?mint:muted;
            b.label(402,y,difference(a.joined,c.joined),ink,15,true,TA_RIGHT);
        }
        const auto& a=open.people[worker_%4];
        const auto& c=closed.people[worker_%4];
        b.fill(13,324,402,68,inner);
        const auto impact=c.lost_place?n(c.lost_place)+L" 撤出主桥队列":L"未被撤出队列";
        b.label(23,333,n(c.start)+L" 发运   ›   "+impact+L"   ›   "+n(c.entered)+L" 进入"+name(c.link),
            bright,14,true);
        b.label(23,362,L"等待 "+n(a.wait)+L" → "+n(c.wait)+L"   移动 "+
            n(a.joined-a.start-a.wait)+L" → "+n(c.joined-c.start-c.wait)+L"   全组完工 "+
            difference(open.finish,closed.finish)+L" 步",muted,14);
        const wchar_t* buttons[]={L"上一组",L"下一组",L"封桥样例",L"跟随此人"};
        for (int i=0;i<4;++i) {
            const int x=17+i*100;
            b.fill(x,controls,94,33,i==3?mint:rule);
            b.label(x+47,controls+6,buttons[i],i==3?navy:bright,14,i==3,TA_CENTER);
        }
    }

public:
    bool visible() const noexcept {return shown_;}
    bool ready() const noexcept {return pair_!=nullptr;}
    U32 worker() const noexcept {return worker_;}
    void choose(U32 person) {
        if (person==UINT32_MAX && pair_) person=pair_->witness;
        if (worker_!=person) {worker_=person;dirty_=true;}
    }
    void open(U32 person=UINT32_MAX) {
        if (!pair_ && !task_.valid())
            task_=std::async(std::launch::async,[]{return std::make_unique<reasons::PolicyPair>();});
        choose(person);
        if (!shown_) painted_=UINT32_MAX; // Another panel can own the shared canvas.
        shown_=dirty_=true;
    }
    void hide() noexcept {shown_=false;}
    void step(bool forward) {
        if (pair_) choose((worker_+(forward?4:reasons::people-4))%reasons::people);
    }
    void tab() {
        if (pair_) choose(worker_/4*4+(worker_+1)%4);
    }
    bool contains(planet::Point p) const noexcept {
        return shown_ && p.x>=box_.x && p.y>=box_.y &&
               p.x<box_.x+box_.width && p.y<box_.y+box_.height;
    }
    bool click(planet::Point p) {
        if (!contains(p)) return false;
        const auto x=static_cast<int>((p.x-box_.x)*width/box_.width);
        const auto y=static_cast<int>((p.y-box_.y)*height/box_.height);
        if (x>=377 && y<46) {hide();return false;}
        if (!pair_) return false;
        if (y>=rows-5 && y<rows-5+132)
            choose(worker_/4*4+static_cast<U32>((y+5-rows)/33));
        if (x>=17 && x<417 && (x-17)%100<94 && y>=controls && y<controls+33) {
            switch ((x-17)/100) {
                case 0:step(false);break;
                case 1:step(true);break;
                case 2:choose(pair_->witness);break;
                case 3:return true;
            }
        }
        return false;
    }
    void render(d3d11::Renderer& gpu,planet::Viewport view) {
        using namespace std::chrono_literals;
        if (!shown_) return;
        if (task_.valid() && task_.wait_for(0s)==std::future_status::ready) {
            pair_=task_.get();
            if (worker_==UINT32_MAX) choose(pair_->witness);
            dirty_=true;
        }
        if (dirty_) {
            if (!bitmap_) bitmap_=std::make_unique<Board>();
            auto& b=*bitmap_;
            draw(b);
            b.finish();
            if (pair_ && painted_!=UINT32_MAX && painted_/4==worker_/4) {
                constexpr U32 top=rows-5,tall=controls-top;
                gpu.update_canvas({0,top,width,tall},{b.bits+width*top,width*tall});
            } else gpu.canvas(width,height,{b.bits,width*height});
            painted_=worker_;
            if (!pair_) painted_=UINT32_MAX;
            dirty_=false;
        }
        const auto scale=std::min({1.,std::max(1.,view.width-24.)/width,
                                      std::max(1.,view.height-24.)/height});
        box_={12,12,static_cast<float>(std::max(1.,std::round(width*scale))),
             static_cast<float>(std::max(1.,std::round(height*scale))),{0,0,width,height},0,1};
        gpu.overlay({&box_,1});
    }
};
} // namespace lab
