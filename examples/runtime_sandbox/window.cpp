#include "display.hpp"
#include "trace.hpp"
#include <dwmapi.h>
#include <objbase.h>
#include <shellapi.h>
#include <windowsx.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <future>
#include <numeric>
#include <thread>

namespace river::ui {
namespace {
using Path=std::filesystem::path;
using Clock=std::chrono::steady_clock;
using Time=Clock::time_point;
using std::wstring;
using meridian::planet::Point;
double ms(Time start,Time end=Clock::now()) {return std::chrono::duration<double,std::milli>(end-start).count();}
struct Options {
    Path inputs,review,load,input,record;
    bool closed=true;
    U lanes=4;
};
Options parse() {
    Options options;
    int count=0;
    auto** args=CommandLineToArgvW(GetCommandLineW(),&count);
    require(args && count,"invalid arguments");
    options.inputs=std::filesystem::absolute(args[0]).parent_path()/"inputs";
    for (int i=1;i<count;++i) {
        const wstring key=args[i];
        const auto value=[&](){if (++i>=count) throw std::invalid_argument("missing value");return args[i];};
        if (key==L"--review") options.review=value();
        else if (key==L"--load") options.load=value();
        else if (key==L"--input") options.input=value();
        else if (key==L"--record") options.record=value();
        else if (key==L"--lanes") options.lanes=static_cast<U>(std::stoul(value()));
        else if (key==L"--branch") {
            const wstring branch=value();
            require(branch==L"A" || branch==L"B","expected A or B");
            options.closed=branch==L"B";
        } else throw std::invalid_argument("unknown option");
    }
    LocalFree(args);
    require(options.lanes && options.lanes<=32,"expected 1 to 32 lanes");
    return options;
}
struct Measurements {
    struct Observation {Tick boundary;Id selected;double zoom,input_ms;bool paused;};
    std::vector<Observation> observations;
    std::vector<double> frames,draw,input;
    Time prev{},pending{},start{};
    int w{},h{},hz{};
    U syncs{};
    static void distribution(std::ostream& out,std::vector<double> samples) {
        require(!samples.empty(),"missing window measurements");
        const auto count=static_cast<double>(samples.size());
        std::sort(samples.begin(),samples.end());
        const auto p=[&](double k){return samples.at(static_cast<std::size_t>(std::ceil(count*k))-1);};
        out<<"{\"n\":"<<samples.size()<<",\"mean\":"<<std::accumulate(samples.begin(),samples.end(),0.)/count
           <<",\"p50\":"<<p(.5)<<",\"p95\":"<<p(.95)<<",\"p99\":"<<p(.99)<<",\"max\":"<<samples.back()<<'}';
    }
    void save(const Path& directory,Tick tick,double save_ms,double load_ms,bool resumed) const {
        require(observations.size()==draw.size() && frames.size()+1==draw.size(),"missing frame data");
        std::ofstream series(directory/"frames.csv");
        series<<"frame,boundary,selected,zoom,paused,interval_ms,render_present_ms,handler_to_present_ms\n";
        for (std::size_t i=0;i<draw.size();++i) {
            const auto& sample=observations[i];
            series<<i<<','<<sample.boundary<<','<<sample.selected<<','<<sample.zoom<<','<<sample.paused<<',';
            if (i) series<<frames[i-1];
            series<<','<<draw[i]<<',';
            if (sample.input_ms>0) series<<sample.input_ms;
            series<<'\n';
        }
        series.close();
        require(series.good(),"cannot write frame timings");
        std::ofstream report(directory/"window.json");
        const auto total=ms(start,prev);
        const auto slots=std::floor(total*60/1000.);
        report<<"{\"version\":\"0.5.0\",\"scene\":\"rivergate\",\"renderer\":\"GDI DIB\","
              <<"\"buffer\":[1440,840],\"client\":["<<w<<','<<h<<"],\"unit\":\"wall_ms\","
              <<"\"desktop_hz\":"<<hz<<",\"dwm_flush_ok\":"<<syncs<<",\"target_hz\":60,"
              <<"\"elapsed_ms\":"<<total<<",\"fps\":"<<1000.*static_cast<double>(frames.size())/total
              <<",\"missing_60hz_slots\":"<<std::max(0.,slots-static_cast<double>(frames.size()))
              <<",\"frame_interval\":";
        distribution(report,frames);
        report<<",\"render_present\":";
        distribution(report,draw);
        report<<",\"input_handler_to_present\":";
        distribution(report,input);
        report<<",\"save_ms\":"<<save_ms<<",\"load_ms\":"<<load_ms<<",\"resumed\":"<<(resumed?"true":"false")
              <<",\"step\":"<<tick<<",\"picked\":"<<observations.back().selected<<",\"paused_round_trip\":true,"
                "\"wheel_and_drag\":true,\"result\":\"PASS\"}\n";
        report.close();
        require(report.good(),"cannot write window report");
    }
};
struct App {
    Options args;
    Screen display;
    HWND hwnd{};
    HUD hud;
    std::unique_ptr<Session> session;
    std::optional<View> frame;
    std::vector<Input> log;
    std::optional<Trace> trace;
    std::exception_ptr error;
    bool done=false,dragging=false,moved=false;
    Time prev=Clock::now(),notice_until{},flight_start{};
    std::optional<meridian::planet::Flight> flight;
    std::future<double> background;
    double fraction=0.,load_ms=0.,save_ms=0.,wheel_target=0.;
    U command_number=1000;
    Point cursor{},pivot{art::width*.5,art::height*.5};
    Measurements stats;
    int stage=0;
    std::string paused;
    bool review() const {return !args.review.empty();}
    Path save_folder() const {return review()?args.review/"saves":Path("Rivergate-saves");}
    explicit App(Options opt):args(std::move(opt)) {
        if (review()) {
            std::filesystem::create_directories(args.review);
            trace.emplace(args.review/"window.jsonl");
        }
        reset(args.closed,true);
    }
    void notify(wstring label) {
        hud.notice=std::move(label);
        notice_until=Clock::now()+std::chrono::milliseconds(2700);
    }
    void reset(bool closed,bool initial=false) {
        hud={};
        hud.closed=closed;
        session=std::make_unique<Session>(Settings{464384013,args.lanes});
        if (initial && !args.load.empty()) {
            const auto begin=Clock::now();
            session->load(args.load);
            load_ms=ms(begin);
            log.clear();
            if (!args.input.empty()) {
                log=read_inputs(args.input);
                require(session->submit(log),"duplicate or late command after load");
            }
            notify(L"已恢复存档   ·   第 "+std::to_wstring(session->now())+L" 步");
        } else {
            const auto path=initial && !args.input.empty()?args.input:args.inputs/(closed?"B.txt":"A.txt");
            log=read_inputs(path);
            if (std::none_of(log.begin(),log.end(),[](const auto& c){return c.tick<2;}))
                require(session->engine().advance(2)==2,"cannot prepare S0");
            require(session->submit(log),"command log rejected");
        }
        session->engine().pause();
        frame=session->view();
        flight.reset();
        display.map.camera().focus(meridian::planet::Frame{});
        display.map.camera().set_zoom(0);
        fraction=wheel_target=0;
        note();
    }
    void note() {
        for (auto f:frame->facts) {
            if (f.topic==Topic::command || f.reason==Reason::reserved) continue;
            if (f.topic==Topic::transit && f.object!=hud.selected && f.reason!=Reason::blocked) continue;
            if (f.reason==Reason::shipped && f.object!=hud.selected) continue;
            hud.log.push_back(f);
            if (hud.log.size()>24) hud.log.pop_front();
        }
    }
    void advance() {
        require(session->engine().step(),"unexpected runtime stop");
        frame=session->view();
        if (trace) trace->record(*frame);
        note();
        if (hud.placing) hud.placing=false;
    }
    void edit(Op op,std::initializer_list<U> args_in) {
        const Input command{session->now(),command_number++,op,args_in};
        if (session->submit(std::span{&command,1})) {
            log.push_back(command);
            notify(hud.paused?L"指令已排入第 "+std::to_wstring(session->now())+L" 步   ·   按 N 单步执行":L"指令已提交");
        } else notify(L"输入键冲突，指令未提交");
    }
    void aim(bool orbit) {
        auto& camera=display.map.camera();
        const auto* anchor=frame->surface.find(hud.selected);
        const auto focus=anchor?anchor->direction:location({0,0});
        const meridian::planet::Frame target(orbit || hud.follow?focus:location({0,0}));
        wheel_target=orbit?art::orbit:0.;
        flight.emplace(camera,target,wheel_target);
        flight_start=Clock::now();
        hud.away=orbit;
    }
    void write_snapshot(const Path& path) {
        const auto begin=Clock::now();
        if (background.valid()) save_ms+=background.get();
        auto image=session->engine().freeze();
        background=std::async(std::launch::async,[snapshot=std::move(image),path,begin] {
            snapshot.save(path);
            return ms(begin);
        });
    }
    void action(Action control) {
        const auto* link=frame->road(bridge);
        const auto capacity=link?link->link.passage.capacity:0;
        switch (control) {
        case Action::none:return;
        case Action::play:
            hud.paused=!hud.paused;
            session->engine().pause(hud.paused);
            break;
        case Action::single:
            session->engine().pause();
            hud.paused=true;fraction=0;
            advance();
            break;
        case Action::speed:hud.speed=hud.speed>=8?1:hud.speed*2;break;
        case Action::reset:reset(hud.closed);break;
        case Action::branch_a:reset(false);break;
        case Action::branch_b:reset(true);break;
        case Action::follow:
            hud.follow=!hud.follow;
            if (hud.follow) aim(false);
            break;
        case Action::orbit:aim(!hud.away);break;
        case Action::change:edit(Op::capacity,{2,capacity?0u:1u});break;
        case Action::plus:edit(Op::capacity,{2,std::min(64u,capacity+1)});break;
        case Action::minus:edit(Op::capacity,{2,capacity?capacity-1:0u});break;
        case Action::workbench:hud.edit=!hud.edit;hud.placing=false;break;
        case Action::spawn:edit(Op::spawn,{});break;
        case Action::retire:edit(Op::retire,{static_cast<U>(hud.selected)});break;
        case Action::supply:edit(Op::supply,{1,2,frame->supplies?0u:1u});break;
        case Action::send:edit(Op::dispatch,{8});break;
        case Action::add_road:edit(Op::road,{1,3,4,2});break;
        case Action::erase_road:{
            const auto it=std::find_if(frame->roads.rbegin(),frame->roads.rend(),[](const auto& item){
                return item.id>8 && !item.removed;
            });
            if (it==frame->roads.rend()) notify(L"尚未添加近路");
            else edit(Op::erase_road,{static_cast<U>(it->id)});
            break;
        }
        case Action::place:hud.placing=!hud.placing;if (hud.placing) notify(L"请在街道视角点击空地，放置 2 × 2 仓棚");break;
        case Action::remove:edit(Op::remove,{static_cast<U>(hud.selected)});break;
        case Action::save: {
            std::filesystem::create_directories(save_folder());
            write_snapshot(save_folder()/"harbor.bin");
            save_inputs(save_folder()/"inputs.txt",log);
            notify(L"正在后台保存港区与指令");
            break;
        }
        case Action::load:
            try {
                if (background.valid()) save_ms+=background.get();
                std::vector<Input> recorded;
                if (std::filesystem::exists(save_folder()/"inputs.txt"))
                    recorded=read_inputs(save_folder()/"inputs.txt");
                session->load(save_folder()/"harbor.bin");
                session->engine().pause();hud.paused=true;
                fraction=0;hud.log.clear();frame=session->view();note();
                log=std::move(recorded);
                notify(L"读档成功   ·   待执行指令已恢复");
            } catch (const std::exception&) {notify(L"读档失败，原世界保留");}
            break;
        }
    }
    POINT native(int x,int y) const {
        RECT r{};GetClientRect(hwnd,&r);
        return {MulDiv(x,r.right,screen_w),MulDiv(y,r.bottom,screen_h)};
    }
    POINT client(int x,int y) const {
        RECT r{};GetClientRect(hwnd,&r);
        return {MulDiv(x,screen_w,std::max(1L,r.right)),MulDiv(y,screen_h,std::max(1L,r.bottom))};
    }
    void select(int x,int y) {
        if (hud.placing) {
            const auto& camera=display.map.camera();
            const auto point=camera.pick({x*.5,y*.5});
            if (point) {
                const auto local=meridian::planet::Frame{}.local(*point,radius);
                if (local) {
                    const auto i=static_cast<int>(std::floor((local->x-local->y)/5));
                    const auto j=static_cast<int>(std::floor((-local->x-local->y)/5));
                    edit(Op::place,{static_cast<U>(i),static_cast<U>(j)});
                }
            }
            hud.placing=false;
        } else if (const auto id=display.map.pick(x/2,y/2)) {
            hud.selected=id;
            hud.follow=false;
        }
    }
    LRESULT message(UINT code,WPARAM key,LPARAM pos) {
        if (review() && (code==WM_KEYDOWN || code==WM_LBUTTONDOWN || code==WM_MOUSEWHEEL) && stats.pending==Time{})
            stats.pending=Clock::now();
        switch (code) {
        case WM_ERASEBKGND:return 1;
        case WM_CLOSE:done=true;return 0;
        case WM_PAINT:{
            PAINTSTRUCT paint{};
            const auto dc=BeginPaint(hwnd,&paint);
            RECT r{};GetClientRect(hwnd,&r);
            display.present(dc,r.right,r.bottom);
            EndPaint(hwnd,&paint);
            return 0;
        }
        case WM_KEYDOWN:
            if (pos&(1L<<30)) return 0;
            switch (key) {
            case VK_ESCAPE:if (hud.placing) hud.placing=false;else done=true;break;
            case VK_SPACE:action(Action::play);break;
            case 'N':action(Action::single);break;
            case 'V':action(Action::speed);break;
            case 'F':action(Action::follow);break;
            case 'G':action(Action::orbit);break;
            case 'R':action(Action::reset);break;
            case 'E':action(Action::workbench);break;
            case 'C':action(Action::change);break;
            case 'A':action(Action::branch_a);break;
            case 'B':action(Action::branch_b);break;
            case VK_F5:action(Action::save);break;
            case VK_F9:action(Action::load);break;
            default:break;
            }
            return 0;
        case WM_MOUSEWHEEL:{
            POINT p{GET_X_LPARAM(pos),GET_Y_LPARAM(pos)};
            ScreenToClient(hwnd,&p);
            p=client(p.x,p.y);
            if (p.x>=panel) return 0;
            pivot={p.x*.5,p.y*.5};
            flight.reset();
            hud.follow=false;
            wheel_target=std::clamp(wheel_target-.5*GET_WHEEL_DELTA_WPARAM(key)/WHEEL_DELTA,-1.15,17.7);
            hud.away=wheel_target>8.;
            return 0;
        }
        case WM_LBUTTONDOWN:{
            const auto p=client(GET_X_LPARAM(pos),GET_Y_LPARAM(pos));
            const auto button=display.hit(p.x,p.y);
            if (button!=Action::none) action(button);
            else if (p.x<panel) {
                SetCapture(hwnd);
                dragging=true;moved=false;cursor={p.x*.5,p.y*.5};
            }
            return 0;
        }
        case WM_MOUSEMOVE:
            if (dragging) {
                const auto p=client(GET_X_LPARAM(pos),GET_Y_LPARAM(pos));
                const Point now{p.x*.5,p.y*.5};
                if (moved || std::abs(cursor.x-now.x)+std::abs(cursor.y-now.y)>2) {
                    moved=true;hud.follow=false;flight.reset();
                    auto& camera=display.map.camera();
                    wheel_target=camera.zoom();
                    camera.drag(cursor,now);
                    cursor=now;
                }
            }
            return 0;
        case WM_LBUTTONUP:
            if (dragging) {
                dragging=false;ReleaseCapture();
                if (!moved) {
                    const auto p=client(GET_X_LPARAM(pos),GET_Y_LPARAM(pos));
                    select(p.x,p.y);
                }
            }
            return 0;
        case WM_CAPTURECHANGED:dragging=false;return 0;
        default:return DefWindowProcW(hwnd,code,key,pos);
        }
    }

    // Exercise the same event handlers as the live UI. The only inputs
    // affecting the simulation come from the recorded external log.
    void click(POINT at) const {
        const auto p=native(at.x,at.y);
        const auto pos=MAKELPARAM(p.x,p.y);
        SendMessageW(hwnd,WM_LBUTTONDOWN,MK_LBUTTON,pos);
        SendMessageW(hwnd,WM_LBUTTONUP,0,pos);
    }
    void press(Action a) const {click(display.center(a));}
    void wheel_out() const {
        auto client_point=native(panel/2,screen_h/2);
        require(ClientToScreen(hwnd,&client_point)!=FALSE,"wheel pivot");
        SendMessageW(hwnd,WM_MOUSEWHEEL,MAKEWPARAM(0,static_cast<WORD>(-WHEEL_DELTA)),
                     MAKELPARAM(client_point.x,client_point.y));
    }
    void pan() const {
        const auto a=native(400,440),b=native(454,467);
        SendMessageW(hwnd,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(a.x,a.y));
        SendMessageW(hwnd,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(b.x,b.y));
        SendMessageW(hwnd,WM_LBUTTONUP,0,MAKELPARAM(b.x,b.y));
    }
    void capture(const char* filename) {display.png(args.review/filename);}
    void verify_window() {
        auto& camera=display.map.camera();
        if (stage==0) {
            if (stats.frames.size()<3) return;
            const auto m=display.map.marker(*frame,tracked);
            hud.selected=0;
            bool found=false;
            for (int y=m.y-15;y<=m.y && !found;++y) for (int x=m.x-5;x<=m.x+5;++x) {
                if (display.map.pick(x,y)==tracked) {
                    click({x*2+1,y*2+1});
                    if (hud.selected==tracked) {found=true;break;}
                }
            }
            require(found,"actual selection failed");
            press(Action::speed);press(Action::speed);
            require(hud.speed==4 && hud.paused,"speed control failed");
            stage=1;
        } else if (stage==1) {
            if (frame->now==6) capture("01-open.png");
            if (frame->now<8) {press(Action::single);return;}
            require(frame->now==8 && frame->main_open!=hud.closed,"wrong route state");
            capture(args.load.empty()?"02-street.png":"02-restored.png");
            paused=session->engine().freeze().bytes();
            write_snapshot(args.review/"S1.bin");
            wheel_out();
            stage=11;
        } else if (stage==11) {
            if (camera.zoom()<.4) return;
            const auto before=display.map.marker(*frame,tracked);
            pan();
            const auto after=display.map.marker(*frame,tracked);
            require(after.x>before.x+12 && after.y>before.y+5 && hud.paused,"pan/zoom control failed");
            press(Action::orbit);
            stage=2;
        } else if (stage==2) {
            if (flight) return;
            require(camera.zoom()>17. && hud.selected==tracked,"orbital zoom failed");
            capture("03-planet.png");
            press(Action::orbit);
            stage=3;
        } else if (stage==3) {
            if (flight) return;
            require(camera.zoom()==0 && hud.selected==tracked && session->engine().freeze().bytes()==paused,
                    "inspection changed the simulation");
            capture("04-return.png");
            press(Action::workbench);
            stage=4;
        } else if (stage==4) {
            capture("05-edit.png");
            press(Action::workbench);
            press(Action::follow);
            press(Action::play);
            require(!hud.paused && hud.follow,"follow control failed");
            stage=5;
        } else if (stage==5 && frame->now>=24) {
            capture("06-production.png");
            stage=6;
        } else if (stage==6 && frame->now==default_end) {
            press(Action::play);
            require(hud.paused && hud.selected==tracked,"pause after playback");
            stage=7;
        } else if (stage==7) {
            capture("07-finish.png");
            session->audit();
            expected(*frame,hud.closed);
            trace->close();
            trace.reset();
            session->engine().freeze().save(args.review/"window.bin");
            if (background.valid()) save_ms+=background.get();
            stats.save(args.review,frame->now,save_ms,load_ms,!args.load.empty());
            if (args.load.empty()) save_inputs(args.review/"recorded.txt",log);
            if (hud.closed && args.load.empty()) {
                press(Action::workbench);
                stage=8;
            } else done=true;
        } else if (stage==8) {
            // Additional branch after B. The A/B evidence is already closed.
            // Exercise actual button actions and record their input for CLI replay.
            press(Action::plus);
            press(Action::spawn);
            press(Action::supply);
            press(Action::add_road);
            press(Action::place);
            const auto p=camera.project(location({5.5,5.5})).pixel;
            click({static_cast<LONG>(2*p.x),static_cast<LONG>(2*p.y)});
            press(Action::single);
            require(frame->road(9) && !frame->road(9)->removed && !frame->supplies && frame->person(11) &&
                    frame->plots.size()==5 && frame->road(bridge)->link.passage.capacity==2,"edit controls failed");
            paused=session->engine().freeze().bytes();
            SendMessageW(hwnd,WM_KEYDOWN,VK_F5,0);
            stage=9;
        } else if (stage==9) {
            capture("08-edited.png");
            press(Action::retire);
            press(Action::erase_road);
            press(Action::supply);
            press(Action::single);
            require(frame->road(9)->removed && !frame->person(tracked) && frame->supplies,"undo path setup");
            SendMessageW(hwnd,WM_KEYDOWN,VK_F9,0);
            require(session->engine().freeze().bytes()==paused && frame->person(tracked) &&
                    !frame->road(9)->removed && !frame->supplies,"F5/F9 round trip");
            stage=10;
        } else if (stage==10) {
            capture("09-reloaded.png");
            press(Action::erase_road);
            press(Action::supply);
            press(Action::send);
            press(Action::single);
            require(frame->supplies && frame->road(9)->removed && frame->in_flight==1 &&
                    frame->person(11)->journey && frame->now==62,"new courier did not depart");
            session->audit();
            save_inputs(args.review/"edit-input.txt",log);
            session->engine().freeze().save(args.review/"edit.bin");
            done=true;
        }
    }

    void render() {
        const auto start=Clock::now();
        const double dt=std::clamp(ms(prev,start)*.001,0.,.1);
        prev=start;
        if (!hud.paused) {
            fraction+=3.0*hud.speed*dt;
            while (fraction>=1 && (!review() || session->now()<default_end)) {advance();fraction-=1;}
        }
        auto& camera=display.map.camera();
        if (flight) {
            const double t=ms(flight_start)/1650.;
            flight->sample(camera,t);
            if (t>=1.) flight.reset();
        } else if (hud.follow && !hud.away) {
            if (const auto* a=frame->surface.find(hud.selected))
                camera.focus(meridian::planet::Frame(a->direction));
        } else if (camera.zoom()!=wheel_target) {
            const auto gap=wheel_target-camera.zoom();
            camera.zoom_at(std::abs(gap)<.001?wheel_target:camera.zoom()+gap*(1.-std::exp(-14*dt)),pivot);
        }
        if (start>=notice_until) hud.notice.clear();
        display.render(*frame,hud,fraction);
        const auto dc=GetDC(hwnd);
        RECT client_area{};GetClientRect(hwnd,&client_area);
        stats.w=client_area.right;stats.h=client_area.bottom;
        stats.hz=GetDeviceCaps(dc,VREFRESH);
        display.present(dc,stats.w,stats.h);
        ReleaseDC(hwnd,dc);
        if (SUCCEEDED(DwmFlush())) ++stats.syncs;
        const auto finish=Clock::now();
        if (review()) {
            if (stats.prev==Time{}) stats.start=finish;
            else stats.frames.push_back(ms(stats.prev,finish));
            stats.prev=finish;
            stats.draw.push_back(ms(start,finish));
            stats.observations.push_back({frame->now,hud.selected,camera.zoom(),
                stats.pending==Time{}?0.:ms(stats.pending,finish),hud.paused});
            if (stats.pending!=Time{}) {
                stats.input.push_back(ms(stats.pending,finish));
                stats.pending={};
            }
            require(ms(stats.start)<45000,"window review timed out");
            verify_window();
        }
    }
};
LRESULT CALLBACK receive(HWND hwnd,UINT code,WPARAM key,LPARAM detail) noexcept {
    auto* app=reinterpret_cast<App*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if (code==WM_NCCREATE) {
        app=static_cast<App*>(reinterpret_cast<CREATESTRUCTW*>(detail)->lpCreateParams);
        app->hwnd=hwnd;
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(app));
    }
    if (!app) return DefWindowProcW(hwnd,code,key,detail);
    try {return app->message(code,key,detail);}
    catch (...) {app->error=std::current_exception();app->done=true;return 0;}
}
int run(HINSTANCE instance,const Options& args) {
    App app(args);
    WNDCLASSW cls{};
    cls.hInstance=instance;
    cls.lpszClassName=L"RivergateSDKExample";
    cls.lpfnWndProc=receive;
    cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    require(RegisterClassW(&cls)!=0,"cannot register window");
    RECT work{};
    require(SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0)!=FALSE,"no desktop");
    const double scale=std::min({1.,(work.right-work.left-28.)/screen_w,(work.bottom-work.top-58.)/screen_h});
    RECT r{0,0,static_cast<LONG>(screen_w*scale),static_cast<LONG>(screen_h*scale)};
    constexpr DWORD style=WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX;
    AdjustWindowRect(&r,style,FALSE);
    const auto window=CreateWindowExW(0,cls.lpszClassName,L"双岸粮运   ·   Rivergate     /     Meridian Runtime SDK",style,
        CW_USEDEFAULT,CW_USEDEFAULT,r.right-r.left,r.bottom-r.top,nullptr,nullptr,instance,&app);
    require(window!=nullptr,"Win32 window unavailable");
    ShowWindow(window,SW_SHOWNORMAL);
    auto next=Clock::now();
    while (!app.done) {
        MSG msg{};
        while (PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) {
            TranslateMessage(&msg);DispatchMessageW(&msg);
            if (app.done) break;
        }
        if (app.done) break;
        if (!app.review() && IsIconic(window)) {WaitMessage();continue;}
        app.render();
        next+=std::chrono::microseconds(16667);
        if (Clock::now()>next+std::chrono::milliseconds(35)) next=Clock::now();
        if (const auto left=ms(Clock::now(),next);left>1)
            MsgWaitForMultipleObjects(0,nullptr,FALSE,static_cast<DWORD>(left),QS_ALLINPUT);
    }
    DestroyWindow(window);
    if (app.error) std::rethrow_exception(app.error);
    if (app.background.valid()) static_cast<void>(app.background.get());
    if (!args.record.empty()) save_inputs(args.record,app.log);
    if (app.review()) {
        const auto last=args.closed && args.load.empty()?10:7;
        require(app.stage==last && std::filesystem::exists(args.review/"window.json"),"review interrupted");
    }
    return 0;
}
}
} // namespace river::ui
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int) {
    SetProcessDPIAware();
    const auto initialized=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    int result=1;
    river::ui::Options args;
    try {
        args=river::ui::parse();
        result=river::ui::run(instance,args);
    } catch (const std::exception& e) {
        if (!args.review.empty()) std::ofstream(args.review/"error.txt")<<e.what()<<'\n';
        else MessageBoxA(nullptr,e.what(),"Rivergate",MB_OK|MB_ICONERROR);
    }
    if (SUCCEEDED(initialized)) CoUninitialize();
    return result;
}
