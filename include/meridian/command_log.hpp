#pragma once

#include <meridian/archive.hpp>
#include <meridian/event_order.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace meridian {

// event.payload is an application-defined operation or tag. arguments
// contain the resolved input, never pointers or transient screen positions.
struct Command {
    Event event;
    std::span<const std::uint32_t> arguments{};
};
struct CommandLimits {
    Tick ticks=10'000'000;
    std::uint32_t commands=1'000'000;
    std::uint64_t words=16'777'216;
    std::uint32_t per_command=65'536;
};

// Input only. Does not snapshot the world or define application semantics.
// One writer per version. Copies and branches share immutable pages.
// Commands and cursors borrow the owning version until its next mutation.
class CommandLog {
    struct Page;
    struct Run {
        std::uint32_t first;
        std::shared_ptr<const Page> data;
    };
    struct Builder;
    std::vector<Run> runs_;
    ArchiveId base_;
    Tick end_;
    std::uint64_t words_{};
    std::uint32_t count_{};
    void swap(CommandLog& rhs) noexcept;
    [[nodiscard]] CommandLog slice(ArchiveId begin,Tick until) const;
public:
    static constexpr std::uint32_t max_arguments=65'536;
    explicit CommandLog(ArchiveId verified) noexcept : base_(verified), end_(verified.info.tick) {}
    CommandLog(const CommandLog&)=default;
    CommandLog(CommandLog&& other) noexcept : CommandLog(other.base_) { swap(other); }
    CommandLog& operator=(CommandLog other) noexcept { swap(other); return *this; }

    [[nodiscard]] ArchiveId base() const noexcept { return base_; }
    [[nodiscard]] Tick end_tick() const noexcept { return end_; }
    [[nodiscard]] SaveInfo header() const noexcept { return {base_.info.schema,base_.info.content,end_}; }
    [[nodiscard]] std::uint32_t size() const noexcept { return count_; }
    [[nodiscard]] std::uint64_t words() const noexcept { return words_; }
    [[nodiscard]] std::size_t pages() const noexcept { return runs_.size(); }
    [[nodiscard]] Command at(std::uint32_t index) const &;
    Command at(std::uint32_t) const && = delete;

    // Canonicalize and copy an unordered batch in [end_tick(), until).
    // Rejected batches leave both log and input unchanged. Empty intervals
    // need no pages. The supplied executor is used only for key sorting.
    [[nodiscard]] bool append(Tick until,std::span<const Command> batch,Executor* workers=nullptr);

    // Keep [base.tick, until). Supply a different future with append().
    [[nodiscard]] CommandLog branch(Tick until) const;
    // Keep [checkpoint.tick, end). The caller MUST have verified that the
    // checkpoint belongs to this exact history. A time match is insufficient.
    [[nodiscard]] CommandLog after(ArchiveId checkpoint) const;

    class Cursor {
        friend class CommandLog;
        const CommandLog* source_;
        std::size_t page_,slot_;
        Tick until_;
        Cursor(const CommandLog& log,std::size_t page,std::size_t slot,Tick until) noexcept
            :source_(&log),page_(page),slot_(slot),until_(until) {}
    public:
        [[nodiscard]] std::optional<Command> next() noexcept;
    };
    // Seek once, then visit in canonical order. Both boundaries must be in
    // the recorded interval. Does not materialize an array of commands.
    [[nodiscard]] Cursor scan(Tick first,Tick until) const &;
    Cursor scan(Tick,Tick) const && = delete;

    // A self-contained input stream relative to a verified world archive.
    // write() writes its single chunk. The caller finishes the writer.
    // read() validates the entire container, including the footer and EOF.
    void write(ArchiveWriter& out) const;
    [[nodiscard]] static CommandLog read(ArchiveReader& in,ArchiveId expected,CommandLimits limits={});
};

} // namespace meridian
