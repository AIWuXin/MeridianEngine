#pragma once
#include "scenario.hpp"
#include <meridian/journal.hpp>
#include <meridian/loader.hpp>
#include <atomic>
#include <mutex>

namespace lab {
struct SessionData {
    std::unique_ptr<Scenario> world;
    bool closure=true;
    LinkId crossed=no_link;
    static constexpr U32 days=BridgePlan::max_days,cities=4;
    static constexpr U32 metadata=0x70000001;
    static void write(ArchiveWriter& out,const Scenario::Frozen& snapshot,bool closed,LinkId edge) {
        snapshot.save(out);
        out.begin({metadata,1,8});
        out.integer(static_cast<U32>(closed));
        out.integer(edge);
        out.end();
    }
    static SessionData read(ArchiveReader& in,U32 rows,bool work=false,bool local=false,bool basins=false,
                            bool expanded=false) {
        const auto profile=Scenario::schema+(rows==geo::count*1000?3u:2u)+
            (work?Scenario::with_jobs:0u)+(local?Scenario::with_local:0u)+
            (basins?Scenario::with_basins:0u)+(expanded?Scenario::with_capital:0u);
        require((in.info().schema&~Scenario::with_plan)==profile && in.info().tick && rows<=30'000'000,
            "not a live scenario");
        auto next=Scenario::read_records(in,rows);
        require(next->population.rows.size()==rows && next->cities.size()==cities &&
                next->districts && in.expect(metadata).bytes==8,"wrong live profile");
        const auto closed=in.integer<U32>(),edge=in.integer<LinkId>();
        in.end();
        require(closed<=1 && (edge==no_link || (!expanded && (edge==0 || edge==2 || edge==4))),
            "bad crossing metadata");
        // Only the configured replay schedule may be resumed by this host.
        const auto now=next->calendar.now();
        const auto mask=closed?BridgePlan::all(cities):expanded?BridgePlan::all(cities)-1:0u;
        const bool legacy=!(in.info().schema&Scenario::with_plan);
        if (legacy) {
            // Validate all still pending legacy keys before compacting them.
            // Keep the original end date and the original issued inventory.
            BridgePlan original{BridgePlan::legacy_days,mask};
            require(original.matches(next->calendar,cities,true),"legacy schedule mismatch");
            original.reset(next->calendar,cities);
            next->plan=original;
        } else {
            require((next->plan.days==days || next->plan.days==BridgePlan::legacy_days) &&
                    next->plan.mask==mask,"schedule mismatch");
        }
        const auto phase=(now-1)%Crossing::cycle;
        for (const auto& c:next->cities) {
            const bool blocked=(closed || (expanded && !c.back)) && phase>=Crossing::close_at &&
                (!c.back || phase<Crossing::reopen_at);
            require(c.blocked()==blocked,"wrong active link state");
        }
        return {std::move(next),closed!=0,edge};
    }
};

enum class FileStage { idle, saving, loading, saved, loaded, save_error, load_error };
struct FileState {
    FileStage stage=FileStage::idle;
    Tick tick=0;
    U64 revision=0;
    U64 written=0;
    bool busy() const noexcept { return stage==FileStage::saving || stage==FileStage::loading; }
};

// The UI only submits a command and reads status. Capturing, joining and
// exchanging state run between logical steps on the simulation thread.
class WorldFiles {
    mutable std::mutex guard_;
    FileState state_;
    std::optional<std::filesystem::path> path_;
    std::atomic<bool> requested_{false};
    // Declared before the saver, so a progress callback cannot outlive it.
    std::atomic<U64> written_{0};
    AsyncSaver saver_;
    AsyncLoader<SessionData> loader_;
    std::future<void> retiring_;
    void finish(FileStage stage,Tick at=0) {
        std::lock_guard lock(guard_);
        state_={stage,at,state_.revision+1};
        requested_.store(false);
    }
    void retire(std::unique_ptr<Scenario> old) noexcept {
        // Thread/resource exhaustion can fall back to synchronous destruction.
        try {
            retiring_=std::async(std::launch::async,[state=std::move(old)]() mutable { state.reset(); });
        } catch (...) {}
    }
public:
    bool busy() const noexcept { return requested_.load(); }
    FileState status() const {
        std::lock_guard lock(guard_);
        auto copy=state_;
        copy.written=written_.load(std::memory_order_relaxed);
        return copy;
    }
    bool submit(std::filesystem::path path,bool load) {
        std::lock_guard lock(guard_);
        if (state_.busy() || path.empty()) return false;
        path_=std::move(path);
        state_={load?FileStage::loading:FileStage::saving,0,state_.revision+1};
        written_.store(0,std::memory_order_relaxed);
        requested_.store(true);
        return true;
    }
    // Returns true on replacement only. Failed reads leave the old state live.
    template<class OnLoad>
    bool pump(SessionData& session,Executor* pool,OnLoad on_load) {
        using namespace std::chrono_literals;
        if (!busy()) return false;
        if (retiring_.valid() && retiring_.wait_for(0s)!=std::future_status::ready) return false;
        const bool reading=status().stage==FileStage::loading;
        try {
            if (saver_.pending()) {
                if (saver_.ready()) finish(FileStage::saved,saver_.join().info.tick);
                return false;
            }
            if (loader_.pending()) {
                if (!loader_.ready()) return false;
                auto restored=loader_.join();
                auto old=std::move(session.world);
                session=std::move(restored.value);
                retire(std::move(old));
                on_load(session.closure);
                finish(FileStage::loaded,restored.identity.info.tick);
                return true;
            }
            std::filesystem::path path;
            {
                std::lock_guard lock(guard_);
                require(path_.has_value(),"missing session command");
                path=std::move(*path_);
                path_.reset();
            }
            require(session.world && pool,"live population is not running");
            if (reading) {
                const auto n=session.world->population.rows.size();
                const bool work=static_cast<bool>(session.world->workshops);
                const bool local=static_cast<bool>(session.world->settlements);
                const bool basins=session.world->weighted();
                const bool expanded=static_cast<bool>(session.world->capital);
                require(loader_.submit(path,{4ULL<<30,256},[n,work,local,basins,expanded](ArchiveReader& in) {
                    return SessionData::read(in,n,work,local,basins,expanded);
                }),"loader occupied");
            } else {
                auto image=std::make_shared<const Scenario::Frozen>(session.world->snapshot(pool));
                WriteOptions options;
                options.packing=ArchivePacking::compact;
                options.progress=[this](U64 n){written_.store(n,std::memory_order_relaxed);};
                require(saver_.submit(path,image->header,
                    [image,closed=session.closure,bridge=session.crossed](ArchiveWriter& out) {
                        SessionData::write(out,*image,closed,bridge);
                    },std::move(options)),"writer occupied");
            }
        } catch (const std::exception&) {
            finish(reading?FileStage::load_error:FileStage::save_error);
        }
        return false;
    }
};
} // namespace lab
