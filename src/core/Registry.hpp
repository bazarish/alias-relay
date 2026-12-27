// Bazarish project (c) 2026
#pragma once

#include "Db.hpp"
#include "bazarish/RegistryTypes.hpp"

#include "bazarish/MerkleLog.hpp"
#include "bazarish/SparseMerkle.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <shared_mutex>
#include <stdexcept>
#include <string>
#include <vector>

namespace bazarish::registry {

inline constexpr std::size_t kMaxUpdateBytes = 256 * 1024 * 1024;

class Refused : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

struct DenomKeyState {
    DenomKeyBody body;
    bool stopped = false;
    RootSigned doc;
};

class Transition;

struct ProvenItem {
    std::optional<SignedHead> head;
    SparseProof proof;
    std::optional<Bytes> item;
};

class Registry {
public:
    Registry(const std::filesystem::path& file, OwnerKey root);
    ~Registry();
    Registry(const Registry&) = delete;
    Registry& operator=(const Registry&) = delete;

    const OwnerKey& root() const;
    std::optional<SignedHead> signedHead() const;
    Head head() const;
    std::vector<Bytes> entries(std::uint64_t from, std::uint64_t count) const;
    std::vector<Bytes> consistency(std::uint64_t first, std::uint64_t second) const;
    std::vector<Bytes> inclusion(std::uint64_t index, std::uint64_t size) const;
    std::optional<Bytes> leafBytes(const SlotRef& slot) const;
    SparseProof slotProof(const SlotRef& slot) const;
    std::optional<Bytes> cellBytes(const Bytes& cellId) const;
    SparseProof cellProof(const Bytes& cellId) const;
    ProvenItem provenSlot(const SlotRef& slot) const;
    ProvenItem provenCell(const Bytes& cellId) const;
    std::size_t slotCount() const;
    std::size_t activeSlotCount(std::uint64_t now) const;
    std::size_t cellCount() const;
    std::vector<DenomKeyState> denomKeys() const;
    PriceTable pricesAt(std::uint64_t headSeq) const;
    std::uint64_t rulesAt(std::uint64_t headSeq) const;
    std::vector<Bytes> leavesSince(std::uint64_t headSeq) const;
    std::vector<Bytes> cellsSince(std::uint64_t headSeq) const;
    // Everything a mirror at `headSeq` lacks; nothing when that head is not one of ours.
    std::optional<Update> updateSince(std::uint64_t headSeq) const;
    std::optional<std::uint64_t> masterContact() const;
    void noteMasterContact(std::uint64_t at);

    void apply(const Update& update, std::uint64_t now);
    std::unique_ptr<Transition> begin(std::uint64_t now, std::uint64_t headSeq);

private:
    friend class Transition;

    void load();
    std::optional<Leaf> storedLeaf(const Bytes& key) const;
    std::optional<Cell> storedCell(const Bytes& cellId) const;

    Db db_;
    OwnerKey root_;
    MerkleLog log_;
    SparseTree slots_;
    SparseTree cells_;
    std::optional<SignedHead> signedHead_;
    Head head_;
    std::map<std::string, DenomKeyState> denomKeys_;
    std::map<std::uint64_t, RulesBody> rules_;
    mutable std::shared_mutex mutex_;
    // A proof fills the trees' caches, so two readers must not build one at once.
    mutable std::mutex treeMutex_;
};

class Transition {
public:
    Transition(Registry& registry, std::uint64_t time, std::uint64_t earliestChange, std::uint64_t headSeq,
        std::uint64_t clock);
    ~Transition();
    Transition(const Transition&) = delete;
    Transition& operator=(const Transition&) = delete;

    std::uint64_t now() const;
    std::uint64_t headSeq() const;
    const Head& previous() const;
    std::optional<Leaf> leaf(const SlotRef& slot) const;
    std::optional<Cell> cell(const Bytes& cellId) const;
    std::optional<DenomKeyState> denomKey(const Bytes& keyId) const;
    PriceTable prices() const;

    std::uint64_t addEntry(const Bytes& encoded);
    std::uint64_t addEntry(const Entry& entry);
    void putLeaf(const Leaf& leaf);
    void putCell(const Cell& cell);

    Head draft(std::uint64_t epoch, std::uint64_t time);
    Update update(const SignedHead& head) const;
    void commit(const SignedHead& head);

private:
    void checkEntry(const Entry& entry, std::uint64_t index);
    void computeRoots(std::uint64_t time);
    void checkHead(const SignedHead& signedHead, const Head& head) const;
    void undo();

    Registry& registry_;
    std::unique_lock<std::shared_mutex> lock_;
    std::uint64_t time_;
    std::uint64_t earliestChange_;
    std::uint64_t clock_;
    std::uint64_t headSeq_;
    std::uint64_t logSizeBefore_;
    std::vector<Bytes> entries_;
    std::vector<std::uint64_t> entryTimes_;
    std::map<std::string, Leaf> leaves_;
    std::map<std::string, Cell> cells_;
    std::set<std::string> cellsGone_;
    std::map<std::string, DenomKeyState> denomKeys_;
    std::map<std::uint64_t, RulesBody> rules_;
    std::optional<std::uint64_t> rootsTime_;
    std::map<std::string, std::optional<Bytes>> slotUndo_;
    std::map<std::string, std::optional<Bytes>> cellUndo_;
    bool committed_ = false;
};

}  // namespace bazarish::registry
