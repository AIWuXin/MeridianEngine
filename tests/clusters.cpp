#include "check.hpp"
#include <meridian/clusters.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <random>
#include <stdexcept>

using namespace meridian::pixels;
int main() {
    Clusters items;
    THROWS_AS(std::logic_error,items.add(0,0,1));
    THROWS_AS(std::invalid_argument,items.begin(0,10));
    THROWS_AS(std::invalid_argument,items.begin(5,std::numeric_limits<double>::infinity()));
    THROWS_AS(std::length_error,items.reserve(UINT32_MAX));
    items.begin(20,10);
    CHECK(items.add(-10,-60,123)==0);
    CHECK(items.add(10,-60,88)==1);
    CHECK(items.add(0,-60,45)==0);
    CHECK(items.add(.1,-60,25)==1);
    CHECK(items.groups()[0].key==123 && items.groups()[0].count==2);
    THROWS_AS(std::invalid_argument,items.add(NAN,5,0));
    THROWS_AS(std::invalid_argument,items.add(10,1e19,1));
    CHECK(items.submitted()==4);
    std::mt19937 rng(34761);
    for (int pass=0;pass<3;++pass) {
        const double width=7+pass*4,height=15-pass*4;
        items.begin(width,height);
        std::vector<Cluster> truth;
        for (std::uint32_t i=0;i<4000;++i) {
            auto x=static_cast<double>(rng()%5000)/10-250;
            auto y=static_cast<double>(rng()%2600)/10-130;
            double best=2.;
            std::size_t target=truth.size();
            for (std::size_t k=0;k<truth.size();++k) {
                auto u=std::abs(x-truth[k].x),v=std::abs(y-truth[k].y);
                if (u>=width || v>=height) continue;
                u/=width; v/=height;
                auto d=u*u+v*v;
                if (d<best) {best=d;target=k;}
            }
            if (target==truth.size()) truth.push_back({x,y,i,1});
            else ++truth[target].count;
            CHECK(items.add(x,y,i)==target);
            if (i==110) items.reserve(320);
        }
        CHECK(items.submitted()==4000 && std::ranges::equal(items.groups(),truth));
    }
    items.begin(.1,.2);
    for (unsigned i=0;i<100000;++i) CHECK(items.add(5,7,i)==0);
    CHECK(items.groups().size()==1 && items.groups()[0].count==100000);

    Clusters view;
    THROWS_AS(std::invalid_argument,view.begin_view(1,1,32,32,-1));
    THROWS_AS(std::invalid_argument,view.begin_view(0,1,32,32));
    CHECK(!view.begin_view(1,1,8000,4000) && !view.using_grid());
    CHECK(!view.begin_view(1,1,0,30) && view.add(40,60,10)==0);
    CHECK(!view.begin_view(1e-300,.1,100,1));
    CHECK(view.begin_view(20,20,40,20,20));
    CHECK(view.add(20,20,10)==0 && view.add(0,20,11)==1);
    CHECK(view.add(10,20,12)==0); // lower id wins, even if visited last
    CHECK(view.add(-20,-20,13)==2 && view.add(60,40,14)==3);
    CHECK(view.using_grid() && view.add(1e6,-1e6,15)==4 && !view.using_grid());
    CHECK(view.add(10,20,16)==0 && view.groups()[0].count==3);
    for (unsigned pass=0;pass<24;++pass) {
        const double dx=5.1+(rng()%51)/10.,dy=3.8+(rng()%78)/10.;
        items.begin(dx,dy);
        CHECK(view.begin_view(dx,dy,3840,2160,15.75));
        for (std::uint32_t i=0;i<40000;++i) {
            auto x=static_cast<double>(rng()%38701)/10.-15.;
            auto y=static_cast<double>(rng()%21901)/10.-15.;
            if (pass%2) {x*=.12;y*=.08;}
            if (i%211==1) {x=100;y=100;}
            if (i==31000 && pass%3==0) x=-500;
            if (i==333) view.reserve(2048);
            CHECK(view.add(x,y,i)==items.add(x,y,i));
        }
        CHECK(view.using_grid()==(pass%3!=0));
        CHECK(view.submitted()==40000 && std::ranges::equal(items.groups(),view.groups()));
    }
}
