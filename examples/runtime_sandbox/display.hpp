#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "art.hpp"
#include <map>

namespace river::ui {
constexpr int screen_w=1440,screen_h=840,panel=art::width*2;
enum class Action {
    none,play,single,speed,follow,orbit,reset,branch_a,branch_b,change,workbench,minus,plus,
    spawn,retire,supply,send,add_road,erase_road,place,remove,save,load
};
struct Button {Action action;RECT box;};
struct HUD {
    Id selected=tracked;
    U speed=1;
    bool paused=true,follow=false,away=false,edit=false,closed=true,placing=false;
    std::wstring notice;
    std::deque<Fact> log;
};
struct Screen {
    art::Map map;
    Screen();
    ~Screen();
    Screen(const Screen&)=delete;
    Screen& operator=(const Screen&)=delete;
    void render(const View& v,const HUD& hud,double fraction);
    void present(HDC target,int w,int h);
    void png(const std::filesystem::path& path);
    [[nodiscard]] Action hit(int x,int y) const;
    [[nodiscard]] POINT center(Action action) const;
private:
    HDC dc_{};
    HBITMAP bitmap_{};
    HGDIOBJ old_{};
    std::map<int,HFONT> fonts_;
    art::Color* data_{};
    std::vector<Button> buttons_;
    void fill(int x,int y,int w,int h,art::Color color);
    void text(int x,int y,int w,int height,const std::wstring& label,int size,art::Color color,
              bool bold=false,bool centered=false);
    void button(int x,int y,int w,int h,const std::wstring& title,Action action,bool on=false);
    void sidebar(const View& v,const HUD& hud);
};
} // namespace river::ui
