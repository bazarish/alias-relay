// Bazarish project (c) 2026
#include "Registry.hpp"

#include "bazarish/BlindRsa.hpp"
#include "bazarish/Crypto.hpp"
#include "bazarish/RegistryCbor.hpp"

#include <algorithm>
#include <limits>
#include <utility>

namespace bazarish::registry {

namespace {

std::string keyOf(const Bytes& id)
{
    return std::string(id.begin(), id.end());
}

Bytes bytesOf(const std::string& key)
{
    return Bytes(key.begin(), key.end());
}

const char* const kSchema[] = {
    "CREATE TABLE IF NOT EXISTS entries (idx INTEGER PRIMARY KEY, body BLOB NOT NULL)",
    "CREATE TABLE IF NOT EXISTS leaves (slot BLOB PRIMARY KEY, body BLOB NOT NULL, changedAt INTEGER NOT NULL)",
    "CREATE INDEX IF NOT EXISTS leavesChanged ON leaves(changedAt)",
    "CREATE TABLE IF NOT EXISTS cells (cell BLOB PRIMARY KEY, body BLOB NOT NULL, changedAt INTEGER NOT NULL, "
    "writtenAt INTEGER NOT NULL)",
    "CREATE INDEX IF NOT EXISTS cellsChanged ON cells(changedAt)",
    "CREATE INDEX IF NOT EXISTS cellsWritten ON cells(writtenAt)",
    "CREATE TABLE IF NOT EXISTS heads (seq INTEGER PRIMARY KEY, logSize INTEGER NOT NULL)",
    "CREATE TABLE IF NOT EXISTS meta (name TEXT PRIMARY KEY, value BLOB NOT NULL)",
    "CREATE TABLE IF NOT EXISTS denom (keyId BLOB PRIMARY KEY, doc BLOB NOT NULL, stopped INTEGER NOT NULL)",
    "CREATE TABLE IF NOT EXISTS rules (version INTEGER PRIMARY KEY, body BLOB NOT NULL)",
};

constexpr char kHeadMeta[] = "head";
constexpr char kMasterContactMeta[] = "masterContact";

Head genesis()
{
    MerkleLog empty;
    return Head{kFirstRulesVersion, 0, 0, 0, 0, empty.root(0), SparseTree().root(), SparseTree().root()};
}

RulesBody firstRules()
{
    return RulesBody{kFirstRulesVersion, 0, kFirstPrices};
}

const RulesBody& rulesInForce(const std::map<std::uint64_t, RulesBody>& stored,
    const std::map<std::uint64_t, RulesBody>& added, const std::uint64_t headSeq, const RulesBody& first)
{
    const RulesBody* best = &first;
    for (const auto* const source : {&stored, &added}) {
        for (const auto& [version, body] : *source) {
            if (body.fromHeadSeq <= headSeq && version > best->version) {
                best = &body;
            }
        }
    }
    return *best;
}

std::uint64_t yearsBetween(const std::uint64_t from, const std::uint64_t to)
{
    if (to <= from || (to - from) % kYearSeconds != 0) {
        throw Refused("a term runs a whole number of years");
    }
    return (to - from) / kYearSeconds;
}

void requireRoot(const OwnerKey& root, const char* const domain, const RootSigned& doc)
{
    if (!verifyBody(root, domain, doc.body, doc.sig)) {
        throw Refused(std::string("not signed by the registry root: ") + domain);
    }
}

}  // namespace

Registry::Registry(const std::filesystem::path& file, OwnerKey root)
    : db_(file), root_(std::move(root)), head_(genesis())
{
    for (const char* const statement : kSchema) {
        db_.run(statement);
    }
    load();
}

Registry::~Registry() = default;

void Registry::load()
{
    {
        Statement statement(db_, "SELECT idx, body FROM entries ORDER BY idx");
        while (statement.step()) {
            if (statement.number(0) != log_.size()) {
                throw StorageError("registry store: the log has a gap");
            }
            log_.append(statement.blob(1));
        }
    }
    {
        Statement statement(db_, "SELECT slot, body FROM leaves");
        while (statement.step()) {
            const Bytes slot = statement.blob(0);
            slots_.set(slot, sparseLeafHash(slot, statement.blob(1)));
        }
    }
    {
        Statement statement(db_, "SELECT cell, body FROM cells");
        while (statement.step()) {
            const Bytes cell = statement.blob(0);
            cells_.set(cell, sparseLeafHash(cell, statement.blob(1)));
        }
    }
    {
        Statement statement(db_, "SELECT doc, stopped FROM denom");
        while (statement.step()) {
            const RootSigned doc = rootDocFromJson(parseCanonicalCbor(statement.blob(0)));
            DenomKeyBody body = decodeDenomKeyBody(doc.body);
            const std::string id = keyOf(body.keyId);
            denomKeys_[id] = DenomKeyState{std::move(body), statement.number(1) != 0, doc};
        }
    }
    {
        Statement statement(db_, "SELECT version, body FROM rules");
        while (statement.step()) {
            rules_[statement.number(0)] = decodeRulesBody(statement.blob(1));
        }
    }
    Statement statement(db_, "SELECT value FROM meta WHERE name = ?");
    statement.bind(1, std::string(kHeadMeta));
    if (statement.step()) {
        signedHead_ = decodeSignedHead(statement.blob(0));
        head_ = decodeHead(signedHead_->head);
    }
    if (head_.logSize != log_.size() || head_.logRoot != log_.root(log_.size()) || head_.stateRoot != slots_.root()
        || head_.cellRoot != cells_.root()) {
        throw StorageError("registry store: the stored state does not match its head");
    }
}

const OwnerKey& Registry::root() const
{
    return root_;
}

std::optional<SignedHead> Registry::signedHead() const
{
    const std::shared_lock lock(mutex_);
    return signedHead_;
}

Head Registry::head() const
{
    const std::shared_lock lock(mutex_);
    return head_;
}

std::vector<Bytes> Registry::entries(const std::uint64_t from, const std::uint64_t count) const
{
    const std::shared_lock lock(mutex_);
    std::vector<Bytes> out;
    Statement statement(db_, "SELECT body FROM entries WHERE idx >= ? AND idx < ? ORDER BY idx");
    statement.bind(1, from);
    statement.bind(2, from + std::min(count, head_.logSize - std::min(from, head_.logSize)));
    while (statement.step()) {
        out.push_back(statement.blob(0));
    }
    return out;
}

std::vector<Bytes> Registry::consistency(const std::uint64_t first, const std::uint64_t second) const
{
    const std::shared_lock lock(mutex_);
    if (second > head_.logSize) {
        throw Refused("no such log size here");
    }
    return log_.consistencyProof(first, second);
}

std::vector<Bytes> Registry::inclusion(const std::uint64_t index, const std::uint64_t size) const
{
    const std::shared_lock lock(mutex_);
    if (size > head_.logSize) {
        throw Refused("no such log size here");
    }
    return log_.inclusionProof(index, size);
}

std::optional<Leaf> Registry::storedLeaf(const Bytes& key) const
{
    Statement statement(db_, "SELECT body FROM leaves WHERE slot = ?");
    statement.bind(1, key);
    if (!statement.step()) {
        return std::nullopt;
    }
    return decodeLeaf(statement.blob(0));
}

std::optional<Cell> Registry::storedCell(const Bytes& cellId) const
{
    Statement statement(db_, "SELECT body FROM cells WHERE cell = ?");
    statement.bind(1, cellId);
    if (!statement.step()) {
        return std::nullopt;
    }
    return decodeCell(statement.blob(0));
}

std::optional<Bytes> Registry::leafBytes(const SlotRef& slot) const
{
    const std::shared_lock lock(mutex_);
    Statement statement(db_, "SELECT body FROM leaves WHERE slot = ?");
    statement.bind(1, slotKey(slot));
    if (!statement.step()) {
        return std::nullopt;
    }
    return statement.blob(0);
}

SparseProof Registry::slotProof(const SlotRef& slot) const
{
    const std::shared_lock lock(mutex_);
    const std::lock_guard treeLock(treeMutex_);
    return slots_.prove(slotKey(slot));
}

std::optional<Bytes> Registry::cellBytes(const Bytes& cellId) const
{
    const std::shared_lock lock(mutex_);
    Statement statement(db_, "SELECT body FROM cells WHERE cell = ?");
    statement.bind(1, cellId);
    if (!statement.step()) {
        return std::nullopt;
    }
    return statement.blob(0);
}

SparseProof Registry::cellProof(const Bytes& cellId) const
{
    const std::shared_lock lock(mutex_);
    const std::lock_guard treeLock(treeMutex_);
    return cells_.prove(cellId);
}

ProvenItem Registry::provenSlot(const SlotRef& slot) const
{
    const std::shared_lock lock(mutex_);
    const std::lock_guard treeLock(treeMutex_);
    const Bytes key = slotKey(slot);
    Statement statement(db_, "SELECT body FROM leaves WHERE slot = ?");
    statement.bind(1, key);
    return ProvenItem{signedHead_, slots_.prove(key),
        statement.step() ? std::optional<Bytes>(statement.blob(0)) : std::nullopt};
}

ProvenItem Registry::provenCell(const Bytes& cellId) const
{
    const std::shared_lock lock(mutex_);
    const std::lock_guard treeLock(treeMutex_);
    Statement statement(db_, "SELECT body FROM cells WHERE cell = ?");
    statement.bind(1, cellId);
    return ProvenItem{signedHead_, cells_.prove(cellId),
        statement.step() ? std::optional<Bytes>(statement.blob(0)) : std::nullopt};
}

std::size_t Registry::slotCount() const
{
    const std::shared_lock lock(mutex_);
    return slots_.size();
}

std::size_t Registry::activeSlotCount(const std::uint64_t now) const
{
    const std::shared_lock lock(mutex_);
    Statement statement(db_, "SELECT body FROM leaves");
    std::size_t active = 0;
    while (statement.step()) {
        if (slotState(decodeLeaf(statement.blob(0)), now) == SlotState::eActive) {
            ++active;
        }
    }
    return active;
}

std::size_t Registry::cellCount() const
{
    const std::shared_lock lock(mutex_);
    return cells_.size();
}

std::optional<std::uint64_t> Registry::masterContact() const
{
    const std::shared_lock lock(mutex_);
    Statement statement(db_, "SELECT value FROM meta WHERE name = ?");
    statement.bind(1, std::string(kMasterContactMeta));
    if (!statement.step()) {
        return std::nullopt;
    }
    return statement.number(0);
}

void Registry::noteMasterContact(const std::uint64_t at)
{
    const std::unique_lock lock(mutex_);
    Statement statement(db_, "INSERT OR REPLACE INTO meta (name, value) VALUES (?, ?)");
    statement.bind(1, std::string(kMasterContactMeta));
    statement.bind(2, at);
    statement.run();
}

std::vector<DenomKeyState> Registry::denomKeys() const
{
    const std::shared_lock lock(mutex_);
    std::vector<DenomKeyState> out;
    for (const auto& [id, state] : denomKeys_) {
        out.push_back(state);
    }
    return out;
}

PriceTable Registry::pricesAt(const std::uint64_t headSeq) const
{
    const std::shared_lock lock(mutex_);
    return rulesInForce(rules_, {}, headSeq, firstRules()).prices;
}

std::uint64_t Registry::rulesAt(const std::uint64_t headSeq) const
{
    const std::shared_lock lock(mutex_);
    return rulesInForce(rules_, {}, headSeq, firstRules()).version;
}

std::vector<Bytes> Registry::leavesSince(const std::uint64_t headSeq) const
{
    const std::shared_lock lock(mutex_);
    std::vector<Bytes> out;
    Statement statement(db_, "SELECT body FROM leaves WHERE changedAt > ? ORDER BY slot");
    statement.bind(1, headSeq);
    while (statement.step()) {
        out.push_back(statement.blob(0));
    }
    return out;
}

std::vector<Bytes> Registry::cellsSince(const std::uint64_t headSeq) const
{
    const std::shared_lock lock(mutex_);
    std::vector<Bytes> out;
    Statement statement(db_, "SELECT body FROM cells WHERE changedAt > ? ORDER BY cell");
    statement.bind(1, headSeq);
    while (statement.step()) {
        out.push_back(statement.blob(0));
    }
    return out;
}

std::optional<Update> Registry::updateSince(const std::uint64_t headSeq) const
{
    const std::shared_lock lock(mutex_);
    if (!signedHead_.has_value() || headSeq > head_.seq) {
        return std::nullopt;
    }
    std::uint64_t fromLogSize = 0;
    if (headSeq > 0) {
        Statement statement(db_, "SELECT logSize FROM heads WHERE seq = ?");
        statement.bind(1, headSeq);
        if (!statement.step()) {
            return std::nullopt;
        }
        fromLogSize = statement.number(0);
    }
    Update update{*signedHead_, fromLogSize, {}, {}, {}};
    {
        Statement statement(db_, "SELECT body FROM entries WHERE idx >= ? ORDER BY idx");
        statement.bind(1, fromLogSize);
        while (statement.step()) {
            update.entries.push_back(statement.blob(0));
        }
    }
    {
        Statement statement(db_, "SELECT body FROM leaves WHERE changedAt > ? ORDER BY slot");
        statement.bind(1, headSeq);
        while (statement.step()) {
            update.leaves.push_back(statement.blob(0));
        }
    }
    Statement statement(db_, "SELECT body FROM cells WHERE changedAt > ? ORDER BY cell");
    statement.bind(1, headSeq);
    while (statement.step()) {
        update.cells.push_back(statement.blob(0));
    }
    return update;
}

void Registry::apply(const Update& update, const std::uint64_t now)
{
    const Head next = decodeHead(update.head.head);
    const std::unique_ptr<Transition> transition = std::make_unique<Transition>(*this, next.time, head().time, next.seq, now);
    if (update.fromLogSize != transition->previous().logSize) {
        throw Refused("the update does not start where this log ends");
    }
    for (const Bytes& entry : update.entries) {
        transition->addEntry(entry);
    }
    for (const Bytes& leaf : update.leaves) {
        transition->putLeaf(decodeLeaf(leaf));
    }
    for (const Bytes& cell : update.cells) {
        transition->putCell(decodeCell(cell));
    }
    transition->commit(update.head);
}

std::unique_ptr<Transition> Registry::begin(const std::uint64_t now, const std::uint64_t headSeq)
{
    return std::make_unique<Transition>(*this, now, now, headSeq, now);
}

Transition::Transition(Registry& registry, const std::uint64_t time, const std::uint64_t earliestChange,
    const std::uint64_t headSeq, const std::uint64_t clock)
    : registry_(registry), lock_(registry.mutex_), time_(time), earliestChange_(earliestChange), clock_(clock),
      headSeq_(headSeq), logSizeBefore_(registry.log_.size())
{
    if (headSeq_ <= registry_.head_.seq) {
        throw Refused("a head follows the last one");
    }
}

Transition::~Transition()
{
    if (!committed_) {
        undo();
    }
}

void Transition::undo()
{
    registry_.log_.truncate(logSizeBefore_);
    for (const auto& [id, hash] : slotUndo_) {
        if (hash.has_value()) {
            registry_.slots_.set(bytesOf(id), *hash);
        } else {
            registry_.slots_.erase(bytesOf(id));
        }
    }
    for (const auto& [id, hash] : cellUndo_) {
        if (hash.has_value()) {
            registry_.cells_.set(bytesOf(id), *hash);
        } else {
            registry_.cells_.erase(bytesOf(id));
        }
    }
}

std::uint64_t Transition::now() const
{
    return time_;
}

std::uint64_t Transition::headSeq() const
{
    return headSeq_;
}

const Head& Transition::previous() const
{
    return registry_.head_;
}

std::optional<Leaf> Transition::leaf(const SlotRef& slot) const
{
    const Bytes key = slotKey(slot);
    if (const auto found = leaves_.find(keyOf(key)); found != leaves_.end()) {
        return found->second;
    }
    return registry_.storedLeaf(key);
}

std::optional<Cell> Transition::cell(const Bytes& cellId) const
{
    const std::string id = keyOf(cellId);
    if (const auto found = cells_.find(id); found != cells_.end()) {
        return found->second;
    }
    if (cellsGone_.contains(id)) {
        return std::nullopt;
    }
    return registry_.storedCell(cellId);
}

std::optional<DenomKeyState> Transition::denomKey(const Bytes& keyId) const
{
    const std::string id = keyOf(keyId);
    if (const auto found = denomKeys_.find(id); found != denomKeys_.end()) {
        return found->second;
    }
    if (const auto found = registry_.denomKeys_.find(id); found != registry_.denomKeys_.end()) {
        return found->second;
    }
    return std::nullopt;
}

PriceTable Transition::prices() const
{
    return rulesInForce(registry_.rules_, rules_, headSeq_, firstRules()).prices;
}

std::uint64_t Transition::addEntry(const Bytes& encoded)
{
    const Entry entry = decodeEntry(encoded);
    const std::uint64_t index = registry_.log_.size();
    checkEntry(entry, index);
    registry_.log_.append(encoded);
    entries_.push_back(encoded);
    entryTimes_.push_back(entry.at);
    return index;
}

std::uint64_t Transition::addEntry(const Entry& entry)
{
    return addEntry(encodeEntry(entry));
}

void Transition::checkEntry(const Entry& entry, const std::uint64_t index)
{
    if (rootsTime_.has_value()) {
        throw std::logic_error("an entry after the draft");
    }
    const std::uint64_t at = entry.at;
    if (const auto* const grant = std::get_if<Grant>(&entry.body)) {
        std::optional<Leaf> current = leaf(grant->slot);
        if (current.has_value()) {
            const SlotState state = slotState(*current, at);
            if (state != SlotState::eNever && state != SlotState::eFree) {
                throw Refused("the slot is taken");
            }
        }
        if (grant->priceUsd != priceOf(prices(), grant->slot.length)) {
            throw Refused("a grant pays the price in force");
        }
        if (yearsBetween(at, grant->expiresAt) > kMaxPrepaidYears) {
            throw Refused("paid too far ahead");
        }
        Leaf next = current.value_or(Leaf{grant->slot, 0, std::nullopt, std::nullopt, std::nullopt});
        next.term = Term{grant->owner, grant->priceUsd, grant->expiresAt, index};
        next.record.reset();
        next.offer.reset();
        leaves_[keyOf(slotKey(grant->slot))] = std::move(next);
        return;
    }
    if (const auto* const renew = std::get_if<Renew>(&entry.body)) {
        std::optional<Leaf> current = leaf(renew->slot);
        if (!current.has_value() || current->slot != renew->slot) {
            throw Refused("no such slot to renew");
        }
        const SlotState state = slotState(*current, at);
        if (state != SlotState::eActive && state != SlotState::eFrozen) {
            throw Refused("only an active or frozen slot is renewed");
        }
        (void)yearsBetween(current->term->expiresAt, renew->expiresAt);
        if (renew->expiresAt > at + kMaxPrepaidYears * kYearSeconds) {
            throw Refused("paid too far ahead");
        }
        current->term->expiresAt = renew->expiresAt;
        leaves_[keyOf(slotKey(renew->slot))] = std::move(*current);
        return;
    }
    if (const auto* const transfer = std::get_if<Transfer>(&entry.body)) {
        std::optional<Leaf> current = leaf(transfer->slot);
        if (!current.has_value() || current->slot != transfer->slot) {
            throw Refused("no such slot to transfer");
        }
        if (slotState(*current, at) != SlotState::eActive) {
            throw Refused("only an active slot is transferred");
        }
        const OfferBody offer = decodeOfferBody(transfer->offer.body);
        // Entries apply before leaves: offers posted and withdrawn within this update are not seen yet.
        if (offer.seq < current->offerSeq || offer.seq == std::numeric_limits<std::uint64_t>::max()) {
            throw Refused("the offer is not the slot's current one");
        }
        if (offer.slot != transfer->slot || offer.termIndex != current->term->logIndex
            || offer.from != keyIdOf(current->term->owner)) {
            throw Refused("the offer is not from this slot's owner in this term");
        }
        if (at >= offer.expiresAt || offer.expiresAt > at + kOfferMaxSeconds) {
            throw Refused("the offer is not open");
        }
        if (!verifyBody(current->term->owner, kOfferDomain, transfer->offer.body, transfer->offer.sig)) {
            throw Refused("the offer's signature does not hold");
        }
        if (!verifyBody(offer.to, kAcceptDomain, transfer->offer.body, transfer->accept)) {
            throw Refused("the acceptance's signature does not hold");
        }
        if (transfer->priceUsd != priceOf(prices(), transfer->slot.length)) {
            throw Refused("a transfer takes the price in force");
        }
        current->term = Term{offer.to, transfer->priceUsd, current->term->expiresAt, index};
        current->record.reset();
        current->offer.reset();
        current->offerSeq = offer.seq + 1;
        leaves_[keyOf(slotKey(transfer->slot))] = std::move(*current);
        return;
    }
    if (const auto* const denom = std::get_if<DenomKey>(&entry.body)) {
        requireRoot(registry_.root_, kDenomKeyDomain, denom->doc);
        DenomKeyBody body = decodeDenomKeyBody(denom->doc.body);
        if (!isDenomination(body.valueUsd)) {
            throw Refused("no such denomination");
        }
        const auto sameValue = [&body](const auto& known) {
            return std::any_of(known.begin(), known.end(),
                [&body](const auto& one) { return one.second.body.valueUsd == body.valueUsd; });
        };
        const bool firstOfValue = !sameValue(registry_.denomKeys_) && !sameValue(denomKeys_);
        if (body.issueFrom < at || (!firstOfValue && body.issueFrom < at + kKeyNoticeSeconds)
            || body.issueUntil != body.issueFrom + kKeyIssueSeconds
            || body.acceptUntil <= body.issueUntil || body.acceptUntil > body.issueUntil + kKeyAcceptSeconds) {
            throw Refused("a token key keeps the notice and the terms");
        }
        (void)blindrsa::PublicKey::fromDer(body.spki);
        if (body.keyId != keyDigest(body.spki)) {
            throw Refused("a token key's id is its digest");
        }
        if (denomKey(body.keyId).has_value()) {
            throw Refused("the token key is already known");
        }
        const auto overlaps = [&body](const DenomKeyState& other) {
            return !other.stopped && other.body.valueUsd == body.valueUsd && other.body.issueFrom < body.issueUntil
                && body.issueFrom < other.body.issueUntil;
        };
        for (const auto* const source : {&registry_.denomKeys_, &denomKeys_}) {
            for (const auto& [id, other] : *source) {
                if (overlaps(other)) {
                    throw Refused("two keys would issue one denomination at once");
                }
            }
        }
        const std::string id = keyOf(body.keyId);
        denomKeys_[id] = DenomKeyState{std::move(body), false, denom->doc};
        return;
    }
    if (const auto* const stop = std::get_if<DenomStop>(&entry.body)) {
        requireRoot(registry_.root_, kDenomStopDomain, stop->doc);
        const Bytes keyId = decodeDenomStopBody(stop->doc.body);
        std::optional<DenomKeyState> state = denomKey(keyId);
        if (!state.has_value() || state->stopped) {
            throw Refused("no such running token key");
        }
        state->stopped = true;
        denomKeys_[keyOf(keyId)] = std::move(*state);
        return;
    }
    const auto& change = std::get<RulesChange>(entry.body);
    requireRoot(registry_.root_, kRulesDomain, change.doc);
    RulesBody body = decodeRulesBody(change.doc.body);
    std::uint64_t latest = kFirstRulesVersion;
    for (const auto* const source : {&registry_.rules_, &rules_}) {
        if (!source->empty()) {
            latest = std::max(latest, source->rbegin()->first);
        }
    }
    if (body.version != latest + 1) {
        throw Refused("rules versions follow one another");
    }
    if (body.version > kKnownRulesVersion) {
        throw Refused("rules version " + std::to_string(body.version) + " is newer than this build knows");
    }
    if (body.fromHeadSeq <= headSeq_) {
        throw Refused("new rules start at a later head");
    }
    const std::uint64_t version = body.version;
    rules_[version] = std::move(body);
}

void Transition::putLeaf(const Leaf& next)
{
    if (rootsTime_.has_value()) {
        throw std::logic_error("a leaf after the draft");
    }
    const std::optional<Leaf> current = leaf(next.slot);
    if (!current.has_value() || !current->term.has_value()) {
        throw Refused("a slot no one holds has nothing to write");
    }
    if (next.slot != current->slot || next.term != current->term) {
        throw Refused("a leaf's term changes only by the log");
    }
    if (next.lastSeq < current->lastSeq) {
        throw Refused("a slot's seq never goes back");
    }
    const Term& term = *current->term;
    const bool wasActive = term.expiresAt > earliestChange_;
    const std::uint64_t headsSpanned = headSeq_ - registry_.head_.seq;
    if (next.record != current->record) {
        if (!next.record.has_value()) {
            throw Refused("a record leaves only with its term");
        }
        if (next.record->seq <= current->lastSeq || next.record->seq - current->lastSeq > headsSpanned) {
            throw Refused("a record's seq grows by one a head");
        }
        if (next.record->box.salt.size() != kBoxSaltBytes
            || next.record->box.ct.size() != kRecordPadBytes + kAeadTagBytes) {
            throw Refused("a record has one size");
        }
        if (!verifyBody(term.owner, kRecordDomain, recordSigned(next.slot, next.record->seq, next.record->box),
                next.record->sig)) {
            throw Refused("the record's signature does not hold");
        }
        if (!wasActive) {
            throw Refused("only an active slot takes a record");
        }
    }
    if (next.record.has_value() && next.record->seq != next.lastSeq) {
        throw Refused("the record is the slot's last");
    }
    if (next.offerSeq < current->offerSeq || next.offerSeq - current->offerSeq > headsSpanned) {
        throw Refused("an offer's seq grows by one a head");
    }
    if (next.offer != current->offer && next.offerSeq == current->offerSeq) {
        throw Refused("an offer's seq grows with the offer");
    }
    if (next.offer == current->offer && next.offerSeq == current->offerSeq + 1) {
        throw Refused("an offer's seq moves only with the offer");
    }
    if (next.offer.has_value() && decodeOfferBody(next.offer->body).seq != next.offerSeq) {
        throw Refused("the offer is not the slot's next");
    }
    if (next.offer != current->offer && next.offer.has_value()) {
        const OfferBody offer = decodeOfferBody(next.offer->body);
        if (offer.slot != next.slot || offer.termIndex != term.logIndex || offer.from != keyIdOf(term.owner)) {
            throw Refused("the offer is not from this slot's owner in this term");
        }
        if (offer.expiresAt > time_ + kOfferMaxSeconds) {
            throw Refused("an offer stays open a week at most");
        }
        if (!verifyBody(term.owner, kOfferDomain, next.offer->body, next.offer->sig)) {
            throw Refused("the offer's signature does not hold");
        }
        if (!wasActive) {
            throw Refused("only an active slot is offered");
        }
    }
    leaves_[keyOf(slotKey(next.slot))] = next;
}

void Transition::putCell(const Cell& next)
{
    if (rootsTime_.has_value()) {
        throw std::logic_error("a cell after the draft");
    }
    const Bytes id = cellIdOf(next);
    if (next.box.salt.size() != kBoxSaltBytes || next.box.ct.size() != kCellBytes) {
        throw Refused("a cell has one size");
    }
    if (!verifyBody(next.key, kCellDomain, cellSigned(id, next.seq, next.box), next.sig)) {
        throw Refused("the cell's signature does not hold");
    }
    const std::optional<Cell> current = cell(id);
    if (current.has_value() ? next.seq <= current->seq : next.seq == 0) {
        throw Refused("a cell's seq grows");
    }
    cells_[keyOf(id)] = next;
}

void Transition::computeRoots(const std::uint64_t time)
{
    if (time != time_) {
        throw Refused("the head's time is not the transition's");
    }
    if (rootsTime_.has_value()) {
        return;
    }
    if (time >= kCellIdleSeconds) {
        Statement statement(registry_.db_, "SELECT cell FROM cells WHERE writtenAt <= ?");
        statement.bind(1, time - kCellIdleSeconds);
        while (statement.step()) {
            const std::string id = keyOf(statement.blob(0));
            if (!cells_.contains(id)) {
                cellsGone_.insert(id);
            }
        }
    }
    for (const auto& [id, next] : leaves_) {
        const Bytes slot = bytesOf(id);
        slotUndo_.try_emplace(id, registry_.slots_.leafHash(slot));
        registry_.slots_.set(slot, sparseLeafHash(slot, encodeLeaf(next)));
    }
    for (const auto& [id, next] : cells_) {
        const Bytes cellId = bytesOf(id);
        cellUndo_.try_emplace(id, registry_.cells_.leafHash(cellId));
        registry_.cells_.set(cellId, sparseLeafHash(cellId, encodeCell(next)));
    }
    for (const std::string& id : cellsGone_) {
        const Bytes cellId = bytesOf(id);
        cellUndo_.try_emplace(id, registry_.cells_.leafHash(cellId));
        registry_.cells_.erase(cellId);
    }
    rootsTime_ = time;
}

Head Transition::draft(const std::uint64_t epoch, const std::uint64_t time)
{
    computeRoots(time);
    return Head{rulesInForce(registry_.rules_, rules_, headSeq_, firstRules()).version, epoch, headSeq_, time,
        registry_.log_.size(), registry_.log_.root(registry_.log_.size()), registry_.slots_.root(),
        registry_.cells_.root()};
}

void Transition::checkHead(const SignedHead& signedHead, const Head& head) const
{
    requireRoot(registry_.root_, kHeadKeyDomain, signedHead.cert);
    const HeadCert cert = decodeHeadCert(signedHead.cert.body);
    if (head.time < cert.notBefore || head.time > cert.notAfter) {
        throw Refused("the head key was not certified at the head's time");
    }
    if (!verifyBody(cert.key, kHeadDomain, signedHead.head, signedHead.sig)) {
        throw Refused("the head's signature does not hold");
    }
    const Head& last = registry_.head_;
    if (head.epoch < last.epoch) {
        throw Refused("a head of an earlier master epoch");
    }
    if (head.seq != headSeq_ || head.seq <= last.seq) {
        throw Refused("the head's seq does not follow");
    }
    if (head.time <= last.time) {
        throw Refused("the head's time does not move forward");
    }
    if (head.time > clock_ + kClockSkewSeconds) {
        throw Refused("the head is from the future");
    }
    if (head.rules != rulesInForce(registry_.rules_, rules_, head.seq, firstRules()).version) {
        throw Refused("the head names other rules than those in force");
    }
    if (head.logSize != registry_.log_.size() || head.logRoot != registry_.log_.root(registry_.log_.size())) {
        throw Refused("the log does not match the head");
    }
    for (const std::uint64_t at : entryTimes_) {
        if (at <= last.time || at > head.time) {
            throw Refused("an entry's time is outside its head");
        }
    }
    for (const auto& [id, written] : cells_) {
        if (written.writtenAt <= last.time || written.writtenAt > head.time) {
            throw Refused("a cell's write time is outside its head");
        }
    }
    if (head.stateRoot != registry_.slots_.root()) {
        throw Refused("the state does not match the head");
    }
    if (head.cellRoot != registry_.cells_.root()) {
        throw Refused("the cells do not match the head");
    }
}

Update Transition::update(const SignedHead& head) const
{
    Update result{head, logSizeBefore_, entries_, {}, {}};
    for (const auto& [id, leaf] : leaves_) {
        result.leaves.push_back(encodeLeaf(leaf));
    }
    for (const auto& [id, cell] : cells_) {
        result.cells.push_back(encodeCell(cell));
    }
    return result;
}

void Transition::commit(const SignedHead& signedHead)
{
    const Head head = decodeHead(signedHead.head);
    computeRoots(head.time);
    checkHead(signedHead, head);

    DbTransaction transaction(registry_.db_);
    for (std::size_t i = 0; i < entries_.size(); ++i) {
        Statement statement(registry_.db_, "INSERT INTO entries (idx, body) VALUES (?, ?)");
        statement.bind(1, logSizeBefore_ + i);
        statement.bind(2, entries_[i]);
        statement.run();
    }
    for (const auto& [id, next] : leaves_) {
        Statement statement(registry_.db_, "INSERT OR REPLACE INTO leaves (slot, body, changedAt) VALUES (?, ?, ?)");
        statement.bind(1, bytesOf(id));
        statement.bind(2, encodeLeaf(next));
        statement.bind(3, head.seq);
        statement.run();
    }
    for (const auto& [id, next] : cells_) {
        Statement statement(registry_.db_,
            "INSERT OR REPLACE INTO cells (cell, body, changedAt, writtenAt) VALUES (?, ?, ?, ?)");
        statement.bind(1, bytesOf(id));
        statement.bind(2, encodeCell(next));
        statement.bind(3, head.seq);
        statement.bind(4, next.writtenAt);
        statement.run();
    }
    for (const std::string& id : cellsGone_) {
        Statement statement(registry_.db_, "DELETE FROM cells WHERE cell = ?");
        statement.bind(1, bytesOf(id));
        statement.run();
    }
    for (const auto& [id, state] : denomKeys_) {
        Statement statement(registry_.db_, "INSERT OR REPLACE INTO denom (keyId, doc, stopped) VALUES (?, ?, ?)");
        statement.bind(1, bytesOf(id));
        statement.bind(2, canonicalCbor(rootDocToJson(state.doc)));
        statement.bind(3, static_cast<std::uint64_t>(state.stopped ? 1 : 0));
        statement.run();
    }
    for (const auto& [version, body] : rules_) {
        Statement statement(registry_.db_, "INSERT INTO rules (version, body) VALUES (?, ?)");
        statement.bind(1, version);
        statement.bind(2, encodeRulesBody(body));
        statement.run();
    }
    {
        Statement statement(registry_.db_, "INSERT INTO heads (seq, logSize) VALUES (?, ?)");
        statement.bind(1, head.seq);
        statement.bind(2, head.logSize);
        statement.run();
    }
    Statement statement(registry_.db_, "INSERT OR REPLACE INTO meta (name, value) VALUES (?, ?)");
    statement.bind(1, std::string(kHeadMeta));
    statement.bind(2, encodeSignedHead(signedHead));
    statement.run();
    transaction.commit();

    registry_.signedHead_ = signedHead;
    registry_.head_ = head;
    for (auto& [id, state] : denomKeys_) {
        registry_.denomKeys_[id] = std::move(state);
    }
    for (auto& [version, body] : rules_) {
        registry_.rules_[version] = std::move(body);
    }
    committed_ = true;
}

}  // namespace bazarish::registry
