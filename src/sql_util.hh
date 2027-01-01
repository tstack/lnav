/**
 * Copyright (c) 2013, Timothy Stack
 *
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are met:
 *
 * * Redistributions of source code must retain the above copyright notice, this
 * list of conditions and the following disclaimer.
 * * Redistributions in binary form must reproduce the above copyright notice,
 * this list of conditions and the following disclaimer in the documentation
 * and/or other materials provided with the distribution.
 * * Neither the name of Timothy Stack nor the names of its contributors
 * may be used to endorse or promote products derived from this software
 * without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE REGENTS AND CONTRIBUTORS ''AS IS'' AND ANY
 * EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
 * WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL THE REGENTS OR CONTRIBUTORS BE LIABLE FOR ANY
 * DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
 * (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
 * LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND
 * ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
 * SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 *
 * @file sql_util.hh
 */

#ifndef lnav_sql_util_hh
#define lnav_sql_util_hh

#include <array>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include <sqlite3.h>
#include <sys/time.h>
#include <time.h>

#include "base/attr_line.hh"
#include "base/auto_mem.hh"
#include "base/intern_string.hh"
#include "base/lnav.console.hh"
#include "base/time_util.hh"

extern const std::array<const char*, 145> sqlite_keywords;
extern const char* sql_function_names[];
extern const std::unordered_map<unsigned char, const char*>
    sql_constraint_names;
extern const char* const LNAV_ATTACH_DB;

/**
 * The op vt_best_index stores (in its copy of the constraints for vt_filter)
 * for a `col IN (...)` constraint taken as a whole list with
 * sqlite3_vtab_in().  Above SQLite's own constraint ops.
 */
static constexpr unsigned char LNAV_INDEX_CONSTRAINT_IN = 200;

inline const char*
sql_constraint_op_name(unsigned char op)
{
    const auto iter = sql_constraint_names.find(op);
    if (iter == sql_constraint_names.end()) {
        return "??";
    }

    return iter->second;
}

using sqlite_exec_callback = int (*)(void*, int, char**, char**);
using db_table_list_t = std::vector<std::string>;
using db_table_map_t = std::map<std::string, db_table_list_t>;

struct sqlite_metadata_callbacks {
    sqlite_exec_callback smc_collation_list;
    sqlite_exec_callback smc_database_list;
    sqlite_exec_callback smc_table_list;
    sqlite_exec_callback smc_table_info;
    sqlite_exec_callback smc_foreign_key_list;
    void* smc_userdata{nullptr};
    std::string smc_table_name;
    db_table_map_t smc_db_list{};
};

int walk_sqlite_metadata(sqlite3* db, struct sqlite_metadata_callbacks& smc);

void dump_sqlite_schema(sqlite3* db, std::string& schema_out);

void attach_sqlite_db(sqlite3* db, const std::string& filename);

inline ssize_t
sql_strftime(char* buffer,
             size_t buffer_size,
             std::chrono::microseconds micros,
             char sep = ' ')
{
    return lnav::strftime_rfc3339(buffer, buffer_size, micros, sep);
}

inline ssize_t
sql_strftime(char* buffer,
             size_t buffer_size,
             const timeval& tv,
             char sep = ' ')
{
    return sql_strftime(buffer, buffer_size, to_us(tv), sep);
}

void sql_install_logger();

bool sql_ident_needs_quote(const char* ident);

auto_mem<char, sqlite3_free> sql_quote_ident(const char* ident);

std::string sql_safe_ident(const string_fragment& ident);

std::string sql_quote_text(const std::string& str);

int guess_type_from_pcre(const std::string& pattern, std::string& collator);

const char* sqlite3_type_to_string(int type);

/**
 * Holds a connection's mutex for the life of the guard.  The mutex is
 * recursive, so the guarded code can still call the sqlite3 API on the
 * connection.  Hold it while reading the unprotected values returned by
 * sqlite3_column_value().
 */
class sqlite3_db_lock {
public:
    explicit sqlite3_db_lock(sqlite3* db) : dl_mutex(sqlite3_db_mutex(db))
    {
        sqlite3_mutex_enter(this->dl_mutex);
    }

    explicit sqlite3_db_lock(sqlite3_stmt* stmt)
        : sqlite3_db_lock(sqlite3_db_handle(stmt))
    {
    }

    sqlite3_db_lock(const sqlite3_db_lock&) = delete;
    sqlite3_db_lock& operator=(const sqlite3_db_lock&) = delete;

    ~sqlite3_db_lock() { sqlite3_mutex_leave(this->dl_mutex); }

private:
    sqlite3_mutex* dl_mutex;
};

/**
 * The bytes of a value as a fragment.  Unlike sqlite3_value_text(), this
 * does not make SQLite NUL-terminate the value, which costs a copy when the
 * value was produced with an explicit length.
 *
 * For result rows, hold a sqlite3_db_lock for the row, fetch each value once
 * with sqlite3_column_value(), and use this and the other sqlite3_value_*()
 * accessors on it.  Every sqlite3_column_*() call locks and unlocks the
 * connection's mutex, the sqlite3_value_*() calls do not.
 */
inline string_fragment
sqlite3_value_fragment(sqlite3_value* val)
{
    const auto* ptr = (const char*) sqlite3_value_blob(val);
    const auto len = sqlite3_value_bytes(val);
    if (ptr == nullptr || len == 0) {
        return string_fragment::from_const("");
    }
    return string_fragment::from_bytes(ptr, len);
}

/**
 * The connection's last error, for showing as the reason for a failure.  An
 * error that an lnav function or table raised as a user_message, which
 * sqlite3_errmsg() has as JSON, is rendered as its text.
 */
attr_line_t sqlite3_errmsg_to_attr_line(sqlite3* db);

/** Like sqlite3_errmsg_to_attr_line(), on one line, for a log or status. */
std::string sqlite3_errmsg_to_string(sqlite3* db);

attr_line_t annotate_sql_with_error(sqlite3* db,
                                    const char* sql,
                                    const char* tail);

int sqlite_authorizer(void* pUserData,
                      int action_code,
                      const char* detail1,
                      const char* detail2,
                      const char* detail3,
                      const char* detail4);

// RAII helper that, while in scope, collects the names of every table
// accessed by subsequent sqlite3_prepare_v2 calls on this thread into
// the supplied set.  Used by execute_sql to tell whether the user's
// query reads from log-backed vtables.  Nested guards restore the
// previous capture target on destruction.
class sql_table_capture_guard {
public:
    explicit sql_table_capture_guard(std::set<std::string>& into);
    ~sql_table_capture_guard();

    sql_table_capture_guard(const sql_table_capture_guard&) = delete;
    sql_table_capture_guard& operator=(const sql_table_capture_guard&) = delete;

private:
    std::set<std::string>* stcg_prev;
};

namespace lnav::sql {

auto_mem<char, sqlite3_free> mprintf(const char* fmt, ...);

/**
 * Keeps SQL from reaching outside of lnav (shell_exec(), fstat(), ATTACH,
 * triggers, pragmas that set something) while a request that doesn't allow
 * the "external" effect runs.  The authorizer checks every statement prepared
 * meanwhile, including the SQL in commands like :filter-expr.  Nested guards
 * restore the previous limit.
 */
class external_effect_guard {
public:
    explicit external_effect_guard(bool allow_external);
    ~external_effect_guard();

    external_effect_guard(const external_effect_guard&) = delete;
    external_effect_guard& operator=(const external_effect_guard&) = delete;

private:
    std::optional<bool> eeg_prev;
};

/** SQL the authorizer refused for reaching outside of lnav. */
struct external_denial_t {
    /** What was refused, like "shell_exec()". */
    std::string ed_what;
    /** Why it reaches outside of lnav, like "it runs a program". */
    std::string ed_why;
};

/**
 * What the authorizer last refused for reaching outside of lnav, cleared when
 * read, or nullopt when it refused nothing.
 */
std::optional<external_denial_t> take_external_denial();

}  // namespace lnav::sql

namespace lnav::prql {

Result<std::string, console::user_message> compile(const std::string& src);

}

#endif
