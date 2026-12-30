#include "edit_check.hpp"
#include "inspector.hpp"
#include "shift_panel.hpp"
#include "street_panel.hpp"
#include "visit_panel.hpp"
#include <windowsx.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iomanip>
#include <optional>
#include <sstream>

namespace {
using namespace lab;

enum Action : unsigned {
    Harbor=100, City, Continent, Orbit, Bridge, CrossingView, Valley, Landmark, Cruise, Light, Pins,
    Stats, ResetTraffic, Speed, Pause, Track, Alternate, Deselect, VillageView, Rings, Quit,
    Plan, NextStyle, Undo, Redo, SavePlan, LoadPlan, WorldMode, Counts, Relations, SaveWorld, LoadWorld, Grouping,
    Survey, Lower, Raise, FrameRoute, Delivery, ResetRoute, BuildStreet, BuildWell, WalkMap, FollowConvoy, Adapt, Ferry, WorkMode, NextWorker, InspectWork,
    ShiftMode, BasinMode, NextResident, VisitTrial, MarkMode, StreetMode, NorthRush, ReturnRush, StreetStep,
    CapitalMode,CapitalWitness
};
HMENU make_menu() {
    auto bar = CreateMenu();
    auto add = [&](const wchar_t* title, Action action) {
        if (!AppendMenuW(bar,MF_STRING,action,title)) throw std::runtime_error("menu creation failed");
    };
    add(L"港口  1",Harbor); add(L"街区  2",City); add(L"大陆  3",Continent);
    add(L"星球  4",Orbit);
    auto district=CreatePopupMenu();
    AppendMenuW(district,MF_STRING,Valley,L"全城与城郊\t5");
    AppendMenuW(district,MF_STRING,Landmark,L"下一处地标\t6");
    AppendMenuW(district,MF_SEPARATOR,0,nullptr);
    AppendMenuW(district,MF_STRING,StreetMode,L"十万人通勤 · 进入或返回原模拟\t7");
    AppendMenuW(district,MF_STRING,CapitalMode,L"全球联动 · 四万人真实街道与工序\t0");
    AppendMenuW(district,MF_STRING,CapitalWitness,L"全球重放 · 跟随第 34233 号居民并暂停\tShift+0");
    AppendMenuW(district,MF_STRING,NorthRush,L"北桥早高峰 · 第 700 步\t8");
    AppendMenuW(district,MF_STRING,ReturnRush,L"主桥返程 · 第 3550 步\t9");
    AppendMenuW(district,MF_STRING,StreetStep,L"通勤 · 暂停并前进一步\t.");
    AppendMenuW(district,MF_STRING|MF_GRAYED,0,L"双击跟随 · Tab 换人 · C 对照 · P 继续");
    AppendMenuW(district,MF_STRING|MF_GRAYED,0,L"F6 / F8 单独存读 · Esc 返回原模拟");
    AppendMenuW(district,MF_SEPARATOR,0,nullptr);
    AppendMenuW(district,MF_STRING,CrossingView,L"双岸路网\tB");
    AppendMenuW(district,MF_STRING,Bridge,L"主桥桥头\tV");
    AppendMenuW(district,MF_SEPARATOR,0,nullptr);
    AppendMenuW(district,MF_STRING|MF_GRAYED,0,L"单击看占地 · 双击飞近建筑");
    AppendMenuW(bar,MF_POPUP,reinterpret_cast<UINT_PTR>(district),L"双岸  5");
    add(L"巡航  空格",Cruise); add(L"光照  L",Light); add(L"地标  M",Pins);
    add(L"追踪  T",Track); add(L"聚落  N",VillageView);
    auto edit = CreatePopupMenu();
    AppendMenuW(edit,MF_STRING,MarkMode,L"球面标绘 · 单独图层\tF11");
    AppendMenuW(edit,MF_STRING|MF_GRAYED,0,L"标绘 · 左画右擦 · Tab 换色 · [ ] 大小");
    AppendMenuW(edit,MF_SEPARATOR,0,nullptr);
    AppendMenuW(edit,MF_STRING,Plan,L"开始或结束规划\tE");
    AppendMenuW(edit,MF_STRING,NextStyle,L"轮换建筑、道路和农田\tTab");
    AppendMenuW(edit,MF_STRING,BuildStreet,L"道路 · 一格\tD");
    AppendMenuW(edit,MF_STRING,BuildWell,L"水井 · 四格\tQ");
    AppendMenuW(edit,MF_STRING,WalkMap,L"显示或隐藏到水井的步行路线\tF3");
    AppendMenuW(edit,MF_STRING,VisitTrial,L"取水对照 · 按现有布局试运行\tF7");
    AppendMenuW(edit,MF_STRING,Undo,L"撤销\tCtrl+Z");
    AppendMenuW(edit,MF_STRING,Redo,L"重做\tCtrl+Y");
    AppendMenuW(edit,MF_SEPARATOR,0,nullptr);
    AppendMenuW(edit,MF_STRING,SavePlan,L"保存规划或当前标绘\tF5");
    AppendMenuW(edit,MF_STRING,LoadPlan,L"读取规划或当前标绘\tF9");
    AppendMenuW(edit,MF_SEPARATOR,0,nullptr);
    AppendMenuW(edit,MF_STRING|MF_GRAYED,0,L"左键放置 · 按住 Shift 点击建筑再移至新址");
    AppendMenuW(edit,MF_STRING|MF_GRAYED,0,L"右键拆除或取消移动 · 拖动平移");
    AppendMenuW(bar,MF_POPUP,reinterpret_cast<UINT_PTR>(edit),L"规划  E");
    auto globe = CreatePopupMenu();
    AppendMenuW(globe,MF_STRING,WorldMode,L"三千万人 / 轻量单城\tW");
    AppendMenuW(globe,MF_STRING,CapitalMode,L"全球 · 双岸街道、乡镇和工序\t0");
    AppendMenuW(globe,MF_STRING,CapitalWitness,L"全球 · 重放第 310 步北桥队列\tShift+0");
    AppendMenuW(globe,MF_STRING,ShiftMode,L"全球 · 按当地时段通勤并重放\tZ");
    AppendMenuW(globe,MF_STRING,BasinMode,L"全球 · 人口疏密与通勤重放\tShift+Z");
    AppendMenuW(globe,MF_STRING,NextResident,L"乡镇 · 查看下一位通勤者\tTab");
    AppendMenuW(globe,MF_STRING,WorkMode,L"全球 · 开关四人协作工序并重放\tO");
    AppendMenuW(globe,MF_STRING,NextWorker,L"协作工序 · 跟随下一位组员\tTab");
    AppendMenuW(globe,MF_STRING,Counts,L"切换地区人口图层\tH");
    AppendMenuW(globe,MF_STRING,Relations,L"显示实际行迹 · 青色水路，金色陆路\tJ");
    AppendMenuW(globe,MF_STRING,FollowConvoy,L"跟随在途队伍或停止跟随\tU");
    AppendMenuW(globe,MF_STRING,SaveWorld,L"后台保存全球模拟（紧凑存档）\tF6");
    AppendMenuW(globe,MF_STRING,LoadWorld,L"后台读取全球模拟\tF8");
    AppendMenuW(globe,MF_SEPARATOR,0,nullptr);
    AppendMenuW(globe,MF_STRING|MF_GRAYED,0,L"点选统计标记 · 双击飞往代表地点");
    AppendMenuW(globe,MF_STRING|MF_GRAYED,0,L"双击方点跟随队伍 · 全球模式约需 3 GiB");
    AppendMenuW(bar,MF_POPUP,reinterpret_cast<UINT_PTR>(globe),L"全球  W");
    auto roads=CreatePopupMenu();
    AppendMenuW(roads,MF_STRING,Survey,L"陆路测绘 · 打开或关闭\tK");
    AppendMenuW(roads,MF_STRING,Delivery,L"试运 512 批货物 · 启动或暂停\tY");
    AppendMenuW(roads,MF_STRING,Lower,L"降低水位\t[");
    AppendMenuW(roads,MF_STRING,Raise,L"升高水位\t]");
    AppendMenuW(roads,MF_STRING,FrameRoute,L"镜头对准路线\tI");
    AppendMenuW(roads,MF_STRING,ResetRoute,L"返回改道样例\t右键");
    AppendMenuW(roads,MF_SEPARATOR,0,nullptr);
    AppendMenuW(roads,MF_STRING|MF_GRAYED,0,L"左键选终点 · Shift 加左键选起点");
    AppendMenuW(roads,MF_STRING|MF_GRAYED,0,L"实线为当前路线 · 橙色虚线为低水位旧路");
    AppendMenuW(roads,MF_STRING|MF_GRAYED,0,L"试运方点 · 青色为在途 · 橙色为仍在旧路上");
    AppendMenuW(roads,MF_STRING|MF_GRAYED,0,L"金条为待发库存 · 青条为签收库存");
    AppendMenuW(roads,MF_STRING|MF_GRAYED,0,L"与全球模拟共用地区编号 · 预演水位不改实况");
    AppendMenuW(bar,MF_POPUP,reinterpret_cast<UINT_PTR>(roads),L"陆路  K");
    auto options = CreatePopupMenu();
    AppendMenuW(options,MF_STRING,Rings,L"显示或隐藏星环\tG");
    AppendMenuW(options,MF_STRING,Alternate,L"对照重放 · 切换是否封桥\tC");
    AppendMenuW(options,MF_STRING,Adapt,L"单城 · 按上次耗时改选地点\tA");
    AppendMenuW(options,MF_STRING,Ferry,L"单城 · 连续渡运 / 定班 / 按班次选路\tS");
    AppendMenuW(options,MF_STRING,Deselect,L"取消选择与追踪\tX");
    AppendMenuW(options,MF_STRING,Grouping,L"密集人群合并 / 逐人绘制\tF2");
    AppendMenuW(options,MF_STRING,InspectWork,L"工序追溯 · 开桥与封桥的独立对照\tF4");
    AppendMenuW(options,MF_STRING,Stats,L"显示或隐藏统计\tF1");
    AppendMenuW(options,MF_STRING,ResetTraffic,L"重放交通或当前取水试验\tR");
    AppendMenuW(options,MF_STRING,Speed,L"切换 1× / 4× / 8×\tF");
    AppendMenuW(options,MF_STRING,Pause,L"暂停或继续交通或取水试验\tP");
    AppendMenuW(options,MF_STRING,Quit,L"退出\tEsc");
    AppendMenuW(bar,MF_POPUP,reinterpret_cast<UINT_PTR>(options),L"实验");
    return bar;
}
std::filesystem::path fixture() {
    std::wstring path(32768,L'\0');
    auto n = GetModuleFileNameW(nullptr,path.data(),static_cast<DWORD>(path.size()));
    if (!n || n == path.size()) throw std::runtime_error("executable path");
    path.resize(n);
    return std::filesystem::path(path).parent_path() / L"coast.atlas";
}

struct App {
    HWND window;
    d3d11::Renderer gpu;
    Scene scene;
    LiveTraffic live;
    ProofPanel inspector;
    std::optional<Flight> flight;
    Point mouse{},press{};
    bool following=false,moved=false,target_pending=false;
    bool dragging = false, stats = true, cruise = false;
    double target{}, elapsed{}, duration{}, time{}, report{};
    // Scene::home starts at 2x. Remember a named pixel scale even when
    // both 1x and 2x clamp to the same zoom in a very small viewport.
    double pixel_tile=64.;
    unsigned next_site=0,next_landmark=0;
    std::wstring notice;
    double notice_end{};
    U64 file_revision=0;
    bool was_flying{},fit_chart{};
    unsigned rendered = 0, cruise_leg = 0, last_speed = 1;
    App(HWND hwnd, Viewport size)
        : window(hwnd), gpu({size,Scene::slots,hwnd}),scene(gpu,size,fixture(),3) {
        // Prepare only the initial view before showing the window. Camera
        // movements and resizing use the normal asynchronous budget.
        static_cast<void>(scene.prime_terrain());
        target = scene.camera.zoom();
        mouse = scene.editor.cursor = scene.camera.center();
        scene.editor.site=cycle_site();
        next_site=0;
    }
    void interrupt() {
        following=false;
        orient_shifts=false;
        target_pending=false;
        cruise = false;
        if (flight) pixel_tile=0.;
        flight.reset();
        target = scene.camera.zoom();
    }
    void fly(Frame frame, double z, double seconds = 0.) {
        flight.emplace(scene.camera,frame,z);
        pixel_tile=0.;
        elapsed = 0;
        const double distance = 2*flight->apex()-scene.camera.zoom()-z;
        duration = seconds > 0 ? seconds : std::clamp(.55+distance*.245,1.2,11.);
    }
    void fly_grid(Frame frame,double width,double seconds=0.) {
        fly(frame,IsoGrid{}.zoom_for(scene.camera,width),seconds);
        if (width==32. || width==64.) pixel_tile=width;
    }
    void leg() {
        switch (cruise_leg++ % 5) {
            case 0: fly(scene.shore,17.7,11); break;
            case 1: fly(terrain::crossing_frame,17.7,3.5); break;
            case 2: fly(terrain::crossing_frame,3.5,9); break;
            case 3: fly(terrain::crossing_frame,1.05,3.5); break;
            default: fly_grid(scene.shore,64.,17); break;
        }
    }
    void approach(U32 id) {
        const auto* r=scene.city_site.plan.find(id);
        if (!r) return;
        interrupt();
        scene.selected=Scene::block_id+id;
        const auto k=city::type(*r);
        // Frame a little above the ground contact. Derive the target from
        // the actual footprint, even if the click landed high on a roof.
        const double lift=k==city::crown?18.:city::ground(k)?0.:8.;
        const auto offset=city::grid.offset(city::center(r->plot))+Point{0,lift};
        const auto v=scene.camera.viewport();
        const auto tile=std::min(64.,std::min(v.width,v.height)*.105);
        fly_grid(Frame(terrain::crossing_frame.surface(offset,scene.camera.radius()),
            terrain::crossing_frame.up()),tile);
    }
    bool quit_ok() const {
        return (!scene.editor.dirty && !scene.markings.dirty()) || MessageBoxW(window,
            L"还有未保存的规划或标绘。确定退出吗？选择“否”返回。普通规划按 F5，标绘请在 F11 模式下按 F5 保存。",
            L"Meridian · 退出",MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)==IDYES;
    }
    void notify(std::wstring_view label) {
        notice=label;
        notice_end=time+2.4;
        report=time-.31;
    }
    bool orient_shifts=false;
    daily::ShiftPanel shifts;
    visits::Panel service;
    bool opening_visits=false;
    void close_visits() {
        service.invalidate();
        scene.trial.reset();
        opening_visits=false;
        scene.editor.hide_guide=false;
    }
    void toggle_visits() {
        if (opening_visits || scene.trial) {close_visits();return;}
        if (!scene.editor.active) action(Plan);
        if (!flight && !scene.worksite()) open_site(scene.editor.site,true);
        opening_visits=true;
        scene.editor.moving=scene.selected=0;
        notify(L"取水对照 · 固定出发点和时刻 · P 暂停试验 · R 重跑");
    }
    void visit_click(Point p) {
        if (!scene.trial) return;
        switch (service.hit(p)) {
        case visits::Button::none:break;
        case visits::Button::close:close_visits();break;
        case visits::Button::pause:action(Pause);break;
        case visits::Button::restart:action(ResetTraffic);break;
        case visits::Button::well: {
            if (!scene.worksite()) {
                notify(L"请先回到当前聚落，再添加水井");
                break;
            }
            const auto choice=scene.add_well();
            if (!choice.edit) notify(L"未找到能改善通行的空地，保留现状");
            else notify(L"试算 "+std::to_wstring(choice.tested)+
                L" 处井位 · 已放置并重跑 · Ctrl+Z 撤销");
            break;
        }
        }
    }
    U32 upcoming=0;
    bool on_street(const daily::Observation& area) const {
        return area && scene.camera.zoom()<5.2 &&
            length(scene.camera.frame().center()-scene.map.center(area.focus.district))*
                scene.camera.radius()<1600.;
    }
    bool near_capital() const {
        const auto& cam=scene.camera;
        return cam.zoom()<5.3 && length(cam.frame().center()-terrain::crossing_frame.center())*
            cam.radius()<2600.;
    }
    void busy_village() {
        auto state=live.latest();
        if (!state || !state->local || !!state->local.offsets!=live.weighted()) {
            notify(L"正在建立各地通勤…");
            return;
        }
        const auto& data=state->local;
        const double seconds=2.25;
        U32 district=data.suggested;
        if (const auto speed=live.speed()) {
            // Pick a place whose usual shift is likely to begin during the
            // flight. This is a destination hint, never an input to the sim.
            const auto t=data.tick+static_cast<Tick>(std::round(seconds*10.*speed));
            const auto goal=static_cast<U32>((t+daily::half-19)%daily::half);
            const auto start=4+(upcoming++*317)%29'996;
            U32 best=UINT32_MAX;
            for (U32 i=0;i<29'996;++i) {
                const auto candidate=4+(start-4+i)%29'996;
                const auto phase=daily::Address::make(candidate,{},daily::solar_spread).phase;
                const auto delta=(phase+daily::half-goal)%daily::half;
                const auto distance=std::min(delta,daily::half-delta);
                auto score=distance;
                if (data.offsets) {
                    const auto& bands=*data.offsets;
                    const auto size=bands[candidate+1]-bands[candidate];
                    // Allow up to five ticks of phase error in exchange
                    // for a busier street in the uneven distribution.
                    score=distance*480+(2500-size);
                }
                if (score<best) {
                    best=score;
                    district=candidate;
                    if (!best) break;
                }
            }
        } else if (!data.busy.empty() && data.focus.district==district && on_street(data)) {
            auto it=std::upper_bound(data.busy.begin(),data.busy.end(),district,
                [](U32 id,const auto& entry){return id<entry.district;});
            district=(it==data.busy.end()?data.busy.front():*it).district;
        }
        if (district==UINT32_MAX) { notify(L"当前没有在途行人"); return; }
        interrupt();
        scene.editor.site=district-2;
        scene.selected=0;
        live.observe_place(district);
        fly(Frame(scene.map.center(district)),.57,seconds);
    }
    void next_resident() {
        auto state=live.latest();
        if (!state || !state->local || !on_street(state->local)) {
            busy_village();
            return;
        }
        const auto& area=state->local;
        const auto lo=Scene::resident_id+area.focus.agents.begin;
        const bool in=scene.selected>=lo && scene.selected<lo+area.focus.count();
        if (!area.trips.empty()) {
            auto it=in?std::upper_bound(area.trips.begin(),area.trips.end(),scene.selected-lo,
                [](U32 k,const Journey& a){return k<a.request.id;}):area.trips.begin();
            if (it==area.trips.end()) it=area.trips.begin();
            scene.selected=lo+static_cast<U32>(it->request.id);
        } else scene.selected=lo+(in?(scene.selected-lo+1)%area.focus.count():0);
        report=time-.31;
    }
    unsigned cycle_site() {
        const auto count=(live.population()?static_cast<unsigned>(scene.ports.size()):
            scene.primary_sites)-scene.remote_begin;
        return scene.remote_begin+(count/2+(next_site++%count)*73)%count;
    }
    void open_site(unsigned site,bool close) {
        close_visits();
        interrupt();
        scene.editor.site=site;
        scene.editor.moving=scene.selected=0;
        scene.editor.hover=false;
        if (site>=2 && live.settlements()) live.observe_place(site+2);
        const auto anchor=scene.ports[site].anchor;
        const double distance=length(scene.camera.frame().center()-anchor)*scene.camera.radius();
        if (!close || distance>110. || scene.camera.zoom()>2.8)
            fly(Frame(anchor),close?1.15:1.52);
    }
    void planning() {
        auto& e=scene.editor;
        if (e.active) {
            close_visits();
            e.active=false; e.moving=scene.selected=0;
            if (flight) interrupt();
            return;
        }
        const auto selected=scene.selected;
        auto site=e.site;
        if ((selected&Scene::kind)==Scene::village_id)
            site=(selected&Scene::number)/Village::slots;
        else if ((selected&Scene::kind)==Scene::district_id && selected>=Scene::district_id+2)
            site=(selected&Scene::number)-2;
        else if ((selected&Scene::kind)==Scene::pin_id && selected>=Scene::pin_id+2)
            site=selected-Scene::pin_id-2;
        else {
            // A manually reached settlement takes precedence over the last edit.
            for (unsigned i=0;i<scene.ports.size();++i)
                if (length(scene.camera.frame().center()-scene.ports[i].anchor)*
                    scene.camera.radius()<160.) {site=i;break;}
        }
        e.active=true;
        open_site(site,true);
    }
    void mark_file(bool load) {
        auto& b=scene.markings;
        const auto file=fixture().parent_path()/L"meridian-surface.bin";
        try {
            if (load) {
                if (b.dirty() && MessageBoxW(window,L"读取会替换未保存的标绘。确定继续吗？",
                        L"Meridian · 读取标绘",MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)!=IDYES) return;
                std::ifstream input(file,std::ios::binary);
                if (!input) {notify(L"没有找到标绘存档");return;}
                ArchiveReader reader(input,marks::limits);
                b.read(scene.stream,reader);
                notify(L"已恢复标绘");
            } else {
                if (std::filesystem::exists(file) && MessageBoxW(window,L"确定覆盖原来的球面标绘吗？",
                    L"Meridian · 保存标绘",MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)!=IDYES) return;
                WriteOptions options;
                options.packing=ArchivePacking::compact;
                save_atomic(file,marks::schema,[&](ArchiveWriter& w){marks::write(w,b.current());},options);
                b.saved();
                notify(L"已保存球面标绘");
            }
        } catch (const std::exception&) {
            notify(load?L"读取失败 · 保留当前标绘":L"标绘保存失败 · 请确认程序目录可写");
        }
    }
    void save_plan() {
        try {
            const auto file=fixture().parent_path()/L"meridian-sites.bin";
            save_atomic(file,VillageCache::schema,[&](ArchiveWriter& writer) {
                scene.cache.write(writer,scene.editor.site);
            });
            scene.editor.dirty=false;
            notify(L"已保存聚落规划");
        } catch (const std::exception&) {
            notify(L"保存失败 · 请确认程序目录可写");
        }
    }
    void load_plan() {
        if (scene.editor.dirty && MessageBoxW(window,
            L"读取会丢弃未保存的规划。确定继续吗？",L"Meridian · 读取",
            MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)!=IDYES) return;
        try {
            std::ifstream file(fixture().parent_path()/L"meridian-sites.bin",std::ios::binary);
            if (!file) { notify(L"没有找到规划存档"); return; }
            ArchiveReader reader(file,VillageCache::limits);
            auto site=scene.cache.read(reader,scene.art,scene.ports);
            scene.editor.dirty=false;
            scene.editor.active=true;
            open_site(site,true);
            notify(L"已读取聚落规划");
        } catch (const std::exception&) {
            notify(L"存档无效 · 保留当前规划");
        }
    }
    void world_file(bool load) {
        if (!live.population()) { notify(L"请先按 W 启动全球模拟"); return; }
        auto file=fixture().parent_path()/(live.expanded()?L"meridian-capital.bin":
            live.weighted()?L"meridian-basins.bin":
            live.settlements()?L"meridian-settlements.bin":
            live.workshops()?L"meridian-workshops.bin":L"meridian-world.bin");
        std::error_code ec;
        const bool exists=std::filesystem::exists(file,ec);
        if (ec) { notify(L"无法访问全球模拟存档"); return; }
        if (load && !exists) { notify(L"没有找到全球模拟存档"); return; }
        if (load) {
            MEMORYSTATUSEX m{}; m.dwLength=sizeof(m);
            if (GlobalMemoryStatusEx(&m) && m.ullAvailPhys<(3ULL<<30)) {
                notify(L"安全切换世界还需约 3 GiB 可用内存"); return;
            }
            if (MessageBoxW(window,L"读取成功后将替换当前模拟进度。手动规划的地块保持不变。继续吗？",
                    L"Meridian · 读取世界",MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)!=IDYES) return;
        } else {
            if (exists && MessageBoxW(window,L"确定覆盖上一次的全球模拟进度吗？规划地块另用 F5 保存。",
                    L"Meridian · 保存世界",MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)!=IDYES) return;
        }
        if (!live.checkpoint(file,load)) notify(L"全球模拟正在切换，请稍后再试");
    }
    void frame_route() {
        if (!scene.chart.report) {fit_chart=true;return;}
        interrupt();
        fly(scene.chart.report->frame,scene.chart.zoom(scene.camera));
        fit_chart=false;
    }
    void click(Point p,bool shift=false,bool erase=false) {
        if (scene.markings.active()) {
            if (flight || was_flying) {was_flying=false;return;}
            const auto v=scene.camera.pick(p);
            if (!v) {notify(L"请在星球表面标绘");return;}
            auto& b=scene.markings;
            try {
                const auto radius=marks::angle_for(scene.camera,b.size);
                if (!b.place(scene.stream,*v,radius,erase)) notify(L"选区内容未改变");
                else {notice.clear();report=time-.31;}
            } catch (const std::length_error&) {notify(L"标绘范围数量已达上限");}
            return;
        }
        if (scene.chart.enabled) {
            if (erase) {action(ResetRoute);return;}
            if (scene.chart.busy()) return;
            if (auto place=scene.camera.pick(p)) scene.chart.select(place,shift);
            return;
        }
        auto& e=scene.editor;
        e.cursor=p;
        if (!e.active) { if (!erase) select(p); return; }
        if (flight) return;
        if (erase && e.moving) {
            e.moving=scene.selected=0;
            notify(L"已取消移动"); return;
        }
        if (!scene.edit_at(p,shift,erase)) {
            notify(erase || shift?L"请选择可编辑的建筑":L"此处不能放置");
        } else notice.clear();
    }
    void escort() {
        if (following && (scene.selected&Scene::kind)==Scene::convoy_id) {
            interrupt(); scene.selected=0;
            return;
        }
        auto snapshot=live.latest();
        if (!snapshot || !snapshot->regions.geography) {
            notify(L"按 W 进入三千万人模拟，待名册载入后按 U");
            return;
        }
        const auto& data=snapshot->regions;
        const auto type=scene.selected&Scene::kind;
        const auto id=scene.selected&Scene::number;
        const auto* party=type==Scene::convoy_id?scene.map.find(data,id):nullptr;
        if (!party) {
            double best=-1.;
            for (const auto& f:data.journeys) {
                const auto at=scene.map.position(data,f,0.);
                double score=length(scene.map.center(f.to)-at);
                if (scene.camera.project(at).visible) score+=1.;
                if (type==Scene::district_id && (f.from==id || f.to==id)) score+=4.;
                if (score>best) { best=score; party=&f; }
            }
        }
        if (!party) {
            notify(L"当前没有跨区队伍在途，等下一批出发后再试");
            return;
        }
        interrupt();
        scene.map.enabled=scene.map.show_routes=true;
        scene.selected=Scene::convoy_id+static_cast<unsigned>(party->id);
        following=true;
        fly(Frame(scene.map.position(data,*party,0.)),14.55,2.25);
        notice.clear();
        report=time-.31;
    }
    void inspect_at(Point p) {
        if (!inspector.click(p)) return;
        if (live.service() || live.adaptive() || live.expanded()) {
            notify(live.expanded()?L"此面板是独立样例 · 双岸联动请用 Shift+0":
                L"对照采用固定目的地和连续渡运 · 请先退出 A 或 S 实验");
            return;
        }
        interrupt();
        scene.selected=Scene::trip_id+inspector.worker();
        action(Track);
    }
    bool mark_action(unsigned command) {
        auto& b=scene.markings;
        if (command==MarkMode) {
            interrupt();
            was_flying=false;
            inspector.hide();
            shifts.invalidate();
            close_visits();
            scene.editor.active=scene.chart.enabled=fit_chart=false;
            scene.selected=scene.editor.moving=0;
            b.toggle(scene.stream);
            notify(b.active()?L"球面标绘 · 左画右擦 · 拖动平移 · F5 保存":
                L"已隐藏标绘 · F11 重新显示");
            return true;
        }
        if (!b.active()) return false;
        switch (command) {
            case SavePlan: case LoadPlan: mark_file(command==LoadPlan);return true;
            case Undo: case Redo:
                if (!b.travel(scene.stream,command==Redo)) notify(L"没有更多标绘记录");
                else notify(command==Redo?L"已重做标绘":L"已撤销标绘");
                return true;
            case NextStyle:
                b.ink=b.ink%3+1;
                notice.clear();
                report=time-.31;
                return true;
            case Raise: case Lower:
                if (command==Raise && b.size+1<marks::sizes.size()) ++b.size;
                if (command==Lower && b.size) --b.size;
                notice.clear();
                report=time-.31;
                return true;
            case Plan: case BuildStreet: case BuildWell: case WalkMap: case VisitTrial:
            case Survey: case FrameRoute: case Delivery: case ResetRoute: case InspectWork:
            case Track: case FollowConvoy: case WorldMode: case WorkMode: case ShiftMode: case BasinMode:
            case CapitalMode: case CapitalWitness:
                b.toggle(scene.stream);
                break;
        }
        return false;
    }
    using StreetJob=city::StreetJob;
    city::StreetPanel street_panel;
    std::unique_ptr<city::StreetSession> street_session;
    bool street_mode{};
    U32 restore_speed{},street_rate=4,street_resume=4;
    U32 street_seek=UINT32_MAX,street_chosen=UINT32_MAX;
    U64 street_revision{};
    static std::filesystem::path street_file() {
        return fixture().parent_path()/L"meridian-streets.bin";
    }
    U32 street_selection() const noexcept {
        return (scene.selected&Scene::kind)==Scene::street_id?scene.selected&Scene::number:UINT32_MAX;
    }
    void street_close() {
        if (!street_mode) return;
        interrupt();
        street_mode=false;
        street_seek=street_chosen=UINT32_MAX;
        scene.selected=0;
        street_resume=street_session->speed();
        street_session->speed(0);
        street_session->watch(UINT32_MAX);
        street_panel.invalidate();
        shifts.invalidate();
        live.speed(restore_speed);
        notify(L"已回到原模拟 · 双岸进度保留至窗口关闭");
    }
    void street_open(bool paused) {
        if (street_mode) return;
        if (!street_session)
            street_session=std::make_unique<city::StreetSession>(scene.city_site.view,street_file(),0);
        interrupt();
        if (scene.markings.active()) scene.markings.toggle(scene.stream);
        inspector.hide();
        close_visits();
        shifts.invalidate();
        scene.editor.active=scene.chart.enabled=fit_chart=false;
        scene.selected=scene.editor.moving=0;
        restore_speed=live.speed();
        live.speed(0);
        street_mode=true;
        street_session->speed(paused?0:street_resume);
        fly(city::street_focus({0,-24}),city::grid.zoom_for(scene.camera,10.5));
        notify(L"十万人通勤 · 8 看北桥 · 9 看返程 · 7 返回原模拟");
    }
    void street_checkpoint(bool load) {
        std::error_code ec;
        const bool exists=std::filesystem::exists(street_file(),ec);
        if (ec) {notify(L"无法访问双岸通勤存档");return;}
        if (load && !exists) {notify(L"没有找到双岸通勤存档");return;}
        if (exists && MessageBoxW(window,load?
            L"读取后将替换当前双岸通勤进度。原全球模拟不受影响。继续吗？":
            L"覆盖上一次的双岸通勤进度吗？全球模拟另有存档。",
            L"Meridian · 双岸通勤",MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)!=IDYES) return;
        if (!street_session->request(load?StreetJob::load:StreetJob::save)) notify(L"双岸正在准备，请稍后重试");
    }
    void street_track(bool next) {
        if (!next && following) {interrupt();return;}
        auto sample=street_session->latest();
        if (!sample) {notify(L"街道正在准备，请稍候");return;}
        auto id=street_selection();
        if (next || id>=sample->residents()) {
            id=sample->next(id,!next);
            if (id==UINT32_MAX) id=street_selection()<sample->residents()?
                (street_selection()+1)%sample->residents():0;
        }
        interrupt();
        scene.selected=Scene::street_id+id;
        following=target_pending=true;
    }
    bool street_action(unsigned command) {
        if (command==StreetMode) {
            if (street_mode) street_close();
            else street_open(false);
            return true;
        }
        if (command==NorthRush || command==ReturnRush) {
            if (!street_mode) street_open(true);
            auto job=street_session->status().busy;
            if (job!=StreetJob::none && job!=StreetJob::prepare) {
                notify(L"双岸正在处理上一次操作");return true;
            }
            street_session->speed(0);
            interrupt();
            scene.selected=0;
            const bool morning=command==NorthRush;
            street_seek=morning?700:3550;
            fly_grid(city::street_focus({0,morning?-62.:2.}),morning?64.:32.);
            notify(L"到达后暂停 · P 继续 · C 重放对照 · 句点键前进一步");
            return true;
        }
        if (!street_mode) return false;
        auto& app=*street_session;
        switch (command) {
            case Pause: app.speed(app.speed()?0:street_rate);break;
            case Speed:
                street_rate=street_rate==1?4:street_rate==4?8:1;
                app.speed(street_rate);
                break;
            case Track: case NextResident: street_track(command==NextResident);break;
            case Deselect: interrupt();scene.selected=0;break;
            case SaveWorld:case LoadWorld:street_checkpoint(command==LoadWorld);break;
            case Alternate:case ResetTraffic:case StreetStep: {
                if (street_seek!=UINT32_MAX || app.status().busy!=StreetJob::none) {
                    notify(L"双岸正在处理上一次操作");break;
                }
                if (command==Alternate) {
                    app.speed(0);
                    if (!app.request(StreetJob::compare)) notify(L"当前无法切换通行方案");
                } else if (command==StreetStep) {
                    app.speed(0);
                    if (!app.request(StreetJob::step)) notify(L"当前无法单步推进");
                } else if (!app.request(StreetJob::seek,0)) notify(L"当前无法重新开始");
                break;
            }
            case Stats:
                stats=!stats;
                if (!stats) street_panel.invalidate();
                break;
            case WorldMode:case ShiftMode:case BasinMode:case WorkMode:case CapitalMode:case CapitalWitness:
            case Survey:case Plan:case MarkMode:case VisitTrial:case VillageView:case InspectWork:
                street_close();return false;
            case Harbor:case City:case Continent:case Orbit:case Bridge:case CrossingView:
            case Valley:case Landmark:case Cruise:case Light:case Pins:case Grouping:case Rings:case Quit:
                return false;
            default:notify(L"按 7 返回原模拟后可使用该操作");break;
        }
        return true;
    }
    city::StreetStatus street_poll() {
        auto& app=*street_session;
        if (auto id=street_selection();id!=street_chosen) {
            street_chosen=id;
            app.watch(id);
        }
        auto status=app.status();
        if (street_seek!=UINT32_MAX && status.busy==StreetJob::none &&
                app.request(StreetJob::seek,street_seek)) {
            street_seek=UINT32_MAX;
            status=app.status();
        }
        if (street_revision!=status.revision) {
            street_revision=status.revision;
            if (status.failed) notify(status.last==StreetJob::load?
                L"无法读取双岸存档 · 当前行程未改变":L"写入失败 · 原存档未改变");
            else if (status.last==StreetJob::save || status.last==StreetJob::load) {
                std::wstring label=status.last==StreetJob::save?L"双岸已保存":L"双岸已恢复";
                notify(label+L" · 第 "+std::to_wstring(status.boundary)+L" 步");
            } else if (status.last==StreetJob::compare) notify(L"已按另一种通行方案重放到同一步");
            if (status.last==StreetJob::load || status.last==StreetJob::compare ||
                    status.last==StreetJob::seek) target_pending=following;
        }
        return status;
    }
    void action(unsigned command) {
        if (street_action(command)) return;
        if (mark_action(command)) return;
        const bool shift_mode=command==ShiftMode || command==BasinMode || command==CapitalMode || command==CapitalWitness;
        if (command==Plan || command==LoadPlan || command==Survey || shift_mode) inspector.hide();
        if ((command==SaveWorld || command==LoadWorld || (command==ResetTraffic && !scene.trial) ||
                command==Alternate || command==WorldMode || shift_mode || command==WorkMode) && live.file_state().busy()) {
            notify(L"正在处理存档，请稍候"); return;
        }
        if (command==Plan || command==LoadPlan || command==VillageView || command==WorldMode || shift_mode || command==WorkMode ||
            command==Harbor || command==City || command==Bridge || command==CrossingView ||
            command==Valley || command==Landmark ||
            command==Track || command==Deselect || command==Cruise || command==Counts || command==FollowConvoy) {
            scene.chart.enabled=false;
            fit_chart=false;
        }
        if ((command>=Harbor && command<=Cruise) || command==Track || command==Deselect ||
                command==FollowConvoy || (command>=Survey && command<=ResetRoute)) {
            close_visits();
            scene.editor.active=false;
            scene.editor.moving=0;
        }
        if ((scene.selected&Scene::kind)==Scene::convoy_id &&
                (command==ResetTraffic || command==Alternate || command==Counts ||
                 command==Relations || command==WorldMode || shift_mode || command==WorkMode || command==LoadWorld)) {
            if (following) interrupt();
            scene.selected=0;
        }
        switch (command) {
            case InspectWork:
                if (inspector.visible()) inspector.hide();
                else {
                    close_visits();
                    scene.editor.active=scene.chart.enabled=fit_chart=false;
                    scene.editor.moving=0;
                    const auto known=(scene.selected&Scene::kind)==Scene::trip_id &&
                        !live.adaptive() && !live.service();
                    inspector.open(known?scene.selected&Scene::number:UINT32_MAX);
                }
                break;
            case FollowConvoy: escort();break;
            case Harbor: interrupt(); fly_grid(scene.shore,64.); break;
            case City: interrupt(); fly(scene.shore,2.35); break;
            case Continent: interrupt(); fly(scene.camera.frame(),12.4); break;
            case Orbit: interrupt(); fly(scene.camera.frame(),17.7); break;
            case Bridge: interrupt(); fly(terrain::crossing_frame,1.05); break;
            case CrossingView: interrupt(); fly(terrain::crossing_frame,3.5); break;
            case Valley: {
                interrupt();
                scene.selected=0;
                const auto v=scene.camera.viewport();
                const auto tile=std::min(v.width/780.,v.height/505.);
                fly(terrain::crossing_frame,city::grid.zoom_for(scene.camera,tile));
                break;
            }
            case Landmark: {
                const auto& l=scene.city_site.places;
                const std::array stops{l.landmarks[2],l.gates[l.gates.size()/2],l.towers.back(),
                    l.homes[l.homes.size()/2],l.landmarks[0],l.gates[1],l.landmarks[1],l.landmarks[3]};
                approach(stops[next_landmark++%stops.size()]);
                break;
            }
            case Cruise:
                if (cruise) interrupt();
                else { cruise = true; cruise_leg = 0; leg(); }
                break;
            case Survey:
                interrupt();
                scene.selected=0;
                if (scene.chart.enabled) {
                    scene.chart.enabled=false;
                    fit_chart=false;
                    notify(L"已关闭陆路测绘");
                } else {
                    scene.chart.open();
                    frame_route();
                }
                break;
            case Delivery:
                if (!scene.chart.enabled) action(Survey);
                if (!scene.chart.dispatch())
                    notify(scene.chart.busy()?L"准备测绘中 · 完成后按 Y 试运":L"请选两个不同地点");
                report=time-.31;
                break;
            case Lower: case Raise:
                if (!scene.chart.enabled) action(Survey);
                if (command==Lower && scene.chart.stage) --scene.chart.stage;
                if (command==Raise && scene.chart.stage<2) ++scene.chart.stage;
                report=time-.31;
                break;
            case FrameRoute:
                if (!scene.chart.enabled) action(Survey);
                else frame_route();
                break;
            case ResetRoute:
                if (!scene.chart.enabled) action(Survey);
                scene.chart.select(std::nullopt);
                if (scene.chart.busy()) fit_chart=true;
                else frame_route();
                break;
            case Light: scene.lighting=(scene.lighting+1)%3;break;
            case Pins: scene.marker=!scene.marker;break;
            case Stats: stats=!stats;break;
            case Grouping:
                scene.grouped=!scene.grouped;
                notify(scene.grouped?L"合并重叠人群 · 优先保留选中者":L"逐人绘制 · 高峰时会重叠");
                break;
            case Pause:
                if (scene.trial) {
                    if (scene.trial->running()) scene.trial->paused=!scene.trial->paused;
                } else live.speed(live.speed()==0 ? last_speed : 0);
                break;
            case Speed:
                last_speed = last_speed==1 ? 4 : last_speed==4 ? 8 : 1;
                live.speed(last_speed);
                break;
            case ResetTraffic:
                if (scene.trial) scene.trial->restart();
                else live.restart();
                break;
            case Deselect: interrupt(); scene.selected=0; live.watch(sample_trip);break;
            case Alternate:
                live.toggle_closure();
                if (live.expanded()) {
                    target_pending=following;
                    notify(L"双岸通行对照 · 回到首日同一时刻并暂停");
                }
                break;
            case Ferry: {
                if (!live.cycle_ferry()) {
                    notify(L"请先按 W 退出全球模拟，再按 S 试运行渡船");
                    break;
                }
                action(Deselect);
                const auto& base=terrain::crossing_frame;
                auto shore=base.surface(terrain::crossing_offset(31.5,40.),scene.camera.radius());
                fly(Frame(shore,base.up()),.12);
                const auto mode=live.service();
                if (!mode) notify(L"已恢复连续渡运 · 每步 30 个名额");
                else if (mode==1) notify(L"定班渡运 · 每 20 步开两班 · 沿用原选路 · S 比较按班次选路");
                else notify(L"按班次最早抵达选路 · T 跟随运单 · 实际排队会导致错班");
                break;
            }
            case Adapt:
                if (!live.toggle_adaptive()) {
                    notify(L"请先按 W 退出全球模拟，再按 A 启动单城实验");
                } else if (live.adaptive()) {
                    action(CrossingView);
                    notify(L"按上次耗时改选 · F 加速 · T 跟随 · 每三轮有一轮全程通行");
                } else notify(L"已恢复固定目的地");
                break;
            case Rings: scene.ring_enabled=!scene.ring_enabled;break;
            case SaveWorld: world_file(false);break;
            case LoadWorld: world_file(true);break;
            case CapitalWitness:
            case CapitalMode:
            case BasinMode:
            case ShiftMode:
            case WorkMode:
            case WorldMode: {
                const bool capital=command==CapitalMode || command==CapitalWitness;
                const bool basins=command==BasinMode || capital;
                const bool local=shift_mode && (capital || live.expanded() ||
                    !live.settlements() || live.weighted()!=basins);
                const bool work=local || (command==WorkMode && (!live.workshops() || live.settlements()));
                const bool enable=command!=WorldMode || !live.population();
                if (enable) {
                    MEMORYSTATUSEX m{}; m.dwLength=sizeof(m);
                    const auto reserve=live.population()?1ULL:(local?4ULL:3ULL);
                    if (GlobalMemoryStatusEx(&m) && m.ullAvailPhys<(reserve<<30)) {
                        notify(L"可用内存不足，保留当前模拟");
                        break;
                    }
                    scene.map.enabled=true;
                }
                if (command==CapitalWitness) {
                    if (!live.capital_example()) {notify(L"实验正在准备，请稍后重试");break;}
                    interrupt();
                    close_visits();
                    scene.editor.active=false;
                    scene.selected=Scene::street_id+capital_trip;
                    shifts.invalidate();
                    street_panel.invalidate();
                    following=target_pending=true;
                    notify(L"正在重放北桥队列 · C 切换通行方案 · P 继续");
                    break;
                }
                live.population(enable?30'000'000u:0u,work,local,local && basins,capital);
                action(Deselect);
                shifts.invalidate();
                street_panel.invalidate();
                if (capital) {
                    fly(city::street_focus({0,-62}),city::grid.zoom_for(scene.camera,21.),3.3);
                    notify(L"全球联动 · T 看四人协作 · N 看乡镇 · 0 回双岸 · 4 看世界");
                } else if (local) {
                    orient_shifts=true;
                    notify(basins?L"人口疏密实验 · N 看繁忙乡镇 · Z 切回均匀分布":
                        L"正在建立三千万人名册 · N 看乡镇 · Shift+Z 看人口疏密");
                } else if (work) {
                    action(Track);
                    notify(L"正在建立三千万人与 750 万条工序 · Tab 跟随组员 · X 看汇总");
                } else if (enable) { action(Orbit); notify(L"正在建立三千万人名册…"); }
                else notify(L"切回单城交通实验");
                break;
            }
            case Counts:
                scene.map.enabled=!scene.map.enabled;
                if (!live.population()) notify(L"按 W 进入全球模拟");
                break;
            case Relations:
                scene.map.show_routes=!scene.map.show_routes;
                if (!live.population()) notify(L"按 W 进入全球模拟");
                break;
            case BuildStreet: case BuildWell: case WalkMap:
                if (!scene.editor.active) action(Plan);
                if (command==WalkMap) scene.editor.routes=!scene.editor.routes;
                else {
                    scene.editor.moving=scene.selected=0;
                    scene.editor.style=command==BuildStreet?Village::street:Village::fountain;
                    scene.editor.routes=true;
                }
                notice.clear();
                report=time-.31;
                break;
            case VisitTrial: toggle_visits();break;
            case Plan: planning();break;
            case NextStyle:
                if (scene.editor.active) {
                    scene.editor.moving=scene.selected=0;
                    scene.editor.style=(scene.editor.style+1)%Village::catalogue;
                    notice.clear();
                }
                break;
            case Undo: case Redo:
                if (scene.editor.active && !flight) {
                    if (!scene.history(command==Redo)) notify(L"当前聚落没有更多记录");
                    else notify(command==Redo?L"已重做":L"已撤销");
                }
                break;
            case SavePlan: save_plan();break;
            case LoadPlan: load_plan();break;
            case VillageView:
                if (live.settlements() && !scene.editor.active) busy_village();
                else open_site(cycle_site(),scene.editor.active);
                break;
            case NextResident:
                if (!live.settlements()) notify(L"按 Z 开启乡镇通勤");
                else if (!scene.editor.active) next_resident();
                break;
            case NextWorker: {
                if (!live.workshops()) { notify(L"按 O 启动全球协作工序"); break; }
                interrupt();
                const auto marker=live.expanded()?Scene::street_id:Scene::trip_id;
                const auto id=(scene.selected&Scene::kind)==marker?
                    scene.selected&Scene::number:sample_trip;
                scene.selected=marker+id/4*4+(id+1)%4;
                action(Track);
                break;
            }
            case Track: {
                if (following) { interrupt(); break; }
                interrupt();
                if (live.expanded()) {
                    if (street_selection()>=Crossing::requests) {
                        auto snap=live.latest();
                        auto id=snap && snap->capital?snap->capital->next(UINT32_MAX,true):UINT32_MAX;
                        scene.selected=Scene::street_id+(id==UINT32_MAX?sample_trip:id);
                    }
                } else if ((scene.selected&Scene::kind)!=Scene::trip_id)
                    scene.selected=Scene::trip_id+(live.service()?ferry_trip:sample_trip);
                live.watch(scene.selected&Scene::number);
                following=true;
                target_pending=true;
                break;
            }
            case Quit: PostMessageW(window,WM_CLOSE,0,0);break;
        }
    }
    void key(unsigned keycode) {
        switch (keycode) {
            case '0': action(GetKeyState(VK_SHIFT)&0x8000?CapitalWitness:CapitalMode);break;
            case '1': case VK_HOME: action(Harbor);break;
            case '2': action(City); break;
            case '3': action(Continent); break;
            case '4': action(Orbit); break;
            case '5': action(Valley); break;
            case '6': action(Landmark); break;
            case '7': action(StreetMode);break;
            case '8': action(NorthRush);break;
            case '9': action(ReturnRush);break;
            case VK_OEM_PERIOD: if (street_mode) action(StreetStep);break;
            case 'B': action(CrossingView); break;
            case 'V': action(Bridge); break;
            case 'M': action(Pins); break;
            case 'L': action(Light); break;
            case 'P': action(Pause); break;
            case 'R': action(ResetTraffic); break;
            case 'F': action(Speed); break;
            case 'G': action(Rings);break;
            case 'W': action(WorldMode);break;
            case 'O': action(WorkMode);break;
            case 'H': action(Counts);break;
            case 'J': action(Relations);break;
            case 'U': action(FollowConvoy);break;
            case 'K': action(Survey);break;
            case 'I': action(FrameRoute);break;
            case VK_OEM_4: action(Lower);break;
            case VK_OEM_6: action(Raise);break;
            case 'N': action(VillageView);break;
            case 'E': action(Plan);break;
            case 'D': action(BuildStreet);break;
            case 'Q': action(BuildWell);break;
            case VK_F3: action(WalkMap);break;
            case 'Z': action(GetKeyState(VK_CONTROL)&0x8000?Undo:
                GetKeyState(VK_SHIFT)&0x8000?BasinMode:ShiftMode); break;
            case 'Y':
                if (GetKeyState(VK_CONTROL)&0x8000) action(Redo);
                else action(Delivery);
                break;
            case VK_F4: action(InspectWork);break;
            case VK_LEFT: case VK_RIGHT:
                if (inspector.visible()) inspector.step(keycode==VK_RIGHT);
                break;
            case VK_TAB:
                if (street_mode) {action(NextResident);break;}
                if (scene.markings.active()) action(NextStyle);
                else if (inspector.visible()) inspector.tab();
                else if (live.expanded() && !scene.editor.active &&
                        (near_capital() || street_selection()<Crossing::requests)) action(NextWorker);
                else if (live.settlements() && !scene.editor.active) action(NextResident);
                else action(scene.editor.active || !live.workshops()?NextStyle:NextWorker);
                break;
            case VK_F5: action(SavePlan);break;
            case VK_F6: action(SaveWorld);break;
            case VK_F7: action(VisitTrial);break;
            case VK_F8: action(LoadWorld);break;
            case VK_F9: action(LoadPlan);break;
            case VK_F11: action(MarkMode);break;
            case 'T': action(Track); break;
            case 'C': action(Alternate); break;
            case 'A': action(Adapt); break;
            case 'S': action(Ferry); break;
            case 'X': action(Deselect); break;
            case VK_F1: action(Stats); break;
            case VK_F2: action(Grouping); break;
            case VK_SPACE: action(Cruise); break;
            case VK_ESCAPE: action(street_mode?StreetMode:scene.markings.active()?MarkMode:inspector.visible()?InspectWork:scene.editor.active?Plan:scene.chart.enabled?Survey:Quit); break;
            case VK_ADD: case VK_OEM_PLUS: wheel(1,scene.camera.center()); break;
            case VK_SUBTRACT: case VK_OEM_MINUS: wheel(-1,scene.camera.center()); break;
        }
    }
    void select(Point p,bool travel=false) {
        if (scene.chart.enabled) { if (travel) action(FrameRoute);return; }
        if (p.x<0 || p.y<0) return;
        const auto id=scene.pick(static_cast<unsigned>(p.x),static_cast<unsigned>(p.y));
        if (following && scene.selected!=id) interrupt();
        scene.selected=id;
        if ((id&Scene::kind)==Scene::street_id) {
            if (!street_mode && live.expanded() && (id&Scene::number)<Crossing::requests)
                live.watch(id&Scene::number);
            if (travel && (street_mode || live.expanded()) && !following) action(Track);
        } else if ((id&Scene::kind)==Scene::convoy_id) {
            if (travel && !following) action(FollowConvoy);
        } else if ((id&Scene::kind)==Scene::trip_id) {
            live.watch(id&Scene::number);
            if (inspector.visible() && !live.adaptive() && !live.service()) inspector.choose(id&Scene::number);
            if (travel) action(Track);
        } else if (travel && (id&Scene::kind)==Scene::block_id) {
            approach(id&Scene::number);
        } else if (travel && (id&Scene::kind)==Scene::district_id) {
            const auto region=id&Scene::number;
            if (region==0) action(live.expanded()?CapitalMode:CrossingView);
            else if (region==1) action(Harbor);
            else {
                interrupt();
                scene.editor.site=region-2;
                if (region>=4 && live.settlements()) live.observe_place(region);
                fly(Frame(scene.map.center(region)),live.settlements()?.57:1.52);
            }
        } else if (travel && (id&Scene::kind)==Scene::pin_id) {
            if (id==Scene::pin_id) action(Harbor);
            else if (id==Scene::pin_id+1) action(CrossingView);
            else if (const auto* a=scene.buildings.find(id)) {
                interrupt();
                fly(Frame(a->direction),1.52);
            }
        } else if (travel) {
            if (auto dir=scene.camera.pick(p)) {
                interrupt();
                fly(Frame(*dir,scene.camera.frame().up()),std::max(-.5,scene.camera.zoom()-2.));
            }
        }
    }
    void wheel(double steps, Point cursor) {
        if (flight) interrupt();
        pixel_tile=0.;
        mouse = scene.editor.cursor = cursor;
        auto& lens = scene.camera.lens();
        target=std::clamp(target-.52*steps,lens.min_zoom,lens.max_zoom);
    }
    void resize(Viewport v) {
        if (!v.width || !v.height) return;
        auto& cam=scene.camera;
        const auto old=cam.viewport();
        if (old.width == v.width && old.height == v.height) return;
        // A named pixel view should keep its texel scale, even if the
        // window moves to another monitor before the flight lands.
        auto landing=cam;
        if (flight) flight->sample(landing,1.);
        const IsoGrid grid{};
        const double tile=pixel_tile;
        gpu.resize(v);
        if (tile && !flight) {
            // Restore a clamped view as soon as enough pixels are available.
            const bool was_clipped=grid.zoom_for(cam,tile)<cam.lens().min_zoom;
            if (!cam.resize_keep_scale(v) || was_clipped) cam.set_zoom(grid.zoom_for(cam,tile));
            target=cam.zoom();
        } else {
            cam.resize(v);
            if (tile) fly_grid(landing.frame(),tile,std::max(.05,duration-elapsed));
        }
        mouse = scene.editor.cursor = cam.center();
    }
    void paint(double dt, bool smoke) {
        auto& cam = scene.camera;
        time += dt;
        try {
            if (scene.chart.poll() && scene.chart.enabled) {
                if (fit_chart) frame_route();
                report=time-.31;
            }
            scene.chart.update(dt);
        } catch (const std::exception& e) {
            if (smoke) throw;
            std::cerr<<"survey: "<<e.what()<<'\n';
            scene.chart.enabled=fit_chart=false;
            notify(L"无法准备陆路测绘，模拟继续运行");
        }
        if (flight) {
            elapsed += dt;
            flight->sample(cam,elapsed/duration);
            if (elapsed >= duration) {
                flight.reset();
                target=cam.zoom();
                if (cruise) leg();
            }
        } else {
            const double delta=target-cam.zoom();
            if (std::abs(delta)>.000001)
                cam.zoom_at(cam.zoom()+delta*(1.-std::exp(-12.*dt)),mouse);
            else if (delta != 0) cam.zoom_at(target,mouse);
        }
        auto snapshot=live.latest();
        city::StreetStatus street_status;
        if (street_mode) {
            try {street_status=street_poll();}
            catch (const std::exception& ex) {
                if (smoke) throw;
                std::cerr<<"street experiment: "<<ex.what()<<'\n';
                street_close();
                street_session.reset();
                street_revision=0;
                notify(L"双岸通勤已中止 · 原模拟继续运行");
            }
        }
        auto sample=street_mode?street_session->latest():Publication<city::StreetFrame>::Read{};
        const auto rebuilding=snapshot && !street_mode?live.replay(snapshot->generation):LiveTraffic::Replay{};
        const auto state = !street_mode && snapshot && !rebuilding.goal ? &*snapshot : nullptr;
        const auto* passengers=sample?&*sample:state && state->capital?&*state->capital:nullptr;
        if (orient_shifts && state && state->local && live.settlements() &&
                !!state->local.offsets==live.weighted()) {
            orient_shifts=false;
            fly(Frame(scene.map.center(state->local.focus.district)),17.7,3.2);
        }
        const double progress = sample?sample->interpolation(Clock::now()):
            state?state->interpolation(Clock::now()):0.;
        if (following && !flight && passengers && street_selection()<passengers->residents()) {
            auto focus=city::street_focus(passengers->where(street_selection(),progress),4.);
            if (target_pending) {
                target_pending=false;
                fly_grid(focus,64.);
            } else {
                auto pt=cam.frame().center();
                auto offset=focus.center()-pt;
                auto blend=length(offset)*cam.radius()<2.?1.:1.-std::exp(-22.*dt);
                cam.focus(Frame(unit(pt+offset*blend),terrain::crossing_frame.up()));
            }
        }
        if (following && !flight && state && scene.selected==Scene::trip_id+state->track.id &&
                state->regions.population==live.population() && static_cast<bool>(state->team)==live.workshops()) {
            const auto anchor=scene.tracked(*state,progress);
            if (target_pending) {
                target_pending=false;
                fly(Frame(anchor,terrain::crossing_frame.up()),.55);
            } else {
                // Ease the residual distance after a flight to a moving
                // subject. Tiny changes track exactly at ordinary speed.
                const auto origin=cam.frame().center();
                const auto blend=length(anchor-origin)*cam.radius()<2.?1.:1.-std::exp(-20.*dt);
                cam.focus(Frame(unit(origin*(1.-blend)+anchor*blend),terrain::crossing_frame.up()));
            }
        }
        if (state && (scene.selected&Scene::kind)==Scene::convoy_id) {
            const auto id=scene.selected&Scene::number;
            const auto& data=state->regions;
            const auto* party=scene.map.find(data,id);
            if (!data.geography || !party) {
                scene.selected=0;
                if (following) {
                    interrupt();
                    notify(L"该队伍已结束行程 · U 跟随另一队");
                }
            } else if (following && !flight) {
                const auto at=scene.map.position(data,*party,progress);
                // Follow a moving target without a snap at the end of the flight.
                auto a=cam.frame().center();
                const double blend=1.-std::exp(-16.*dt);
                auto center=unit(a*(1.-blend)+at*blend);
                cam.focus(Frame(center,cam.frame().up()));
            }
        }
        // The nearer sample covers the broader footprint at intermediate
        // magnification. The farther one requests descendants in advance.
        std::array<Camera,2> future{cam,cam};
        std::span<const Camera> anticipated;
        if (flight) {
            flight->sample(future[0],(elapsed+.2)/duration);
            flight->sample(future[1],(elapsed+.4)/duration);
            anticipated=future;
        } else if (!following && std::abs(target-cam.zoom())>.001) {
            const auto delta=target-cam.zoom();
            future[0].zoom_at(cam.zoom()+delta*(1.-std::exp(-12.*.08)),mouse);
            future[1].zoom_at(target,mouse);
            anticipated=future;
        }
        scene.editor.flying=flight.has_value();
        if (scene.trial) scene.trial->advance(dt);
        scene.editor.hide_guide=service.contains(scene.editor.cursor);
        const auto limit=streaming::allowance(cam.viewport());
        scene.render(time,limit.issue,limit.upload,state,progress,anticipated,sample?&*sample:nullptr);
        if (opening_visits && !flight && scene.editor.active) {
            if (scene.start_visits()) opening_visits=false;
            else {
                close_visits();
                notify(L"请靠近聚落再按 F7 开启试验");
            }
        }
        if (state && state->local && !flight && cam.zoom()<5.2 && !scene.editor.active) {
            double nearest=1600.;
            U32 focus=UINT32_MAX;
            for (const auto& pin:scene.visible) {
                if ((pin.id&Scene::kind)!=Scene::pin_id) continue;
                const auto id=static_cast<U32>(pin.id&Scene::number);
                if (id<4 || id>=scene.map.size()) continue;
                const auto d=length(scene.map.center(id)-cam.frame().center())*cam.radius();
                if (d<nearest) { nearest=d; focus=id; }
            }
            if (focus!=UINT32_MAX && focus!=state->local.focus.district)
                live.observe_place(focus);
        }
        const bool capital_panel=state && state->capital && stats && near_capital() && !scene.trial &&
            !scene.chart.enabled && !scene.editor.active && !scene.markings.active() && !inspector.visible();
        if (!street_mode && !capital_panel) street_panel.invalidate();
        if (street_mode) {
            if (stats) street_panel.render(gpu,cam.viewport(),passengers,street_selection(),
                street_session->speed(),street_status);
        } else if (capital_panel) {
            shifts.invalidate();
            street_panel.render(gpu,cam.viewport(),passengers,street_selection(),live.speed());
        } else if (scene.trial) {
            shifts.invalidate();
            service.render(gpu,cam.viewport(),*scene.trial);
        } else if (inspector.visible()) {
            shifts.invalidate();
            try { inspector.render(gpu,cam.viewport()); }
            catch (const std::exception&) {
                if (smoke) throw;
                inspector.hide();
                notify(L"追溯面板未能加载 · 当前模拟继续运行");
            }
        } else if (stats && state && state->local && !scene.chart.enabled && !scene.editor.active && !scene.markings.active()) {
            const auto chosen=(scene.selected&Scene::kind)==Scene::resident_id?
                scene.selected&Scene::number:UINT32_MAX;
            shifts.render(gpu,cam.viewport(),state->local,on_street(state->local),chosen);
        } else shifts.invalidate();
        gpu.present(!smoke);
        ++rendered;
        const auto io=live.file_state();
        if (io.revision!=file_revision) {
            file_revision=io.revision;
            if (io.stage==FileStage::saved || io.stage==FileStage::loaded) {
                auto label=std::wstring(io.stage==FileStage::saved?L"世界已保存 · 第 ":L"世界已恢复 · 第 ");
                label+=std::to_wstring(io.tick)+L" 步";
                if (io.written) label+=L" · "+std::to_wstring(io.written>>20)+L" MiB";
                notify(label.c_str());
            } else if (io.stage==FileStage::save_error) notify(L"世界存档写入失败 · 原存档未更改");
            else if (io.stage==FileStage::load_error) notify(L"无法读取世界 · 已保留当前模拟");
        }
        if (time-report > .3) {
            const auto tiles=scene.stream.stats();
            auto draw=gpu.stats();
            std::wostringstream text;
            text<<L"Meridian 0.2    ";
            if (state && state->local && !scene.editor.active && !scene.chart.enabled &&
                    (scene.selected&Scene::kind)!=Scene::trip_id &&
                    (!state->capital || (scene.selected&Scene::kind)!=Scene::street_id)) {
                text<<(state->capital?L"全球联动":state->local.offsets?L"人口疏密":L"地方时通勤")
                    <<L"   乡镇 "<<state->local.agents<<L" 人    城市 160000 人    ";
            } else if (state && state->team && !scene.editor.active && !scene.chart.enabled) {
                const auto& w=state->team;
                if (scene.selected==(state->capital?Scene::street_id:Scene::trip_id)+state->track.id) {
                    text<<L"协作 #"<<w.id+1<<L"   到岗 "<<w.arrived<<L"/4   进度 "<<w.value<<L"/"<<w.target;
                    if (w.finish) text<<(w.finish>w.due?L"   迟交于 ":L"   完工于 ")<<w.finish;
                    else if (w.forecast) text<<L"   当前速度预计 "<<w.forecast;
                    text<<L"   期限 "<<w.due<<L"   第 "<<w.time<<L" 步";
                } else {
                    text<<L"全球工序   累计协作完工 "<<w.done<<L"   其中迟交 "<<w.late
                        <<L"   独立完工 "<<w.cycles;
                }
                text<<L"    ";
            }
            if (state && state->ferry.mode && !scene.editor.active && !scene.chart.enabled) {
                const auto& dock=state->ferry;
                text<<(dock.mode==1?L"定班渡运":L"按班次选路");
                if ((scene.selected&Scene::kind)!=Scene::trip_id) {
                    text<<L"   候船 "<<dock.waiting<<L"   船上 "<<dock.aboard;
                    if (dock.next) text<<L"   下一班 "<<*dock.next<<L" 步";
                }
                text<<L"    ";
            }
            if (state && state->choice.round && !scene.editor.active && !scene.chart.enabled) {
                const auto& info=state->choice;
                text<<L"通勤第 "<<info.round<<L" 轮   首选 "<<info.first_choices;
                if (info.round>1)
                    text<<L"   改选 "<<info.changed<<L"   上轮逾期 "<<info.previous_late;
                text<<L"    ";
            }
            const auto id=scene.selected&Scene::number;
            if (rebuilding.goal) {
                if (rebuilding.step) text<<L"正在重放  "<<rebuilding.step<<L" / "<<rebuilding.goal<<L" 步    ";
                else text<<L"正在建立模拟…    ";
            }
            else if (io.stage==FileStage::loading) text<<L"后台校验世界…    ";
            else if (io.stage==FileStage::saving)
                text<<L"后台写入世界 · "<<(io.written>>20)<<L" MiB    ";
            else if (!notice.empty() && time<notice_end) text<<notice<<L"    ";
            if (scene.chart.enabled) {
                auto& chart=scene.chart;
                text<<L"陆路预演   ";
                if (!chart.report) text<<L"正在为三万个地区测绘三档水位…";
                else {
                    const auto& r=*chart.report;
                    const auto& trace=r.paths[chart.stage];
                    text<<L"水位 "<<survey::levels[chart.stage]/10<<L" m   #"<<r.selected.a
                        <<L" → #"<<r.selected.b<<L"   ";
                    if (chart.busy()) text<<L"计算中…";
                    else if (!trace.found()) text<<L"陆路不通";
                    else text<<trace.cost<<L" 步 · "<<trace.stops.size()<<L" 站";
                    if (chart.delivery) {
                        const auto& trial=*chart.delivery;
                        const auto& test=trial.sim;
                        text<<L"    待发 "<<test.total()-test.dispatched
                            <<L"  在途 "<<test.dispatched-test.delivered
                            <<L"  签收 "<<test.delivered;
                        if (trial.retired) text<<L"  旧路 "<<trial.retired;
                        auto blocked=test.traffic().counts().blocked;
                        if (blocked) text<<L"  受阻 "<<blocked;
                        text<<(test.complete()?L"   Y 重试":trial.paused?L"   Y 继续":L"   Y 暂停")
                            <<L" · [ ] 调水位 · K 退出";
                    } else text<<L"    Y 试运 · [ ] 调水位 · 左键终点 · Shift 起点 · I 对准 · K 退出";
                }
            } else if (scene.editor.active) {
                const auto& e=scene.editor;
                text<<L"规划 #"<<e.site<<(e.dirty?L" *   ":L"    ");
                if (e.moving) text<<L"移动地块 #"<<e.moving;
                else if (e.style<8) text<<L"住宅 "<<e.style+1<<L" · 2×2";
                else if (e.style==Village::street) text<<L"道路 · 1×1";
                else if (e.style==Village::fountain) text<<L"水井 · 2×2";
                else text<<L"农田 "<<e.style-7<<L" · 4×4";
                if (flight) text<<L"    前往聚落";
                else if (!e.hover) text<<L"    请靠近聚落与地面";
                else if (e.result.error==PlacementError::occupied)
                    text<<L"    已占用 #"<<e.result.occupant;
                else if (!e.result.accepted()) text<<L"    不可用地";
                else text<<L"    可以放置";
                if (e.routes && !flight) {
                    if (e.effort==UINT64_MAX) text<<L"    此处未连通水井";
                    else text<<L"    到井 "<<e.steps.size()-1<<L" 格 · 成本 "<<e.effort;
                    text<<L"    D 道路 · Q 水井 · F3 隐藏路线";
                } else text<<L"    Tab 换样式 · 左键放置 · Shift 选取移动 · 右键拆除或取消";
                if (scene.trial) text<<L"    P 暂停试验 · R 重跑 · F7 关闭";
                else text<<L"    F7 取水对照";
            } else switch (scene.selected&Scene::kind) {
                case Scene::trip_id:
                    text<<(following?L"追踪运单 ":L"运单 ")<<L"#"<<id+1;
                    if (scene.selected_group>1) text<<L"   同位置 "<<scene.selected_group<<L" 人";
                    if (state && state->track.id==id) {
                        const auto& f=state->track;
                        if (f.queue) {
                            const auto& line=*f.queue;
                            text<<(line.link==4?L"   候船":L"   排队")<<L" · 前方 "<<line.ahead<<L" 队";
                            if (line.entry) text<<(line.link==4?L" · 预计登船 ":L" · 预计放行 ")<<*line.entry;
                        }
                        if (state->choice.round) {
                            const auto& job=state->choice;
                            if (job.previous!=unmatched)
                                text<<L"   上次 "<<job.previous+1<<L" 号点用时 "<<job.duration<<L" 步";
                            text<<L"   本轮 "<<job.current+1<<L" 号点 · 第 "<<job.preference<<L" 志愿";
                        }
                        if (state->team) text<<L"   组员 "<<(id%4)+1<<L"/4";
                        else text<<L"   出发 "<<f.start<<L"   期限 "<<f.start+Shipments::allowance;
                        if (f.crossed!=no_link) text<<(f.crossed==0?L"   主桥":f.crossed==2?L"   北桥":L"   渡口");
                        if (f.finish!=UINT64_MAX) {
                            text<<L"   抵达 "<<f.finish;
                            if (!state->team) text<<(f.finish>f.start+Shipments::allowance?L"  逾期":L"  准时");
                        }
                        else if (state->tick<f.start) text<<L"   未出发";
                        else text<<L"   在途 · 已等待 "<<f.wait<<L" 步";
                    }
                    break;
                case Scene::convoy_id: {
                    text<<(following?L"跟随队伍 #":L"队伍 #")<<id;
                    if (state) if (const auto* f=scene.map.find(state->regions,id)) {
                        text<<L"  "<<f->passengers<<L" 人  地区 "<<f->from<<L" → "<<f->to
                            <<L" · 已进入 "<<f->history.size()<<L" 段"
                            <<(f->stage==Stage::moving?L" · 行进中":L" · 等候中");
                    }
                    break;
                }
                case Scene::street_id:
                    text<<(following?L"跟随双岸居民 #":L"双岸居民 #")<<id+1;
                    if (scene.selected_group>1) text<<L"   同组 "<<scene.selected_group<<L" 人";
                    break;
                case Scene::resident_id: text<<L"居民 #"<<id+1;break;
                case Scene::district_id: {
                    text<<L"地区 #"<<id;
                    if (id<scene.map.size()) {
                        text<<L"    居民 "<<scene.map.residents(id);
                        if (scene.local_members) {
                            text<<L"   片区通勤 "<<scene.local_members<<L"   其中排队 "<<scene.local_queued;
                        }
                        auto area=scene.map.group(id);
                        if (!scene.local_members && scene.map.visible && area.sources>1)
                            text<<L"    同格 "<<area.sources<<L" 地区 / "<<area.units<<L" 人";
                        if (scene.map.visible) text<<L"    双击飞往";
                    }
                    break;
                }
                case Scene::harbor_id:
                    text<<(id==21?L"邮局":id==22?L"灯塔":id==23?L"街铺":id==26?L"邮船":
                          id>=31?L"投递员":L"海港"); break;
                case Scene::village_id: text<<L"聚落 #"<<id/4096<<L" · 地块 #"<<id%4096; break;
                case Scene::block_id: {
                    text<<L"双岸 · ";
                    if (const auto* item=scene.city_site.plan.find(id)) {
                        const auto k=city::type(*item);
                        const auto& p=item->plot;
                        text<<(city::home(k)?L"住宅":city::gate(k)?L"城门":city::road(k)?L"街道":
                            city::crop(k)?L"农田":k==city::bastion?L"角楼":city::wall(k)?L"城墙":
                            k==city::crown?L"穹顶大厅":k==city::well?L"水井":k==city::hall?L"会馆":
                            k==city::park?L"庭院":k==city::stall?L"摊位":L"树木")
                            <<L" #"<<id<<L"   "<<p.width<<L"×"<<p.height<<L" 格   "
                            <<p.width*p.height*16<<L" m²";
                    } else text<<L"地块 #"<<id;
                    break;
                }
                case Scene::town_id: text<<L"港区 · 地物 #"<<id;break;
                case Scene::bridge_id: text<<(id==24?L"主桥":id==40?L"渡口":L"北桥");break;
                case Scene::pin_id: text<<(id==0?L"港口":id==1?L"双岸":L"聚落")
                    <<L"    双击地标飞往此处"; break;
                default:
                    if (street_mode) text<<L"双岸通勤 · 7 返回 · 8 北桥 · 9 返程 · C 对照 · P 暂停";
                    else if (state && state->regions.population) text<<L"全球模拟";
                    else if (live.population()) text<<L"正在启动";
                    else text<<L"滚轮缩放 · 拖动地表 · T 追踪运单 · W 全球";
                    break;
            }
            if (stats && !scene.editor.active && !scene.chart.enabled) {
                if (passengers && (street_mode || near_capital())) {
                    text<<L"   第 "<<passengers->tick<<L" 步   画面 "<<scene.represented<<L" 人 / "<<scene.figures<<L" 组";
                } else if (state && state->team && scene.selected==Scene::trip_id+state->track.id) {
                    text<<L"    "<<live.speed()<<L"×    Tab 换人 · X 汇总";
                } else if (state && state->local && cam.zoom()<=5. && on_street(state->local)) {
                    text<<L"   第 "<<state->local.tick<<L" 步    "<<live.speed()<<L"×   画面 "
                        <<scene.represented<<L" 人 / "<<scene.figures<<L" 组";
                } else if (state && state->regions.population && cam.zoom()>5.) {
                    const auto& data=state->regions;
                    text<<L"    全球 "<<data.population<<L" · 定居 "<<scene.map.settled()
                        <<L" · 在途 "<<data.in_transit<<L"    第 "<<data.tick<<L" 步"
                        <<L"    "<<live.speed()<<L"×";
                } else if (state) {
                    text<<L"    "<<live.speed()<<L"×  第 "<<state->tick<<L" 步"
                        <<(state->closed?L"  主桥封闭":state->planned?L"  主桥开放":L"  全程通行")
                        <<L"    排队 "<<state->counts.queued<<L"   签收 "<<state->arrived
                        <<L"   逾期 "<<state->late;
                    if (scene.represented)
                        text<<L"    画面 "<<scene.represented<<L" 人 / "<<scene.figures<<L" 组";
                }
                text<<std::fixed<<std::setprecision(1)<<L"    "<<rendered/(time-report)
                    <<L" fps    z "<<cam.zoom()<<L"    瓦片 "<<tiles.draws
                    <<L"    精灵 "<<draw.instances;
            }
            if (scene.markings.active()) {
                const auto& b=scene.markings;
                const auto metres=marks::angle_for(cam,b.size)*cam.radius();
                text.str(L"");
                text<<L"Meridian 0.2    标绘"<<(b.dirty()?L"*":L"")<<L"   "
                    <<(b.ink==1?L"浅金":b.ink==2?L"湖绿":L"海蓝")<<L"   半径 "
                    <<std::fixed<<std::setprecision(1)<<(metres<1000?metres:metres/1000.)
                    <<(metres<1000?L" m":L" km")<<L"   ";
                if (!notice.empty() && time<notice_end) text<<notice;
                else text<<L"左画右擦 · Tab 换色 · [ ] 大小 · F5/F9 存读 · F11 隐藏";
            }
            SetWindowTextW(window,text.str().c_str());
            report=time;
            rendered=0;
        }
    }
};

struct Host { App* app{}; std::exception_ptr error; };
LRESULT CALLBACK messages(HWND hwnd,UINT msg,WPARAM w,LPARAM l) {
    if (msg==WM_NCCREATE) {
        auto args=reinterpret_cast<CREATESTRUCTW*>(l);
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(args->lpCreateParams));
    }
    auto* host=reinterpret_cast<Host*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    try {
        if (msg==WM_DESTROY) {PostQuitMessage(0);return 0;}
        if (msg==WM_ERASEBKGND) return 1;
        if (!host || !host->app) return DefWindowProcW(hwnd,msg,w,l);
        auto& app=*host->app;
        const Point p{static_cast<double>(GET_X_LPARAM(l)),static_cast<double>(GET_Y_LPARAM(l))};
        switch (msg) {
            case WM_CLOSE: if (app.quit_ok()) DestroyWindow(hwnd);return 0;
            case WM_DPICHANGED: {
                const auto& bounds=*reinterpret_cast<const RECT*>(l);
                SetWindowPos(hwnd,nullptr,bounds.left,bounds.top,
                    bounds.right-bounds.left,bounds.bottom-bounds.top,SWP_NOZORDER|SWP_NOACTIVATE);
                return 0;
            }
            case WM_SIZE: app.resize({LOWORD(l),HIWORD(l)});return 0;
            case WM_COMMAND: app.action(LOWORD(w));return 0;
            case WM_KEYDOWN:
                if (!(l & (1LL<<30))) app.key(static_cast<unsigned>(w));
                return 0;
            case WM_MOUSEWHEEL: {
                POINT cursor{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
                ScreenToClient(hwnd,&cursor);
                if (app.inspector.contains({static_cast<double>(cursor.x),static_cast<double>(cursor.y)}) ||
                    app.street_panel.contains({static_cast<double>(cursor.x),static_cast<double>(cursor.y)}) ||
                    app.shifts.contains({static_cast<double>(cursor.x),static_cast<double>(cursor.y)}) ||
                    app.service.contains({static_cast<double>(cursor.x),static_cast<double>(cursor.y)}))
                    return 0;
                app.wheel(GET_WHEEL_DELTA_WPARAM(w)/120.,
                    {static_cast<double>(cursor.x),static_cast<double>(cursor.y)});
                return 0;
            }
            case WM_LBUTTONDOWN:
                if (app.inspector.contains(p)) {app.inspect_at(p);return 0;}
                if (app.shifts.contains(p) || app.street_panel.contains(p)) return 0;
                if (app.service.contains(p)) {app.visit_click(p);return 0;}
                app.was_flying=app.flight.has_value();
                app.interrupt(); app.dragging=true; app.moved=false; app.mouse=p; app.press=p;
                SetCapture(hwnd);return 0;
            case WM_LBUTTONUP:
                if (app.dragging && !app.moved && !app.service.contains(p) && !app.street_panel.contains(p) && !(app.scene.editor.active && app.was_flying))
                    app.click(p,(w&MK_SHIFT)!=0);
                app.dragging=false; ReleaseCapture(); return 0;
            case WM_LBUTTONDBLCLK:
                if (!app.inspector.contains(p) && !app.shifts.contains(p) && !app.service.contains(p) && !app.street_panel.contains(p) &&
                        !app.scene.editor.active && !app.scene.markings.active()) app.select(p,true);
                return 0;
            case WM_RBUTTONUP:
                if (!app.inspector.contains(p) && !app.shifts.contains(p) && !app.service.contains(p) && !app.street_panel.contains(p)) app.click(p,false,true);
                return 0;
            case WM_CAPTURECHANGED: app.dragging=false;return 0;
            case WM_MOUSEMOVE:
                app.scene.editor.cursor=p;
                if (app.dragging) {
                    if (std::hypot(app.press.x-p.x,app.press.y-p.y)>3) app.moved=true;
                    if (app.moved) { app.scene.camera.drag(app.mouse,p); app.mouse=p; }
                }
                return 0;
        }
        return DefWindowProcW(hwnd,msg,w,l);
    } catch (...) {
        if (host) host->error=std::current_exception();
        PostQuitMessage(1);
        return 0;
    }
}

int run(HINSTANCE instance, int show, bool smoke,bool world,bool work,bool local,bool basins,bool capital) {
    if (!IsProcessDPIAware()) SetProcessDPIAware();
    Host host{};
    WNDCLASSW wc{};
    wc.hInstance=instance;
    wc.style=CS_DBLCLKS;
    wc.lpfnWndProc=messages;
    wc.lpszClassName=L"MeridianPixelLab";
    wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    wc.hIcon=LoadIconW(nullptr,IDI_APPLICATION);
    require(RegisterClassW(&wc)!=0,"cannot register window");
    RECT frame{0,0,1280,720};
    AdjustWindowRect(&frame,WS_OVERLAPPEDWINDOW,TRUE);
    HWND window = CreateWindowExW(0,wc.lpszClassName,L"Meridian Engine   ·   像素与交通实验",
        WS_OVERLAPPEDWINDOW,CW_USEDEFAULT,CW_USEDEFAULT,frame.right-frame.left,frame.bottom-frame.top,
        nullptr,make_menu(),instance,&host);
    require(window!=nullptr,"cannot open viewer");
    RECT r;
    GetClientRect(window,&r);
    App app(window,{static_cast<unsigned>(r.right),static_cast<unsigned>(r.bottom)});
    host.app=&app;
    if (smoke) {
        require(static_cast<bool>(app.live.latest()),"empty initial traffic frame");
        if (!world) {
            const auto size=app.scene.camera.viewport();
            const auto scale=app.scene.camera.pixels_per_metre();
            const auto close=[&](const Camera& cam) {
                require(std::abs(scale-cam.pixels_per_metre())<1.e-9 && cam.compression()==.5,
                    "window resize changed pixel scale");
            };
            app.resize({1761,991});
            close(app.scene.camera);
            app.resize({231,147});
            app.resize({912,513});
            close(app.scene.camera);
            // Both named scales coincide at the lower zoom limit. Check
            // the 1x landing while flying and again once stationary.
            app.fly_grid(app.scene.shore,32.);
            app.resize({150,90});
            app.resize({912,513});
            auto& cam=app.scene.camera;
            app.flight->sample(cam,1.);
            app.flight.reset();
            app.target=cam.zoom();
            require(std::abs(2.*cam.pixels_per_metre()-scale)<1.e-9,"wrong native landing");
            app.resize({150,90});
            require(cam.zoom()==cam.lens().min_zoom,"tiny viewport did not clamp");
            app.resize({912,513});
            require(std::abs(2.*cam.pixels_per_metre()-scale)<1.e-9,"lost native scale on resize");
            app.wheel(1.,cam.center());
            require(!app.pixel_tile,"free zoom still pinned");
            app.action(Harbor);
            app.resize(size);
            auto end=app.scene.camera;
            require(app.flight.has_value(),"harbor flight interrupted");
            app.flight->sample(end,1.);
            close(end);
            app.scene.camera=end;
            app.interrupt();
        }
        app.paint(.02,true);
        app.select(app.scene.camera.center()+Point{-100,-45});
        require((app.scene.selected&Scene::kind)==Scene::harbor_id,"harbor picking failed");
        app.key('X');
        app.key(VK_F11);
        auto& board=app.scene.markings;
        const auto middle=app.scene.camera.center();
        const auto direction=*app.scene.camera.pick(middle);
        app.click(middle);
        require(board.active() && board.dirty() && board.current().at(direction)==1,"no annotation");
        app.paint(.02,true);
        app.key(VK_TAB);app.key(VK_OEM_4);
        app.click(middle);
        require(board.current().at(direction)==2,"cannot recolor");
        app.click(middle,false,true);
        require(!board.current().at(direction),"cannot clear inside a mark");
        app.action(Undo);
        require(board.current().at(direction)==2,"cannot undo annotation");
        app.action(Redo);
        for (int i=0;i<3;++i) app.action(Undo);
        require(!board.dirty() && !board.current().runs(),"cannot return to empty annotations");
        app.key(VK_ESCAPE);
        require(!board.active(),"annotation layer still visible");
        {
            auto settle=[&] {
                for (unsigned i=0;app.flight && i<60;++i) app.paint(.25,true);
                app.paint(.02,true);
                require(!app.flight,"unbounded city flight");
            };
            app.key('5');
            settle();
            auto& scene=app.scene;
            const auto id=scene.city_site.places.landmarks[2];
            const auto& building=*scene.city_site.plan.find(id);
            auto anchor=terrain::crossing_frame.surface(city::grid.offset(city::center(building.plot)),
                                                        scene.camera.radius());
            auto roof=scene.camera.project(anchor).pixel+Point{0,-9};
            app.select(roof,true);
            require(app.flight && scene.selected==Scene::block_id+id,"city landmark click");
            settle();
            auto contact=scene.camera.project(anchor);
            require(scene.pointer && contact.visible && std::abs(contact.pixel.x-middle.x)<1.,
                    "city ground anchor lost");
            app.select(contact.pixel+Point{0,-94});
            require(scene.selected==Scene::block_id+id,"close landmark pick failed");
            app.key('6');
            settle();
            app.key('6');
            settle();
            auto gate=scene.city_site.plan.find(scene.selected&Scene::number);
            require(scene.pointer && gate && city::gate(city::type(*gate)),"cannot cycle to gate");
            app.key('X');
            auto speed=app.live.speed();
            app.key('8');
            auto observe=[&] {
                const auto until=Clock::now()+std::chrono::seconds(90);
                do {
                    app.paint(.12,true);
                    require(Clock::now()<until,"street experiment timed out");
                } while (app.street_seek!=UINT32_MAX || app.street_session->status().busy!=city::StreetJob::none);
                settle();
                require(!app.street_session->status().failed && app.street_session->latest(),
                    "street replay failed");
            };
            observe();
            require(app.street_mode && !app.live.speed() && app.street_session->latest()->tick==700 &&
                scene.streets.queued>2000 && app.street_panel.contains({40,40}),"missing bridge queues");
            app.key('T');
            app.paint(.03,true);
            settle();
            const auto id0=app.street_selection();
            require(app.following && scene.pointer && scene.selected_group && id0<100'000,"street tracking failed");
            app.key(VK_TAB);
            app.paint(.03,true);
            settle();
            require(app.following && app.street_selection()!=id0,"street cycle failed");
            app.key('X');
            app.key('C');
            observe();
            require(!app.street_session->latest()->closed && app.street_session->latest()->tick==700,
                "street comparison drift");
            app.key(VK_OEM_PERIOD);
            observe();
            require(app.street_session->latest()->tick==701,"street step failed");
            app.key('9');
            observe();
            require(app.street_session->latest()->tick==3550 && scene.represented,"return seek failed");
            app.key(VK_F1);
            require(!app.street_panel.contains({40,40}),"hidden street controls still active");
            app.key(VK_F1);
            app.key(VK_ESCAPE);
            require(!app.street_mode && app.live.speed()==speed,"street exit failed");
            app.key('7');
            observe();
            require(app.street_session->latest()->tick==3550,"street resume failed");
            app.key('7');
            require(!app.street_mode && app.live.speed()==speed,"street return failed");
        }
        app.action(Cruise);
        for (int i=0;i<144;++i) {
            if (i==20) app.resize({900,540});
            if (i==34) app.key('N');
            if (i==36) app.key('G');
            if (i==37) app.key('G');
            if (i==77) app.key('B');
            if (i==90) app.key('R');
            if (i==101) app.key('V');
            if (i==120) app.wheel(2.,{420,210});
            if (i==130) app.key('L');
            if (i==131) app.key('T');
            if (i==132) app.key('C');
            if (i==138) app.key('P');
            if (i==140) app.key('P');
            try { app.paint(.3,true); }
            catch (...) { std::cerr<<"window smoke failed at frame "<<i<<std::endl; throw; }
        }
        app.key('E');
        for (int i=0;i<50 && app.flight;++i) app.paint(.25,true);
        app.paint(.02,true);
        require(app.scene.editor.active && app.scene.worksite(),"viewer cannot enter planning");
        const auto vacant=edit_check::vacant(app.scene);
        const auto x=static_cast<int>(std::round(vacant.x)),y=static_cast<int>(std::round(vacant.y));
        auto point=MAKELPARAM(x,y);
        SendMessageW(window,WM_MOUSEMOVE,0,point);
        app.paint(.02,true);
        require(app.scene.editor.hover && app.scene.editor.result.accepted(),"no build hint");
        SendMessageW(window,WM_LBUTTONDOWN,MK_LBUTTON,point);
        SendMessageW(window,WM_LBUTTONUP,0,point);
        require(app.scene.cache.changed_sites()==1,"place command not committed");
        app.action(Undo);
        require(!app.scene.cache.changed_sites(),"undo lost");
        app.action(Redo);
        require(app.scene.cache.changed_sites()==1,"redo lost");
        app.paint(.02,true);
        auto picked=edit_check::hit(app.scene,vacant,Village::added);
        app.click(picked,true);
        require(app.scene.editor.moving==Village::added,"move selection lost");
        app.click(picked,false,true);
        require(!app.scene.editor.moving && app.scene.cache.changed_sites(),"cancel lost");
        app.click(picked,false,true);
        require(!app.scene.cache.changed_sites(),"remove lost");
        app.key(VK_TAB);
        require(app.scene.editor.style==1,"brush selection");
        app.key(VK_F7);
        app.paint(.1,true);
        for (int i=0;i<10;++i) app.paint(.1,true);
        require(app.scene.trial && app.scene.trial->now()>=10 && app.scene.trial_people &&
            app.scene.trial->original.outcome()==app.scene.trial->plan.outcome(),
            "visit comparison unavailable");
        auto panel_click=[&](int column) {
            auto at=app.service.at(column,300);
            auto where=MAKELPARAM(static_cast<int>(at.x),static_cast<int>(at.y));
            SendMessageW(window,WM_LBUTTONDOWN,MK_LBUTTON,where);
            SendMessageW(window,WM_LBUTTONUP,0,where);
            if (host.error) std::rethrow_exception(host.error);
        };
        panel_click(44);
        auto frozen_at=app.scene.trial->now();
        app.paint(.2,true);
        require(app.scene.trial->now()==frozen_at && app.scene.trial->paused &&
            !app.scene.cache.changed_sites(),"visit pause touched planner");
        panel_click(270);
        require(app.scene.cache.changed_sites()==1 && !app.scene.trial->paused &&
            !app.scene.trial->now(),"well comparison did not restart");
        app.paint(.2,true);
        app.action(Undo);
        require(!app.scene.cache.changed_sites() && app.scene.trial->revised_at==2,
            "well undo did not revise active visits");
        panel_click(150);
        require(!app.scene.trial->now(),"visit restart unavailable");
        app.paint(.1,true);
        app.key(VK_F7);
        app.paint(.1,true);
        require(!app.scene.trial && app.scene.editor.active,"visit exit closed editor");
        app.key(VK_F7);
        app.paint(.1,true);
        require(app.scene.trial.has_value(),"cannot reopen visits");
        app.key(VK_ESCAPE);
        require(!app.scene.editor.active && !app.scene.trial,"exit planner");
        app.scene.editor.dirty=false;
        app.key('A');
        auto wait_mode=[&](bool adaptive) {
            auto until=Clock::now()+std::chrono::seconds(8);
            while (static_cast<bool>(app.live.latest()->choice.round)!=adaptive) {
                require(Clock::now()<until,"single-city mode did not switch");
                std::this_thread::sleep_for(std::chrono::milliseconds(3));
            }
        };
        wait_mode(true);
        app.key('T');
        app.paint(.02,true);
        require(app.live.latest()->choice.first_choices==26834,"bad initial assignment");
        app.key('X');
        app.key('A');
        wait_mode(false);
        for (auto mode:{1u,2u,0u}) {
            app.key('S');
            const auto until=Clock::now()+std::chrono::seconds(8);
            while (app.live.latest()->ferry.mode!=mode) {
                require(Clock::now()<until,"ferry mode did not switch");
                std::this_thread::sleep_for(std::chrono::milliseconds(3));
            }
            app.key('T');
            require(app.scene.selected==Scene::trip_id+(mode?ferry_trip:sample_trip),"wrong ferry sample");
            app.paint(.02,true);
            app.key('X');
        }
        app.key(VK_F4);
        const auto proof_until=Clock::now()+std::chrono::seconds(20);
        while (!app.inspector.ready()) {
            require(Clock::now()<proof_until,"replay panel unavailable");
            app.paint(.02,true);
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
        }
        require(app.inspector.worker()==17'049,"unexpected witness");
        app.key(VK_TAB); app.paint(.02,true);
        require(app.inspector.worker()==17'050,"cannot inspect next member");
        app.key(VK_RIGHT);app.paint(.02,true);
        require(app.inspector.worker()==17'054,"cannot inspect next group");
        SendMessageW(window,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(267,430));
        require(app.inspector.worker()==17'049,"example button failed");
        SendMessageW(window,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(139,214));
        require(app.inspector.worker()==17'048,"member row click failed");
        SendMessageW(window,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(395,432));
        require(app.following && app.scene.selected==Scene::trip_id+17'048,"cannot follow witness");
        app.key(VK_ESCAPE);app.key('X');
        require(!app.inspector.visible(),"inspector still open");
        if (world) {
            app.key('D');
            for (int i=0;i<50 && app.flight;++i) app.paint(.25,true);
            app.paint(.02,true);
            require(app.scene.editor.routes && app.scene.editor.style==Village::street,
                "street tool unavailable");
            app.key('Q');
            require(app.scene.editor.style==Village::fountain,"well tool unavailable");
            app.key(VK_F3);
            require(!app.scene.editor.routes,"cannot hide walk route");
            app.key('K');
            auto finish_survey=[&] {
                auto until=Clock::now()+std::chrono::seconds(30);
                while (app.scene.chart.busy()) {
                    require(Clock::now()<until,"survey timed out");
                    app.paint(.02,true);
                    std::this_thread::sleep_for(std::chrono::milliseconds(3));
                }
                for (int i=0;i<60 && app.flight;++i) app.paint(.25,true);
                app.paint(.02,true);
            };
            finish_survey();
            auto& chart=app.scene.chart;
            require(chart.enabled && chart.report && app.scene.drawn_route_points,
                "no route overlay");
            const auto original=chart.report->selected;
            app.key(VK_OEM_4);app.key(VK_OEM_4);
            require(chart.stage==0,"cannot lower water");
            auto start=app.scene.camera.project(chart.center(original.a));
            require(start.visible,"departure out of view");
            app.click(start.pixel);
            finish_survey();
            require(chart.report->selected.b==original.a && chart.report->paths[0].cost==0,
                "destination snap failed");
            app.click({},false,true);
            finish_survey();
            require(chart.report->selected==original,"example not restored");
            app.key('Y');
            finish_survey();
            require(chart.delivery && chart.delivery->sim.conserved(),"missing trial cargo");
            auto& preview=*chart.delivery;
            preview.advance(0,11.9);
            app.key('Y');
            require(preview.paused && preview.sim.dispatched==48,"preview pause failed");
            app.key(VK_OEM_6);app.key(VK_OEM_6);
            app.paint(.2,true);
            require(preview.retired==48 && preview.sim.traffic().now()==12,
                "tide changed existing travel");
            app.key('Y');
            app.paint(.5,true);
            require(!preview.paused && preview.sim.dispatched>48 && preview.retired==48 &&
                app.scene.trial_marks>app.scene.retired_marks && app.scene.retired_marks>0,
                "missing concurrent routes");
            preview.advance(2,245.);
            app.paint(.05,true);
            require(preview.sim.complete() && preview.sim.conserved(),"incomplete trial");
            require(chart.stage==2 && chart.report->paths[2].cost>chart.report->paths[0].cost,
                "detour not restored");
            app.key(VK_ESCAPE);
            require(!chart.enabled,"route mode still on");
            app.key('P');
            app.key('W');
            require(app.live.population()==30'000'000,"world mode unavailable");
            const auto limit=Clock::now()+std::chrono::seconds(30);
            while (!app.live.latest()->regions.population) {
                require(Clock::now()<limit,"world initialization timeout");
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            for (int i=0;i<60 && app.flight;++i) app.paint(.25,true);
            app.paint(.02,true);
            const auto read=app.live.latest();
            require(app.scene.map.drawn && read->regions.population==30'000'000 &&
                    app.scene.map.settled()+read->regions.in_transit==30'000'000,
                    "invalid global view");
            app.key('H'); app.paint(.02,true);
            require(!app.scene.map.visible,"census toggle failed");
            app.key('H'); app.paint(.02,true);
            bool picked_district=false;
            for (U32 i=2;i<WorldMap::capacity && !picked_district;++i) {
                auto anchor=app.scene.map.center(i);
                if (app.scene.map.group(i).representative!=i) continue;
                auto spot=app.scene.camera.project(anchor);
                if (!spot.visible) continue;
                app.select(spot.pixel);
                if ((app.scene.selected&Scene::kind)==Scene::district_id &&
                        (app.scene.selected&Scene::number)>=2) {
                    app.select(spot.pixel,true);
                    const auto id=app.scene.selected&Scene::number;
                    require(app.flight && app.scene.editor.site+2==id,"world selection failed");
                    picked_district=true;
                }
            }
            require(picked_district,"no selectable districts");
            app.key('U');
            for (int i=0;i<20 && app.flight;++i) app.paint(.25,true);
            app.paint(.1,true);
            require(app.following && (app.scene.selected&Scene::kind)==Scene::convoy_id &&
                    app.scene.convoy_marks==1 && app.scene.map.connections==1,
                    "convoy tracking failed");
            app.key('U');
            require(!app.following && !app.scene.selected,"convoy release failed");
            if (capital) {
                const auto end=Clock::now()+std::chrono::seconds(70);
                auto wait=[&](auto predicate) {
                    while (!predicate(*app.live.latest())) {
                        require(Clock::now()<end,"expanded city did not publish");
                        std::this_thread::sleep_for(std::chrono::milliseconds(4));
                    }
                };
                auto settle=[&] {
                    for (U32 i=0;i<72 && (app.target_pending || app.flight);++i) app.paint(.25,true);
                    app.paint(.4,true);
                };
                app.key('0');
                wait([](auto& s){return s.capital.has_value();});
                settle();
                auto first=app.live.latest();
                auto id=first->capital->next(UINT32_MAX,true);
                require(id<Crossing::requests && first->capital->tick==1 &&
                    first->capital->sent==200 && first->local.agents==11'840'000 &&
                    first->team.slots==7'500'000 && app.street_panel.contains({40,40}),
                    "missing shared city population");
                auto generation=first->generation;
                first={};
                app.key('T');
                wait([=](auto& s){return s.capital->watch==id;});
                settle();
                require(app.following && app.scene.team_visible && app.scene.pointer &&
                        app.street_selection()==id && app.scene.streets.accounted>0,
                        "missing resident/team at street scale");
                app.key(VK_TAB);
                auto peer=id/4*4+(id+1)%4;
                wait([=](auto& s){return s.capital->watch==peer;});
                settle();
                require(app.live.latest()->team.id==id/4 && app.street_selection()==peer,
                        "wrong expanded teammate");
                app.key('4');
                settle();
                require(!app.street_panel.contains({40,40}) && app.scene.map.drawn>0,
                        "capital banner leaked to orbit");
                app.key('N');
                settle();
                wait([&](auto& s){return s.local.focus.district==app.scene.editor.site+2;});
                app.paint(.15,true);
                require(app.on_street(app.live.latest()->local) && app.scene.represented>0,
                        "lost local commuters while changing scale");
                app.key('0');
                settle();
                require(app.live.latest()->generation==generation && app.live.latest()->capital->tick==1 &&
                        app.street_panel.contains({40,40}),"camera rebuilt or changed the world");
                app.action(CapitalWitness);
                wait([](auto& s){return s.capital && s.capital->tick==capital_stop && s.planned;});
                settle();
                auto shut=app.live.latest();
                const auto* queued=shut->capital->find(capital_trip);
                require(!app.live.speed() && queued && queued->queued() && app.scene.team_visible &&
                        shut->track.queue && shut->track.ticket==capital_trip+1,
                        "missing witness at north bridge");
                shut={};
                app.key('C');
                wait([](auto& s){return s.capital && s.capital->tick==capital_stop && !s.planned;});
                settle();
                auto open=app.live.latest();
                require(open->track.id==capital_trip && open->team.arrived==4 && open->track.finish==243 &&
                        open->team.forecast==781 && app.scene.team_visible,"wrong counterfactual state");
            }
            if (work) {
                app.key('O');
                const auto end=Clock::now()+std::chrono::seconds(45);
                while (!app.live.latest()->team) {
                    require(Clock::now()<end,"workshops did not start");
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
                for (U32 i=0;i<64 && (app.target_pending || app.flight);++i) app.paint(.25,true);
                app.paint(.4,true);
                require(app.following && app.scene.team_visible &&
                    app.live.latest()->team.slots==7'500'000,"no workshop badge");
                for (U32 k=1;k<=4;++k) {
                    app.key(VK_TAB);
                    const auto watch=sample_trip/4*4+(sample_trip+k)%4;
                    while (app.live.latest()->track.id!=watch) {
                        require(Clock::now()<end,"team selection did not change");
                        std::this_thread::sleep_for(std::chrono::milliseconds(5));
                    }
                    for (U32 i=0;i<64 && (app.target_pending || app.flight);++i) app.paint(.25,true);
                    app.paint(.4,true);
                    require(app.scene.team_visible && app.live.latest()->team.id==sample_trip/4 &&
                            app.live.latest()->team.time==1,"paused team view drift");
                }
                app.key('X');
                app.paint(.4,true);
                require(!app.scene.team_visible && !app.following,"team badge did not close");
            }
            if (local) {
                if (basins) app.action(BasinMode); else app.key('Z');
                const auto end=Clock::now()+std::chrono::seconds(55);
                auto wait=[&](auto condition) {
                    while (!condition()) {
                        require(Clock::now()<end,"no shift snapshot");
                        std::this_thread::sleep_for(std::chrono::milliseconds(5));
                    }
                };
                wait([&]{return static_cast<bool>(app.live.latest()->local);});
                app.paint(.02,true);
                for (U32 k=0;k<45 && app.flight;++k) app.paint(.2,true);
                const auto first=app.live.latest()->local;
                require(!!first.offsets==basins && first.tick==1 && first.agents==11'840'000 && first.active.total()>0 &&
                    app.scene.map.drawn>0,"no active settlements");
                app.key('N');
                for (U32 k=0;k<45 && app.flight;++k) app.paint(.2,true);
                wait([&]{return app.live.latest()->local.focus.district==app.scene.editor.site+2;});
                app.paint(.15,true);
                require(app.scene.represented>0 && app.on_street(app.live.latest()->local),"no local people");
                app.key(VK_TAB);
                app.paint(.1,true);
                require((app.scene.selected&Scene::kind)==Scene::resident_id && app.scene.pointer &&
                    app.live.latest()->local.tick==1,"no local worker");
                app.key(VK_F4); app.paint(.1,true); app.key(VK_F4); app.paint(.1,true);
                app.key(VK_F1); app.paint(.1,true); app.key(VK_F1);
                app.key('N');
                for (U32 k=0;k<45 && app.flight;++k) app.paint(.2,true);
                wait([&]{return app.live.latest()->local.focus.district==app.scene.editor.site+2;});
                app.paint(.12,true);
                require(app.live.latest()->local.totals==first.totals &&
                    app.live.latest()->local.active==first.active,"selection changed local state");
                if (basins) {
                    app.action(ShiftMode);
                    wait([&]{
                        auto snap=app.live.latest();
                        return snap->local && !snap->local.offsets;
                    });
                    app.paint(.02,true);
                    require(!app.live.weighted() && app.live.settlements() &&
                        app.live.latest()->local.tick==1,"cannot switch distribution");
                }
            }
            app.key('W'); app.key('P');
        }
        app.gpu.wait();
        require(app.gpu.stats().draw_calls>=1,"viewer did not draw");
        require(static_cast<bool>(app.live.latest()),"no traffic snapshot");
        host.app=nullptr;
        DestroyWindow(window);
        return 0;
    }
    ShowWindow(window,show);
    if (world) app.action(capital?CapitalMode:basins?BasinMode:local?ShiftMode:work?WorkMode:WorldMode);
    auto last = Clock::now();
    bool done=false;
    while (!done) {
        MSG message;
        while (PeekMessageW(&message,nullptr,0,0,PM_REMOVE)) {
            if (message.message==WM_QUIT) { done=true;break; }
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (host.error) std::rethrow_exception(host.error);
        if (done) break;
        if (IsIconic(window)) { WaitMessage(); continue; }
        auto now=Clock::now();
        app.paint(std::min(.1,std::chrono::duration<double>(now-last).count()),false);
        last=now;
    }
    host.app=nullptr;
    return 0;
}
}

int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,LPWSTR args,int show) {
    const std::wstring_view options(args);
    const bool capital=options==L"--capital" || options==L"--smoke-capital";
    const bool basins=options==L"--basins" || options==L"--smoke-basins";
    const bool local=basins || options==L"--settlements" || options==L"--smoke-settlements";
    const bool work=options==L"--workshops" || options==L"--smoke-workshops";
    const bool smoke=options==L"--smoke-capital" || options==L"--smoke-basins" || options==L"--smoke-settlements" || options==L"--smoke" || options==L"--smoke-world" || options==L"--smoke-workshops";
    const bool world=capital || local || work || options==L"--world" || options==L"--smoke-world";
    try { return run(instance,show,smoke,world,work,local,basins,capital); }
    catch (const std::exception& e) {
        if (!smoke) MessageBoxA(nullptr,e.what(),"Meridian Engine",MB_ICONERROR);
        else { std::cerr<<e.what()<<std::endl; OutputDebugStringA(e.what()); }
        return 1;
    }
}
