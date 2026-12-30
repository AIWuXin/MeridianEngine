#pragma once

#include <meridian/event_order.hpp>
#include <meridian/cow_block.hpp>
#include <meridian/time.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace meridian {

using AccountId=std::uint32_t;
using TicketId=std::uint64_t;
using Quantity=std::uint64_t;
inline constexpr AccountId no_account=UINT32_MAX;
inline constexpr TicketId no_ticket=0;
inline constexpr std::uint32_t max_legs=16;

// Units, account owners, and the meaning of a token belong to the caller.
// Issuance is fixed at creation. Model external sources and sinks explicitly.
struct Account {
    std::uint32_t token;
    Quantity stock;
    Quantity capacity=UINT64_MAX;
    bool operator==(const Account&) const = default;
};
struct Balance {
    Account account;
    Quantity held{}, inbound{};
    Quantity available() const noexcept { return account.stock-held; }
    Quantity space() const noexcept { return account.capacity-account.stock-inbound; }
    bool operator==(const Balance&) const = default;
};
struct Transfer {
    AccountId from,to;
    Quantity amount;
    bool operator==(const Transfer&) const = default;
};
struct Issuance {
    std::uint32_t token;
    Quantity amount;
    bool operator==(const Issuance&) const = default;
};

enum class Operation : std::uint8_t { reserve, send, receive, cancel, settle };
struct Instruction {
    Operation op;
    TicketId ticket{};    // Required for send, receive and cancel.
    Range legs{};         // Half-open span for reserve and settle only.
};
enum class Result : std::uint8_t {
    accepted, invalid, wrong_token, insufficient, full, overflow, missing, wrong_stage, exhausted
};
struct Receipt {
    Event key;
    Result result;
    TicketId ticket;
    AccountId account=no_account;
    Quantity required{}, available{};
    bool accepted() const noexcept { return result==Result::accepted; }
    bool operator==(const Receipt&) const = default;
};
struct Booking {
    TicketId id;
    Event origin;
    std::optional<Event> sent;
    std::vector<Transfer> legs;
    bool operator==(const Booking&) const = default;
};
struct LedgerState {
    std::optional<Event> cursor;
    TicketId next=1;
    std::vector<Account> accounts;
    std::vector<Issuance> issued;
    std::vector<Booking> open;  // Canonical by ticket id on export.
    bool operator==(const LedgerState&) const = default;
};

// Single writer. A batch maps event.payload to instructions, and reserves
// or moves all legs of each instruction atomically in canonical event order.
// Rejected economic decisions also advance the cursor. A malformed batch
// (duplicate/past keys or invalid indices) throws before any decision.
class Ledger {
    struct Page {
        CowBlock<std::array<Booking,64>> records;
        std::uint64_t live{};
    };
public:
    explicit Ledger(std::vector<Account> accounts={});
    ~Ledger();
    Ledger(Ledger&&) noexcept;
    Ledger& operator=(Ledger&&) noexcept;
    Ledger(const Ledger&)=delete;
    Ledger& operator=(const Ledger&)=delete;
    // Optional high-water hint for the open booking table and id index.
    // Does not preallocate individual legs or impose a limit. Retained on
    // restore, not serialized. May invalidate borrowed booking pointers.
    void reserve_capacity(std::size_t bookings);
    [[nodiscard]] Balance balance(AccountId id) const;
    [[nodiscard]] std::size_t accounts() const noexcept;
    [[nodiscard]] std::size_t outstanding() const noexcept;
    [[nodiscard]] std::span<const Issuance> issued() const noexcept;
    [[nodiscard]] const Booking* find(TicketId ticket) const noexcept;
    [[nodiscard]] std::optional<Event> cursor() const noexcept;
    // Returned receipts are valid up to the next apply/restore. Pointers to
    // open bookings are also borrowed and must not outlive a mutation.
    [[nodiscard]] std::span<const Receipt> apply(std::span<const Event> events,
        std::span<const Instruction> instructions,std::span<const Transfer> transfers={});
    // A detached capture. Copy account balances and retain live booking
    // pages at the barrier. Expansion and sorting can run on a reader.
    // Retiring a ticket clears a private bit, leaving frozen records intact.
    class Frozen {
        friend class Ledger;
        LedgerState base_;
        std::vector<Page> pages_;
        std::size_t open_{};
    public:
        [[nodiscard]] LedgerState snapshot() const;
        // Reset to an empty capture and retire borrowed pages. Retains
        // directory capacity. Only after this handle's readers have exited.
        void clear() noexcept;
        [[nodiscard]] std::size_t pages() const noexcept {return pages_.size();}
        [[nodiscard]] std::size_t outstanding() const noexcept {return open_;}
    };
    [[nodiscard]] Frozen freeze() const;
    // Recycle capacity only after all readers of the old image have finished.
    // A failed allocation may leave destination incomplete, never the source.
    void freeze_into(Frozen& destination) const;
    [[nodiscard]] LedgerState snapshot() const;
    [[nodiscard]] bool restore(LedgerState state);
    [[nodiscard]] bool audit() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace meridian
