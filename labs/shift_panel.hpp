#pragma once
#include "settlement_frame.hpp"
#include "text_board.hpp"

namespace lab::daily {
// A read-only instrument. The host decides which panel owns the canvas.
class ShiftPanel {
    static constexpr int width=328,height=209;
    using Board=TextBoard<width,height>;
    std::unique_ptr<Board> bitmap_;
    static constexpr U32 navy=0x102336,inner=0x183348,rule=0x304960,bright=0xfff5d9,
        muted=0xa4bbce,mint=0x69e2c7,gold=0xffbf5a,coral=0xff9269;
    bool uploaded_=false,local_=false,basins_=false;
    Tick last_=UINT64_MAX;
    U32 place_=UINT32_MAX,selected_=UINT32_MAX;
    pixels::Instance box_{};
    static std::wstring n(U64 number) {
        auto text=std::to_wstring(number);
        for (auto i=static_cast<int>(text.size())-3;i>0;i-=3) text.insert(i,L",");
        return text;
    }
    static void draw(Board& b,const Observation& data,bool closeup,U32 chosen) {
        const auto& area=data.focus;
        b.fill(0,0,width,height,navy);
        b.fill(6,0,width-12,3,mint);
        b.fill(15,46,width-30,1,rule);
        const auto time=data.tick?data.tick-1:0;
        const auto day=time/Population::period+1;
        const auto tick=data.tick?time%Population::period+1:0;
        b.label(15,13,closeup?L"聚落  "+n(area.district):data.offsets?L"通勤 · 人口疏密":L"乡镇通勤",bright,19,true);
        b.label(width-15,17,L"第 "+n(day)+L" 日   "+n(tick)+L" 步",muted,14,false,TA_RIGHT);
        if (!closeup) {
            b.label(15,56,n(data.agents)+L" 名通勤者",bright,15,true);
            b.label(width-15,56,n(data.busy.size())+L" 处有行程",muted,14,false,TA_RIGHT);
            b.label(15,86,L"行进中  "+n(data.active.moving),mint,16,true);
            b.label(width-15,86,L"排队  "+n(data.active.queued),coral,16,true,TA_RIGHT);
            const U32 total=data.active.total();
            const auto split=total?static_cast<int>(U64{width-30}*data.active.moving/total):0;
            b.fill(15,115,width-30,6,total?coral:rule);
            if (split) b.fill(15,115,split,6,mint);
            b.label(15,136,L"累计抵达  "+n(data.totals.arrived),bright,14);
            b.label(width-15,136,L"改选  "+n(data.totals.changes),gold,14,false,TA_RIGHT);
        } else {
            const auto wave=area.ordinal(time);
            const auto start=area.begins(wave);
            const auto closed=time>=start+close_at && time<start+reopen_at;
            const auto active=data.trips.size();
            const auto wait=std::count_if(data.trips.begin(),data.trips.end(),
                [](auto& j){return j.stage==Stage::queued;});
            b.label(15,56,L"在路上  "+n(active)+L"   排队  "+n(wait),mint,15,true);
            b.label(width-15,56,closed?L"中街封闭":area.gated()?L"分时通行":L"中街畅通",
                closed?coral:gold,14,true,TA_RIGHT);
            const bool selected=chosen>=area.agents.begin && chosen<area.agents.end;
            if (selected) {
                const auto id=chosen-area.agents.begin;
                const auto m=Memory::from(data.people[id]);
                b.label(15,85,L"居民  "+n(chosen+1),bright,16,true);
                auto trip=data.find(id);
                auto mode=trip?(trip->stage==Stage::queued?L"排队":L"行进中"):
                    area.going_home(m.count)?L"已到岗":L"在家";
                b.label(width-15,86,mode,gold,15,true,TA_RIGHT);
                if (trip) {
                    const auto wait_now=trip->waited+(trip->stage==Stage::queued?time-trip->ready+1:0);
                    b.label(15,113,L"路口 "+n(trip->request.origin+1)+L" → "+
                        n(trip->request.destination+1)+L"    本次已等 "+n(wait_now)+L" 步",muted,14);
                } else {
                    b.label(15,113,L"距下次出发 "+n(area.departs(id,m.count)-time)+L" 步",muted,14);
                }
                b.label(15,139,L"完成 "+n(m.count)+L" 趟    上次等候 "+n(m.wait)+
                    L" 步    改选 "+n(m.changes)+L" 次",bright,14);
            } else {
                const auto next=time<start+rush?wave:wave+1;
                auto to=area.begins(next);
                const auto back=area.going_home(next);
                b.label(15,87,back?L"返程时段":L"上工时段",bright,17,true);
                b.label(width-15,89,n(area.count())+L" 名通勤者",bright,14,false,TA_RIGHT);
                b.label(15,116,time>=to?L"正在分批出发":L"距下一批出发 "+n(to-time)+L" 步",gold,14);
                b.label(15,141,L"点选行人可看等候和改选记录",muted,14);
            }
        }
        b.fill(0,171,width,height-171,inner);
        b.label(15,180,closeup?L"Tab  换人     N  下一处     4  星球":L"N  看街道     F  调速     H  地图标记",mint,14,true);
    }
public:
    void invalidate() noexcept { uploaded_=false; }
    bool contains(planet::Point p) const noexcept {
        return uploaded_ && p.x>=box_.x && p.y>=box_.y &&
            p.x<box_.x+box_.width && p.y<box_.y+box_.height;
    }
    void render(d3d11::Renderer& gpu,planet::Viewport view,const Observation& data,
                bool closeup,U32 selected) {
        const auto id=closeup?data.focus.district:UINT32_MAX;
        if (!uploaded_ || basins_!=!!data.offsets || last_!=data.tick || local_!=closeup || place_!=id || selected_!=selected) {
            if (!bitmap_) bitmap_=std::make_unique<Board>();
            auto& b=*bitmap_;
            draw(b,data,closeup,selected);
            b.finish();
            if (uploaded_) gpu.update_canvas({0,0,width,height},{b.bits,width*height});
            else gpu.canvas(width,height,{b.bits,width*height});
            uploaded_=true;
            last_=data.tick;
            place_=id;
            selected_=selected;
            local_=closeup;
            basins_=!!data.offsets;
        }
        const auto s=std::min({1.,std::max(1.,view.width*.47-8)/width,
            std::max(1.,view.height*.55-8)/height});
        box_={12,12,static_cast<float>(std::max(1.,std::round(width*s))),
             static_cast<float>(std::max(1.,std::round(height*s))),{0,0,width,height},0,1};
        gpu.overlay({&box_,1});
    }
};
} // namespace lab::daily
