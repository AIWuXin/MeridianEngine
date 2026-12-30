#include "check.hpp"
#include <meridian/journal.hpp>
#include <meridian/loader.hpp>
#include <meridian/scheduled.hpp>
#include <chrono>
#include <filesystem>
#include <memory>
#include <thread>

using namespace meridian;
namespace {
// A last-release callback. The main thread does not call join/advance until
// it has verified destruction on the executing worker.
struct RetireTrace {
    std::thread::id run,freed;
    std::shared_ptr<int> token() {
        return std::shared_ptr<int>(new int(42),[this](int* p){
            freed=std::this_thread::get_id();
            delete p;
        });
    }
    template<class Task>
    void check(const Task& task) const {
        using namespace std::chrono_literals;
        const auto limit=std::chrono::steady_clock::now()+30s;
        while (!task.ready() && std::chrono::steady_clock::now()<limit)
            std::this_thread::sleep_for(1ms);
        CHECK(task.ready() && task.pending());
        CHECK(run!=std::thread::id{} && run!=std::this_thread::get_id() && freed==run);
    }
};
}

int main() {
    const auto path=std::filesystem::current_path()/"retirement-test.bin";
    CHECK(!std::filesystem::exists(path));
    for (bool fail:{false,true}) {
        RetireTrace write;
        AsyncSaver saver;
        CHECK(saver.submit(path,{1,99,17},[&write,alive=write.token(),fail](ArchiveWriter&){
            CHECK(*alive==42);
            write.run=std::this_thread::get_id();
            if (fail) throw std::runtime_error("cancel write");
        }));
        write.check(saver);
        if (fail) THROWS_AS(std::runtime_error,saver.join());
        else CHECK(saver.join().info.tick==17);

        RetireTrace read;
        AsyncLoader<int> loader;
        CHECK(loader.submit(path,{},[&read,alive=read.token(),fail](ArchiveReader&){
            read.run=std::this_thread::get_id();
            if (fail) throw std::runtime_error("cancel read");
            return *alive;
        }));
        read.check(loader);
        if (fail) THROWS_AS(std::runtime_error,loader.join());
        else CHECK(loader.join().value==42);

        RetireTrace work;
        ScheduledTask<int> job(0,7,[&work,alive=work.token(),fail](WorkPermit&){
            work.run=std::this_thread::get_id();
            if (fail) throw std::runtime_error("cancel task");
            return *alive;
        });
        work.check(job);
        if (fail) THROWS_AS(std::runtime_error,job.advance(7));
        else CHECK(job.advance(7)==42);
    }
    CHECK(std::filesystem::remove(path));
}
