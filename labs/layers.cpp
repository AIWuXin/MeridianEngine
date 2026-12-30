#include "metrics.hpp"
#include <meridian/surface_layer.hpp>
#include <meridian/time.hpp>
#include <array>

namespace {
using namespace lab;
using namespace meridian;
using namespace meridian::planet;
using U32=std::uint32_t;
using U64=std::uint64_t;
constexpr U32 bits=21,mask=(1u<<bits)-1;
constexpr U64 unit_leaves=U64{1}<<(2*(28-bits));
LayerWrite stamp(U32 i) {
    const auto key=draw(0xa433,i,0,0);
    // Multiplication by an odd constant permutes the x coordinates.
    const Cell c{static_cast<Face>(key%6),bits,(i*2654435761u)&mask,static_cast<U32>(key>>16)&mask};
    return {c,1+static_cast<U32>(key>>48)%15};
}
U64 count(const SurfaceLayer& data) {
    U64 n=0;
    for (U32 f=0;f<6;++f) n+=data.sample({static_cast<Face>(f),0,0,0}).marked;
    return n;
}
} // namespace

int main(int argc,char** argv) try {
    const auto total=argc>1?number(argv[1],1024,1u<<bits):1'000'000;
    const auto steps=argc>2?number(argv[2],1,4096):360;
    const auto lanes=argc>3?number(argv[3],1,256):32;
    std::cout<<"surface_cells="<<total<<" depth="<<bits<<" steps="<<steps<<" batch="<<lanes<<" seed=42035\n";
    Stopwatch create;
    std::vector<LayerWrite> seeds;
    seeds.reserve(total);
    for (U32 i=0;i<total;++i) seeds.push_back(stamp(i));
    Stopwatch build;
    const auto base=SurfaceLayer{}.painted(seeds);
    const auto ms=build.ms();
    require(base.runs()==total && count(base)==total*unit_leaves,"lost surface mark");
    std::cout<<"initial_build_ms="<<ms<<" initial_runs="<<base.runs()<<" initial_pages="<<base.pages()
        <<" layer_bytes="<<base.bytes()<<" setup_ms="<<create.ms()<<'\n';
    auto current=base;
    Samples change,raster,query;
    std::vector<LayerWrite> edits;
    std::vector<U32> reference;
    reference.reserve(total);
    for (auto item:seeds) reference.push_back(item.value);
    U64 shared=0,possible=0,checksum=0,changed=0;
    std::vector<LayerSample> image(64*64);
    for (U32 t=0;t<steps;++t) {
        edits.clear();
        for (U32 j=0;j<lanes;++j) {
            const auto id=(t*lanes+j)%total;
            auto op=seeds[id];
            op.value=reference[id]==16?1:16;
            reference[id]=op.value;
            edits.push_back(op);
        }
        Stopwatch timer;
        auto next=current.painted(edits);
        auto diff=next.changes_from(current);
        const auto reused=current.shared_pages(next);
        change.add(timer.ms());
        require(diff.ranges()==lanes && count(next)==total*unit_leaves,"bad layer coverage");
        shared+=reused;
        possible+=current.pages();
        changed+=diff.ranges();
        for (auto write:edits) {
            const auto c=write.cell;
            require(diff.intersects(c) && diff.intersects(c.parent()) &&
                next.uniform(c)==write.value && current.uniform(c)!=write.value,"edit mismatch");
        }
        current=std::move(next);
        auto cell=edits[0].cell;
        for (unsigned i=0;i<6;++i) cell=cell.parent();
        Stopwatch decode;
        current.raster(cell,6,image);
        raster.add(decode.ms());
        auto p=edits[0].cell;
        require(image[(p.y%64)*64+p.x%64]==LayerSample{unit_leaves,unit_leaves,edits[0].value,true},
            "raster lost point");
        Stopwatch points;
        for (U32 k=0;k<1024;++k) {
            const auto row=static_cast<U32>(draw(91,t,k,0)%total);
            auto value=current.at(seeds[row].cell.sample());
            require(value==reference[row],"wrong sample");
            checksum+=mix64((U64{row}<<32)+value);
        }
        query.add(points.ms());
    }
    change.print("layer_edit_and_diff");
    raster.print("layer_raster_64");
    query.print("layer_queries_1024");
    Stopwatch freeze;
    const auto saved=current.snapshot();
    const auto freeze_ms=freeze.ms();
    Stopwatch read;
    auto restored=SurfaceLayer::from_runs(saved);
    const auto read_ms=read.ms();
    require(!restored.changes_from(current).ranges() && restored.snapshot()==saved,
        "surface restoration");
    for (U32 i=0;i<total;++i)
        require(base.uniform(seeds[i].cell)==seeds[i].value &&
            restored.uniform(seeds[i].cell)==reference[i],"persistent overlay mismatch");
    auto previous=base;
    auto full=previous.painted(std::array{LayerWrite{{Face::nx,0,0,0},61}});
    require(full.uniform({Face::nx,0,0,0})==61u,"wide overwrite");
    auto hole=full.painted(std::array{LayerWrite{{Face::nx,1,1,0},0}});
    require(hole.sample({Face::nx,0,0,0}).marked==(U64{3}<<54),"coverage area changed");
    std::cout<<"edits="<<changed<<" shared_pages="<<shared<<" source_pages="<<possible
        <<" snapshot_ms="<<freeze_ms<<" restore_ms="<<read_ms
        <<" marked_leaves="<<count(current)<<" restored_runs="<<restored.runs()
        <<" original_intact=1 digest="<<checksum<<'\n';
    memory();
    std::cout<<"result=PASS\n";
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
