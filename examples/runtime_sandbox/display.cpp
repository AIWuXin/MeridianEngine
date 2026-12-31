#include "display.hpp"
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <string>

namespace river::ui {
namespace {
using art::Color;
using std::to_wstring;
using std::wstring;
constexpr Color ink=0x142b42,navy=0x193750,muted=0x53717b,blue=0x31536b,rule=0xdacdad,
                warm=0xfff1d0,cream=0xfff7df,dark=0x0e2238,gold=0xffc052,green=0x087064,
                red=0xb4402c,light=0x99c8ce;
COLORREF rgb(Color color) {return RGB((color>>16)&255,(color>>8)&255,color&255);}
std::wstring id_label(Id n) {
    return (n<10?L"#00":n<100?L"#0":L"#")+to_wstring(n);
}
wstring stage(const Person* p) {
    if (!p) return L"地块与供给";
    if (!p->journey) return p->done?L"交付完成":p->arrived?L"卸货完毕":L"待命";
    switch (p->journey->stage) {
        case meridian::Stage::queued:return L"排队中";
        case meridian::Stage::moving:return L"运输中";
        case meridian::Stage::blocked:return L"道路阻断";
        default:return L"等待放行";
    }
}
wstring route(Id road) {
    static constexpr std::array<const wchar_t*,9> labels{
        L"港区",L"西岸粮道",L"主桥",L"东岸街巷",L"北岸绕行",L"北侧石桥",L"河滨步道",L"磨坊路",L"灯塔路"};
    return road<labels.size()?labels.at(static_cast<std::size_t>(road)):L"新路 "+id_label(road);
}
wstring message(const Fact& f) {
    const auto tag=id_label(f.object);
    switch (f.reason) {
    case Reason::opened:return route(f.object)+L"重新开放";
    case Reason::closed:return route(f.object)+L"关闭，等待者重新选路";
    case Reason::added:return L"新建连接 "+tag;
    case Reason::removed:return L"拆除路段 "+tag;
    case Reason::capacity:return route(f.object)+L" 调整为 "+to_wstring(f.first)+L" 人/步";
    case Reason::occupied:return L"地块已被 "+id_label(f.first)+L" 占用";
    case Reason::in_use:return tag+L" 仍有任务或库存";
    case Reason::missing:return L"没有可用对象";
    case Reason::no_supply:return L"烘焙坊未连接粮仓";
    case Reason::connected:return L"恢复粮食供给";
    case Reason::disconnected:return L"停止粮食供给";
    case Reason::created:return tag+L" 加入运输队";
    case Reason::retired:return L"已移除 "+tag;
    case Reason::migrated:return tag+L" 已迁移";
    case Reason::shipped:return tag+L" 领取一袋小麦";
    case Reason::queued:return tag+L" 等待进入"+route(f.first);
    case Reason::blocked:return tag+L" 等待通路恢复";
    case Reason::admitted:return tag+L" 进入"+route(f.first);
    case Reason::arrived:return tag+L" 抵达烘焙坊";
    case Reason::received:return tag+L" 的小麦入库";
    case Reason::started:return tag+L" 开工，预计第 "+to_wstring(f.first)+L" 步完成";
    case Reason::completed:return tag+L" 完工，面包库存 "+to_wstring(f.first);
    case Reason::placed:return L"已建造仓棚 "+tag;
    default:return L"操作未执行";
    }
}
void check(HRESULT status) {require(SUCCEEDED(status),"Windows image encoder failed");}
}

Screen::Screen() {
    dc_=CreateCompatibleDC(nullptr);
    BITMAPINFO info{};
    info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth=screen_w;
    info.bmiHeader.biHeight=-screen_h;
    info.bmiHeader.biPlanes=1;
    info.bmiHeader.biBitCount=32;
    info.bmiHeader.biCompression=BI_RGB;
    void* bits=nullptr;
    bitmap_=CreateDIBSection(dc_,&info,DIB_RGB_COLORS,&bits,nullptr,0);
    require(dc_ && bitmap_ && bits,"could not create Win32 display surface");
    data_=static_cast<Color*>(bits);
    old_=SelectObject(dc_,bitmap_);
    SetBkMode(dc_,TRANSPARENT);
}
Screen::~Screen() {
    SelectObject(dc_,old_);
    DeleteObject(bitmap_);
    DeleteDC(dc_);
    for (const auto& entry:fonts_) DeleteObject(entry.second);
}
void Screen::fill(int x,int y,int w,int h,Color c) {
    RECT rect{x,y,x+w,y+h};
    SetDCBrushColor(dc_,rgb(c));
    FillRect(dc_,&rect,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}
void Screen::text(int x,int y,int w,int h,const wstring& label,int size,Color c,bool bold,bool center_text) {
    auto& font=fonts_[bold?size:-size];
    if (!font) font=CreateFontW(-size,0,0,0,bold?FW_BOLD:FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH,L"Microsoft YaHei UI");
    const auto last=SelectObject(dc_,font);
    SetTextColor(dc_,rgb(c));
    RECT rect{x,y,x+w,y+h};
    DrawTextW(dc_,label.c_str(),static_cast<int>(label.size()),&rect,
              DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX|DT_END_ELLIPSIS|(center_text?DT_CENTER:DT_LEFT));
    SelectObject(dc_,last);
}
void Screen::button(int x,int y,int w,int h,const wstring& title,Action action,bool on) {
    buttons_.push_back({action,{x,y,x+w,y+h}});
    fill(x,y+3,w,h,dark);
    fill(x,y,w,h,on?gold:blue);
    fill(x+1,y,w-2,2,on?0xffdf90:0x486e80);
    text(x+2,y,w-4,h,title,16,on?ink:cream,true,true);
}
Action Screen::hit(int x,int y) const {
    for (auto& b:buttons_) if (PtInRect(&b.box,{x,y})) return b.action;
    return Action::none;
}
POINT Screen::center(Action a) const {
    for (auto& b:buttons_) if (b.action==a) return {(b.box.left+b.box.right)/2,(b.box.top+b.box.bottom)/2};
    throw std::logic_error("button not presented");
}
void Screen::present(HDC target,int w,int h) {
    if (w==screen_w && h==screen_h) BitBlt(target,0,0,w,h,dc_,0,0,SRCCOPY);
    else {
        SetStretchBltMode(target,COLORONCOLOR);
        StretchBlt(target,0,0,w,h,dc_,0,0,screen_w,screen_h,SRCCOPY);
    }
}
void Screen::png(const std::filesystem::path& path) {
    using Microsoft::WRL::ComPtr;
    GdiFlush();
    ComPtr<IWICImagingFactory> factory;
    check(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)));
    ComPtr<IWICStream> stream;
    check(factory->CreateStream(&stream));
    check(stream->InitializeFromFilename(path.c_str(),GENERIC_WRITE));
    ComPtr<IWICBitmapEncoder> encoder;
    check(factory->CreateEncoder(GUID_ContainerFormatPng,nullptr,&encoder));
    check(encoder->Initialize(stream.Get(),WICBitmapEncoderNoCache));
    ComPtr<IWICBitmapFrameEncode> frame;
    check(encoder->CreateNewFrame(&frame,nullptr));
    check(frame->Initialize(nullptr));
    check(frame->SetSize(screen_w,screen_h));
    WICPixelFormatGUID format=GUID_WICPixelFormat32bppBGRA;
    check(frame->SetPixelFormat(&format));
    require(IsEqualGUID(format,GUID_WICPixelFormat32bppBGRA),"unexpected WIC pixel format");
    std::vector<Color> opaque(data_,data_+screen_w*screen_h);
    for (auto& pixel:opaque) pixel|=0xff000000u;
    check(frame->WritePixels(screen_h,screen_w*4,screen_h*screen_w*4,reinterpret_cast<BYTE*>(opaque.data())));
    check(frame->Commit());
    check(encoder->Commit());
}
void Screen::sidebar(const View& v,const HUD& hud) {
    constexpr int x=panel+22,w=screen_w-panel-44;
    fill(panel,0,320,screen_h,cream);
    fill(panel,0,320,81,ink);
    fill(panel,0,3,screen_h,navy);
    text(x,11,w,34,L" 双岸粮运",25,cream,true);
    text(x+3,44,w,23,L"R I V E R G A T E     /     0 3",13,light,true);
    fill(x+247,19,9,22,gold);fill(x+258,27,9,14,0xf58043);fill(x+236,34,9,7,light);
    const auto actor=v.person(hud.selected);
    const auto row=v.actors.row(v.actors.find({domain,hud.selected}));
    wstring kind=L"已离场";
    if (row) {
        const std::array<const wchar_t*,7> names{L"",L"粮仓",L"烘焙坊",L"风车磨坊",L"港口灯塔",L"信使",L"仓棚"};
        kind=names.at(row->kind);
    }
    text(x,98,w,21,L"当前选中",15,muted,true);
    text(x,123,188,37,kind+L" "+id_label(hud.selected),25,ink,true);
    fill(x+186,127,90,29,green);
    text(x+186,126,90,30,stage(actor),15,cream,true,true);
    wstring action;
    if (actor && actor->journey) {
        const auto& j=*actor->journey;
        const auto edge=j.link==meridian::no_link?0:v.roads.at(j.link).id;
        action=route(edge)+L"   ·   "+(j.stage==meridian::Stage::moving?L"第 "+to_wstring(j.due)+L" 步离开":
                                  L"已等 "+to_wstring(v.now-j.ready)+L" 步");
    } else if (row) {
        const auto count=v.actors.outgoing(row->entity).size()+v.actors.incoming(row->entity).size();
        action=wstring(row->group?L"东岸":L"西岸")+L"   ·   "+to_wstring(count)+L" 条关系";
    }
    text(x,163,w,26,action,16,muted);
    fill(x,203,w,1,rule);
    text(x,214,w,30,L"仓储与工序",18,ink,true);
    const auto info=[&](int i,const wchar_t* label,Id stock) {
        const int left=x+94*i;
        fill(left,255,87,71,warm);
        text(left,261,87,23,label,14,muted,false,true);
        text(left,282,87,38,to_wstring(stock),25,i==2?green:ink,true,true);
    };
    info(0,L"西岸小麦",v.west);info(1,L"东岸小麦",v.east);info(2,L"面包",v.bread);
    text(x,335,w,25,L"在途 "+to_wstring(v.in_flight)+L"     待烤 "+to_wstring(v.waiting)+L"     柴薪 "+to_wstring(v.wood),
         15,muted,true);
    text(x,368,w,26,v.active?L"烘焙中   "+id_label(v.active)+L"      "+to_wstring(v.progress)+L" / "+to_wstring(work_ticks):
         (v.bread && !v.in_flight?L"烘焙完成":L"烘焙坊等待到货"),16,ink,true);
    fill(x,400,w,8,rule);
    if (v.active) fill(x,400,static_cast<int>(w*v.progress/work_ticks),8,0xda632b);
    else if (v.bread && !v.in_flight) fill(x,400,w,8,green);
    fill(x,430,w,1,rule);
    const auto* main=v.road(bridge);
    const auto quota=main?main->link.passage.capacity:0;
    text(x,440,w,31,v.main_open?L"主桥开放":L"主桥封闭",19,v.main_open?green:red,true);
    text(x+120,441,156,30,L"每步 "+to_wstring(quota)+L" 人",16,muted,true);
    button(x,479,137,36,v.main_open?L"封桥  C":L"开桥  C",Action::change,!v.main_open);
    button(x+145,479,61,36,L"−",Action::minus);
    button(x+214,479,62,36,L"+",Action::plus);
    if (hud.edit) {
        button(x,537,133,35,L"新增信使",Action::spawn);
        button(x+142,537,134,35,L"移除选中",Action::retire);
        button(x,580,133,35,v.supplies?L"停止供给":L"恢复供给",Action::supply);
        button(x+142,580,134,35,L"发运一批",Action::send,true);
        button(x,623,133,35,L"添加近路",Action::add_road);
        button(x+142,623,134,35,L"拆除近路",Action::erase_road);
        button(x,666,133,35,L"放置仓棚",Action::place,hud.placing);
        button(x+142,666,134,35,L"移除仓棚",Action::remove);
        button(x,709,133,35,L"存档  F5",Action::save);
        button(x+142,709,134,35,L"读档  F9",Action::load);
    } else {
        text(x,532,w,31,L"运输记录",18,ink,true);
        int y=567;
        for (auto i=hud.log.rbegin();i!=hud.log.rend() && y<744;++i,y+=30) {
            text(x,y,43,26,L"T"+to_wstring(i->at),14,muted,true);
            text(x+42,y,w-42,26,message(*i),15,i==hud.log.rbegin()?green:ink,i==hud.log.rbegin());
        }
        if (hud.log.empty()) {
            text(x,568,w,28,L"发货后可在这里查看通行与生产记录。",15,muted);
            text(x,598,w,28,L"点击信使或建筑可切换选中对象。",15,muted);
        }
    }
    button(x,772,w,44,hud.edit?L"返回运输记录     E":L"编辑世界     E",Action::workbench,hud.edit);
}
void Screen::render(const View& v,const HUD& hud,double fraction) {
    const auto frame=map.render(v,fraction,hud.selected);
    GdiFlush();
    for (int y=0;y<art::height;++y) {
        auto* line=data_+2*y*screen_w;
        for (int x=0;x<art::width;++x)
            line[x*2]=line[x*2+1]=frame[static_cast<std::size_t>(y)*art::width+x];
        std::copy_n(line,panel,line+screen_w);
    }
    buttons_.clear();
    fill(22,24,304,62,dark);fill(22,20,304,62,ink);fill(22,20,5,62,gold);
    text(40,26,164,31,L"第 "+to_wstring(v.now)+L" 步",22,cream,true);
    text(41,54,260,20,L"MERIDIAN    /    模拟边界",12,light,true);
    text(202,32,108,33,hud.paused?L"已暂停":L"运行中",19,hud.paused?gold:0x9bdfb0,true,true);
    fill(822,20,276,62,ink);
    button(831,29,123,41,L"A   主桥常通",Action::branch_a,!hud.closed);
    button(964,29,125,41,L"B   临时封桥",Action::branch_b,hud.closed);
    const auto loc=map.marker(v,hud.selected,fraction);
    const auto view=map.camera().zoom();
    if (view>2.4 && loc.x>0 && loc.y>0 && loc.x<art::width && loc.y<art::height &&
        v.surface.find(hud.selected) && map.camera().project(v.surface.find(hud.selected)->direction).facing>0) {
        const int x=std::clamp(loc.x*2+22,12,925),y=std::clamp(loc.y*2-29,94,674);
        fill(x,y,178,40,ink);fill(x,y,4,40,gold);
        text(x+6,y,170,40,L"双岸港   "+id_label(hud.selected),16,cream,true,true);
    }
    fill(22,701,225,33,ink);
    const auto metres=100./map.camera().pixels_per_metre();
    const auto distance=metres>1000?to_wstring(std::lround(metres*.001))+L" km":to_wstring(std::lround(metres))+L" m";
    fill(33,717,100,2,gold);fill(33,713,2,7,gold);fill(131,713,2,7,gold);
    text(136,701,101,33,distance,14,cream,true,true);
    if (!hud.notice.empty()) {
        fill(265,699,580,36,ink);text(275,699,560,36,hud.notice,16,gold,true,true);
    }
    fill(22,747,1076,70,dark);fill(22,743,1076,70,ink);
    button(34,755,145,44,hud.paused?L"播放   Space":L"暂停   Space",Action::play,true);
    button(188,755,123,44,L"单步   N",Action::single);
    button(320,755,115,44,L"速度   ×"+to_wstring(hud.speed),Action::speed);
    button(444,755,150,44,hud.follow?L"跟踪中   F":L"跟踪选中   F",Action::follow,hud.follow);
    button(603,755,152,44,hud.away?L"回到街道   G":L"飞向星球   G",Action::orbit,hud.away);
    button(764,755,123,44,L"重置   R",Action::reset);
    text(900,754,185,48,L"滚轮缩放  ·  拖动平移",15,light,false,true);
    sidebar(v,hud);
    GdiFlush();
}
} // namespace river::ui
