#pragma once
#include "rules.hpp"
#include <meridian/entities.hpp>
#include <meridian/meters.hpp>
#include <meridian/road_network.hpp>
#include <meridian/runtime.hpp>
#include <meridian/site_grid.hpp>
#include <meridian/surface_index.hpp>
#include <array>
#include <deque>
#include <string_view>

namespace river {
using U=std::uint32_t;
using Id=std::uint64_t;
using meridian::Tick;
using meridian::planet::Vec;
inline constexpr U domain=701,world_key=1,signal_key=2;
inline constexpr Id granary=1,oven=2,mill=3,market=4,tracked=5,bridge=2;
inline constexpr double radius=6'200'000;
inline constexpr Tick default_end=60;
struct Cell {double x,y;};
inline constexpr std::array<Cell,8> nodes{{
    {-8,0},{-3,0},{3,0},{8,0},{-3,-6},{3,-6},{-8,5},{8,-5}
}};
Vec location(Cell p);
Cell position(const meridian::Journey& j,const meridian::Link* link,Tick now,double fraction=0);
enum Kind : U {grain_store=1,bakery,windmill,quay,courier,shed};
enum Field : U {cargo=1,delivered,finished};
enum Relation : U {supplies=1,employs};
enum Wallet : U {west_grain,east_grain,used_grain,flour_source,bread_rack,sold_bread,wood_stack,used_wood};
enum class Op : U {dispatch=1,capacity,road,erase_road,spawn,retire,supply,place,remove,buy,move};
std::string_view name(Op op);
struct Input {
    Tick tick{};
    U sequence{};
    Op op{};
    std::vector<U> args;
    [[nodiscard]] std::string line() const;
    [[nodiscard]] meridian::Command command() const;
};
std::vector<Input> read_inputs(const std::filesystem::path& path);
void save_inputs(const std::filesystem::path& path,std::span<const Input> records);
enum class Topic : U {command,roads,entities,supply,transit,ledger,production};
enum class Reason : U {
    submitted,opened,closed,added,removed,capacity,invalid,occupied,in_use,missing,no_supply,
    connected,disconnected,created,retired,migrated,reserved,shipped,queued,blocked,admitted,
    arrived,received,started,completed,sold,insufficient,full,overflow,duplicate,placed
};
std::string_view name(Topic value);
std::string_view name(Reason value);
// step is the decision interval. at is the effective logical instant.
// first and second hold event-specific integers, e.g. a road and its exit.
struct Fact {
    Tick step,at;
    Topic topic;
    Reason reason;
    Id object,first,second;
    bool operator==(const Fact&) const=default;
};
struct Person {
    Id id{};
    Cell location{};
    U group{};
    bool done{},arrived{};
    std::optional<meridian::Journey> journey;
};
struct RoadView {
    Id id;
    meridian::Link link;
    bool removed;
    Id queue;
};
struct View {
    Tick now{};
    Id seed{},signal{},road_version{},actor_version{},surface_version{};
    Id west{},east{},bread{},wood{},sold{},active{},progress{},waiting{},in_flight{};
    bool supplies{},main_open{};
    meridian::EntityView actors;
    meridian::planet::SurfaceIndex surface;
    std::vector<meridian::Plot> plots;
    std::vector<RoadView> roads;
    std::vector<Person> people;
    std::vector<Fact> facts;
    std::vector<Input> applied;
    explicit View(meridian::EntityView entities):actors(std::move(entities)) {}
    [[nodiscard]] const Person* person(Id id) const noexcept;
    [[nodiscard]] const RoadView* road(Id id) const noexcept;
};
struct Settings {
    Id seed=464384013;
    U lanes=4;
    bool profile=false,jitter=false,reverse=false;
    U grain=2;
};

// A small application-owned aggregate provides one validation and restore
// boundary for ownership, geometry, traffic, inventory and workshop progress.
struct State {
    Id seed;
    meridian::Entities actors{domain,2};
    meridian::SiteGrid land;
    meridian::RoadNetwork roads;
    meridian::Ledger stock;
    meridian::Meters timer;
    std::deque<Id> waiting;
    Id active{},ticket{};
    std::vector<Fact> facts;
    // Rebuilt display data and single-step scratch are not archived.
    std::vector<Input> applied;
    meridian::planet::SurfaceIndex surface;
    std::vector<meridian::Arrival> arrivals;
    std::vector<meridian::RoadResult> edits;
    U serial{};
    explicit State(Id value);
    [[nodiscard]] View view() const;
    [[nodiscard]] bool valid() const;
    void update_index(bool reset=false);
    void inputs(const meridian::StepView& step);
    void travel(const meridian::StepView& step);
    void produce(const meridian::StepView& step);
    void write(meridian::ArchiveWriter& w,U& tag) const;
    static State read(meridian::ArchiveReader& r,U& tag,U revision);
private:
    [[nodiscard]] meridian::Entity key(Id id) const;
    void fact(const meridian::StepView&,Tick,Topic,Reason,Id,Id=0,Id=0);
    meridian::Receipt book(Tick,meridian::Operation,Id ticket_id=0,std::span<const meridian::Transfer> legs={});
    void run_command(const meridian::StepView&,Op,std::span<const U>);
    void send(const meridian::StepView&,U count);
};
class Session {
    meridian::Runtime engine_;
public:
    explicit Session(Settings settings={});
    [[nodiscard]] meridian::Runtime& engine() {return engine_;}
    [[nodiscard]] const meridian::Runtime& engine() const {return engine_;}
    [[nodiscard]] Tick now() const {return engine_.now();}
    [[nodiscard]] View view() const;
    [[nodiscard]] bool submit(std::span<const Input> batch);
    void load(const std::filesystem::path& path);
    void audit() const;
};
void require(bool ok,const char* message);
} // namespace river
