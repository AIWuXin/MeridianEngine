#pragma once
#include "rivergate.hpp"
#include <meridian/pixels.hpp>

namespace river::art {
using Byte=std::uint8_t;
using Color=std::uint32_t;
struct Pos {int x,y;};
constexpr int width=560,height=420,base_span=105;
constexpr double orbit=17.43;
enum Tile : U {store,oven_house,mill_house,tower,annex,pine,oak,crate,skiff,cart,porter,flag,lit_oven,tiles};
struct Sheet {
    static constexpr U w=128,h=128;
    std::array<meridian::pixels::Palette,tiles> colors{};
    std::vector<Byte> indices;
    Sheet();
    meridian::pixels::AtlasView atlas() const {return {w*tiles,h,indices,colors};}
};

class Map {
    Sheet sheet_;
    meridian::pixels::Batch sprites_;
    meridian::Executor painter_{4}; // Disjoint display rows, never the simulation pool.
    std::vector<Color> land_,image_;
    meridian::planet::Camera camera_;
    bool valid_{};
    double zoom_{};
    Vec center_{},up_{};
    void background();
    void paint(const View&,double part,Id focus);
    void line(Pos a,Pos b,Color color,int weight=1);
    void dot(int x,int y,Color c);
    void street(const RoadView& road);
    void sprite(Pos point,Tile type,Id id=0,double scale=1,int layer=0);
    void blit(std::span<const meridian::pixels::Instance>);
public:
    Map();
    [[nodiscard]] meridian::planet::Camera& camera() {return camera_;}
    [[nodiscard]] const meridian::planet::Camera& camera() const {return camera_;}
    [[nodiscard]] Pos pixel(Cell location) const;
    [[nodiscard]] Pos marker(const View& view,Id id,double part=0) const;
    [[nodiscard]] U pick(int x,int y) const;
    [[nodiscard]] std::span<const Color> render(const View&,double part,Id focus);
};
} // namespace river::art
