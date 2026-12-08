// Bazarish project (c) 2026
#include "Db.hpp"

#include <sqlcipher/sqlite3.h>

#include <limits>

namespace bazarish::registry {

namespace {

constexpr int kBusyTimeoutMs = 30000;

[[noreturn]] void fail(sqlite3* const db, const std::string& what)
{
    throw StorageError("registry store: " + what + ": " + (db != nullptr ? sqlite3_errmsg(db) : "no database"));
}

}  // namespace

Db::Db(const std::filesystem::path& file)
{
    if (sqlite3_open_v2(file.string().c_str(), &db_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
            nullptr) != SQLITE_OK) {
        const std::string message = db_ != nullptr ? sqlite3_errmsg(db_) : "out of memory";
        sqlite3_close(db_);
        throw StorageError("registry store: cannot open " + file.string() + ": " + message);
    }
    if (sqlite3_busy_timeout(db_, kBusyTimeoutMs) != SQLITE_OK) {
        fail(db_, "busy timeout");
    }
    run("PRAGMA journal_mode=WAL");
    run("PRAGMA synchronous=FULL");
}

Db::~Db()
{
    sqlite3_close(db_);
}

void Db::run(const std::string& sql) const
{
    char* error = nullptr;
    if (sqlite3_exec(db_, sql.c_str(), nullptr, nullptr, &error) != SQLITE_OK) {
        const std::string message = error != nullptr ? error : "unknown";
        sqlite3_free(error);
        throw StorageError("registry store: " + sql + ": " + message);
    }
}

sqlite3* Db::raw() const
{
    return db_;
}

Statement::Statement(const Db& db, const std::string& sql) : db_(db)
{
    if (sqlite3_prepare_v2(db.raw(), sql.c_str(), -1, &statement_, nullptr) != SQLITE_OK) {
        fail(db.raw(), "prepare " + sql);
    }
}

Statement::~Statement()
{
    sqlite3_finalize(statement_);
}

void Statement::bind(const int index, const std::uint64_t value)
{
    if (value > static_cast<std::uint64_t>(std::numeric_limits<sqlite3_int64>::max())) {
        throw StorageError("registry store: a number past what SQLite holds");
    }
    if (sqlite3_bind_int64(statement_, index, static_cast<sqlite3_int64>(value)) != SQLITE_OK) {
        fail(db_.raw(), "bind");
    }
}

void Statement::bind(const int index, const Bytes& blob)
{
    if (sqlite3_bind_blob64(statement_, index, blob.data(), blob.size(), SQLITE_TRANSIENT) != SQLITE_OK) {
        fail(db_.raw(), "bind");
    }
}

void Statement::bind(const int index, const std::string& text)
{
    if (sqlite3_bind_text64(statement_, index, text.data(), text.size(), SQLITE_TRANSIENT, SQLITE_UTF8) != SQLITE_OK) {
        fail(db_.raw(), "bind");
    }
}

bool Statement::step()
{
    const int result = sqlite3_step(statement_);
    if (result == SQLITE_ROW) {
        return true;
    }
    if (result == SQLITE_DONE) {
        return false;
    }
    fail(db_.raw(), "step");
}

void Statement::run()
{
    if (step()) {
        throw StorageError("registry store: a statement that returns rows was run for its effect");
    }
}

std::uint64_t Statement::number(const int index) const
{
    const sqlite3_int64 value = sqlite3_column_int64(statement_, index);
    if (value < 0) {
        throw StorageError("registry store: a negative number");
    }
    return static_cast<std::uint64_t>(value);
}

Bytes Statement::blob(const int index) const
{
    const auto* const data = static_cast<const unsigned char*>(sqlite3_column_blob(statement_, index));
    const int size = sqlite3_column_bytes(statement_, index);
    if (data == nullptr) {
        return {};
    }
    return Bytes(data, data + size);
}

DbTransaction::DbTransaction(const Db& db) : db_(db)
{
    db_.run("BEGIN IMMEDIATE");
}

DbTransaction::~DbTransaction()
{
    if (open_) {
        sqlite3_exec(db_.raw(), "ROLLBACK", nullptr, nullptr, nullptr);
    }
}

void DbTransaction::commit()
{
    db_.run("COMMIT");
    open_ = false;
}

}  // namespace bazarish::registry
