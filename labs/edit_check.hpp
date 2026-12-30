#pragma once
#include "scene.hpp"
#include <sstream>

namespace lab::edit_check {
// Use a real empty lot and a visible sprite, so both GPU experiments and
// hidden-window tests exercise pointer mapping and alpha-aware selection.
inline Point vacant(Scene& scene) {
    auto* site=scene.worksite();
    require(site!=nullptr,"worksite unavailable");
    const auto middle=scene.camera.center();
    double score=1e30;
    Point result{};
    for (int y=-site->extent-7;y<=site->extent+7;++y)
        for (int x=-site->extent-7;x<=site->extent+7;++x) {
            const auto w=Village::footprint(scene.editor.style);
            const auto point=Village::cell.anchor(site->frame,scene.camera.radius(),{x,y},w,w);
            auto proj=scene.camera.project(point);
            const auto p=proj.pixel;
            if (!proj.visible || p.x<48 || p.x>middle.x*2-48 || p.y<78 || p.y>middle.y*2-35) continue;
            const double d=std::hypot(p.x-middle.x,p.y-middle.y);
            if (d>=score) continue;
            auto edit=site->proposal(scene.camera,p,scene.editor.style,scene.editor.moving);
            if (edit && site->preview(*edit).accepted() &&
                (!edit->before || edit->before!=edit->after)) {
                result=p;
                score=d;
            }
        }
    require(score<1e29,"cannot locate vacant land");
    return result;
}

inline Point hit(Scene& scene,Point center,unsigned id) {
    for (int y=0;y<50;++y) for (int x=-10;x<=10;++x) {
        const auto pixel=center+Point{static_cast<double>(x),-static_cast<double>(y)};
        if (scene.object_at(pixel)==id) return pixel;
    }
    throw std::runtime_error("no visible portion of edited building");
}
inline std::string save(const VillageCache& cache,unsigned site) {
    std::ostringstream bytes;
    ArchiveWriter output(bytes,VillageCache::schema);
    cache.write(output,site);
    output.finish();
    return bytes.str();
}
inline unsigned restore(const Scene& scene,VillageCache& cache,const std::string& bytes) {
    std::istringstream input(bytes);
    ArchiveReader reader(input,VillageCache::limits);
    return cache.read(reader,scene.art,scene.ports);
}
} // namespace lab::edit_check
