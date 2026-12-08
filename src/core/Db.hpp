// Bazarish project (c) 2026
#pragma once

#include "bazarish/Bytes.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

struct sqlite3;
struct sqlite3_stmt;

namespace bazarish::registry {

class StorageError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class Db {
public:
    explicit Db(const std::filesystem::path& file);
    ~Db();
    Db(const Db&) = delete;
    Db& operator=(const Db&) = delete;

    void run(const std::string& sql) const;
    sqlite3* raw() const;

private:
    sqlite3* db_ = nullptr;
};

class Statement {
public:
    Statement(const Db& db, const std::string& sql);
    ~Statement();
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;

    void bind(int index, std::uint64_t value);
    void bind(int index, const Bytes& blob);
    void bind(int index, const std::string& text);
    bool step();
    void run();
    std::uint64_t number(int index) const;
    Bytes blob(int index) const;

private:
    const Db& db_;
    sqlite3_stmt* statement_ = nullptr;
};

class DbTransaction {
public:
    explicit DbTransaction(const Db& db);
    ~DbTransaction();
    DbTransaction(const DbTransaction&) = delete;
    DbTransaction& operator=(const DbTransaction&) = delete;
    void commit();

private:
    const Db& db_;
    bool open_ = true;
};

}  // namespace bazarish::registry
