/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#include "source_counter_sqlite_writer.h"
#include "instruction_sqlite.h"

#include <limits>

namespace npucompute {
namespace {
using instruction_sqlite::Database;
using instruction_sqlite::Prepare;
constexpr int kAddressColumn = 1;
constexpr int kAverageCacheLinesColumn = 2;
constexpr int kAverageUtilizationColumn = 3;
constexpr int kBankConflictColumn = 4;
constexpr int kInstructionsExecutedColumn = 5;
constexpr int kActiveThreadsColumn = 6;
constexpr auto kMaxSqliteInteger = static_cast<uint64_t>(std::numeric_limits<sqlite3_int64>::max());

void BindCount(Database& db, sqlite3_stmt* statement, int column, std::optional<uint64_t> value)
{
    const auto& api = sqlite::GetApi();
    if (value && *value > kMaxSqliteInteger) {
        throw std::runtime_error("SourceCounter value exceeds SQLite INTEGER range");
    }
    db.Check(
        value ? api.bindInt64(statement, column, static_cast<sqlite3_int64>(*value)) : api.bindNull(statement, column));
}

void WriteRows(
    Database& db, const std::vector<std::pair<uint64_t, aclptiSourceCounterRow>>& rows, uint64_t& writtenRows)
{
    auto statement = Prepare(db, "INSERT INTO SourceCounter VALUES(?, ?, ?, ?, ?, ?)");
    const auto& api = sqlite::GetApi();
    for (const auto& [address, row] : rows) {
        if (row.memorySampleCount == 0 && !row.ubBankConflict && !row.instructionsExecuted && !row.activeThreads) {
            continue;
        }
        BindCount(db, statement.get(), kAddressColumn, address);
        if (row.memorySampleCount != 0) {
            constexpr double kPercentScale = 100.0;
            db.Check(
                api.bindDouble(statement.get(), kAverageCacheLinesColumn, row.cacheLinesTotal / row.memorySampleCount));
            db.Check(api.bindDouble(
                statement.get(), kAverageUtilizationColumn,
                row.cacheLineUtilizationTotal / row.memorySampleCount / kPercentScale));
        } else {
            db.Check(api.bindNull(statement.get(), kAverageCacheLinesColumn));
            db.Check(api.bindNull(statement.get(), kAverageUtilizationColumn));
        }
        BindCount(db, statement.get(), kBankConflictColumn, row.ubBankConflict);
        BindCount(db, statement.get(), kInstructionsExecutedColumn, row.instructionsExecuted);
        BindCount(db, statement.get(), kActiveThreadsColumn, row.activeThreads);
        if (api.step(statement.get()) != SQLITE_DONE) {
            throw std::runtime_error(api.errmsg(db.handle));
        }
        db.Check(api.reset(statement.get()));
        ++writtenRows;
    }
}
} // namespace

bool WriteSourceCounterSqlite(
    const std::string& path, const aclptiSourceCounterData& data, uint64_t& writtenRows, std::string& error)
{
    writtenRows = 0;
    error.clear();
    try {
        Database db;
        instruction_sqlite::Open(db, path);
        db.Exec("BEGIN IMMEDIATE");
        db.transaction = true;
        db.Exec("CREATE TABLE SourceCounter(address INTEGER, avg_cache_lines_num REAL, "
                "avg_cache_line_utilization REAL, ub_bank_conflict INTEGER, "
                "instructions_executed INTEGER, active_threads INTEGER)");
        db.Exec("CREATE TABLE IF NOT EXISTS FieldUnitMap(field_name TEXT PRIMARY KEY, unit TEXT)");
        db.Exec("INSERT OR IGNORE INTO FieldUnitMap(field_name, unit) VALUES "
                "('address', NULL), ('avg_cache_lines_num', 'count'), "
                "('avg_cache_line_utilization', NULL), ('ub_bank_conflict', 'count'), "
                "('instructions_executed', 'count'), ('active_threads', 'count')");
        uint64_t rowsWritten = 0;
        WriteRows(db, data.rows, rowsWritten);
        db.Exec("COMMIT");
        db.transaction = false;
        writtenRows = rowsWritten;
        return true;
    } catch (const std::exception& failure) {
        error = failure.what();
        return false;
    }
}
} // namespace npucompute
