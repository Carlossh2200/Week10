#include "/workspace/Week10/main/include/database.hpp"

#include <cctype>
#include <limits>
#include <utility>

namespace payment_gateway {

namespace {

bool has_trailing_sql(const char* tail) noexcept {
    if (!tail) {
        return false;
    }
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(tail); *p != '\0'; ++p) {
        if (!std::isspace(*p) && *p != ';') {
            return true;
        }
    }
    return false;
}

} // namespace

Database::Database(const std::string& filename) {
    const int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE;
    const int rc = sqlite3_open_v2(filename.c_str(), &db_, flags, nullptr);
    if (rc != SQLITE_OK) {
        const std::string err = db_ ? sqlite3_errmsg(db_) : "sqlite3_open_v2 failed";
        if (db_) {
            sqlite3_close(db_);
            db_ = nullptr;
        }
        throw DatabaseError("Failed to open SQLite database: " + err);
    }

    try {
        const int busy_rc = sqlite3_busy_timeout(db_, 5000);
        if (busy_rc != SQLITE_OK) {
            throw DatabaseError(std::string("Failed to configure busy timeout: ") + sqlite3_errmsg(db_));
        }

        if (filename != ":memory:") {
            execute_trusted("PRAGMA journal_mode = WAL;");
        }
        execute_trusted("PRAGMA foreign_keys = ON;");
    } catch (...) {
        if (db_) {
            sqlite3_close(db_);
            db_ = nullptr;
        }
        throw;
    }
}

Database::~Database() noexcept {
    if (db_) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
}

Statement Database::prepare(const std::string& sql) {
    if (!db_) {
        throw DatabaseError("Cannot prepare statement on closed database");
    }
    if (sql.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        throw DatabaseError("SQL query exceeds maximum length");
    }

    sqlite3_stmt* raw_stmt = nullptr;
    const char* tail = nullptr;
    const int rc = sqlite3_prepare_v2(
        db_,
        sql.c_str(),
        static_cast<int>(sql.size()),
        &raw_stmt,
        &tail);

    if (rc != SQLITE_OK) {
        const std::string err = sqlite3_errmsg(db_);
        if (raw_stmt) {
            sqlite3_finalize(raw_stmt);
        }
        throw DatabaseError("sqlite3_prepare_v2 failed: " + err);
    }

    if (!raw_stmt) {
        throw DatabaseError("Empty SQL statement passed to prepare()");
    }

    if (has_trailing_sql(tail)) {
        sqlite3_finalize(raw_stmt);
        throw DatabaseError("Trailing SQL statements are not permitted in prepare()");
    }

    return Statement(raw_stmt);
}

void Database::execute_trusted(const std::string& sql) {
    if (!db_) {
        throw DatabaseError("Cannot execute SQL on closed database");
    }

    char* errmsg = nullptr;
    const int rc = sqlite3_exec(db_, sql.c_str(), nullptr, nullptr, &errmsg);
    if (rc != SQLITE_OK) {
        const std::string err = errmsg ? errmsg : sqlite3_errmsg(db_);
        if (errmsg) {
            sqlite3_free(errmsg);
        }
        throw DatabaseError("sqlite3_exec failed: " + err);
    }
}

Transaction Database::begin_transaction() {
    execute_trusted("BEGIN IMMEDIATE;");
    return Transaction(*this);
}

std::int64_t Database::last_insert_id() const {
    if (!db_) {
        throw DatabaseError("Database connection is closed");
    }
    return static_cast<std::int64_t>(sqlite3_last_insert_rowid(db_));
}

int Database::changes() const {
    if (!db_) {
        throw DatabaseError("Database connection is closed");
    }
    return sqlite3_changes(db_);
}

Statement::Statement(sqlite3_stmt* statement) noexcept : statement_(statement) {}

Statement::~Statement() noexcept {
    if (statement_) {
        sqlite3_finalize(statement_);
        statement_ = nullptr;
    }
}

Statement::Statement(Statement&& other) noexcept : statement_(other.statement_) {
    other.statement_ = nullptr;
}

Statement& Statement::operator=(Statement&& other) noexcept {
    if (this != &other) {
        if (statement_) {
            sqlite3_finalize(statement_);
        }
        statement_ = other.statement_;
        other.statement_ = nullptr;
    }
    return *this;
}

void Statement::bind(int index, std::int64_t value) {
    if (!statement_) {
        throw DatabaseError("Cannot bind to null statement");
    }
    if (index < 1) {
        throw DatabaseError("SQLite parameter index must be >= 1");
    }
    const int rc = sqlite3_bind_int64(statement_, index, static_cast<sqlite3_int64>(value));
    if (rc != SQLITE_OK) {
        sqlite3* db = sqlite3_db_handle(statement_);
        throw DatabaseError(std::string("sqlite3_bind_int64 failed: ") + (db ? sqlite3_errmsg(db) : "error"));
    }
}

void Statement::bind(int index, std::string_view value) {
    if (!statement_) {
        throw DatabaseError("Cannot bind to null statement");
    }
    if (index < 1) {
        throw DatabaseError("SQLite parameter index must be >= 1");
    }
    if (value.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        throw DatabaseError("Bound text value exceeds maximum length");
    }
    const int rc = sqlite3_bind_text(
        statement_,
        index,
        value.data(),
        static_cast<int>(value.size()),
        SQLITE_TRANSIENT);
    if (rc != SQLITE_OK) {
        sqlite3* db = sqlite3_db_handle(statement_);
        throw DatabaseError(std::string("sqlite3_bind_text failed: ") + (db ? sqlite3_errmsg(db) : "error"));
    }
}

void Statement::bind_null(int index) {
    if (!statement_) {
        throw DatabaseError("Cannot bind to null statement");
    }
    if (index < 1) {
        throw DatabaseError("SQLite parameter index must be >= 1");
    }
    const int rc = sqlite3_bind_null(statement_, index);
    if (rc != SQLITE_OK) {
        sqlite3* db = sqlite3_db_handle(statement_);
        throw DatabaseError(std::string("sqlite3_bind_null failed: ") + (db ? sqlite3_errmsg(db) : "error"));
    }
}

void Statement::bind(std::string_view name, std::int64_t value) {
    if (!statement_) {
        throw DatabaseError("Cannot bind to null statement");
    }
    const std::string param_name(name);
    const int index = sqlite3_bind_parameter_index(statement_, param_name.c_str());
    if (index <= 0) {
        throw DatabaseError("Unknown SQL parameter name: " + param_name);
    }
    bind(index, value);
}

void Statement::bind(std::string_view name, std::string_view value) {
    if (!statement_) {
        throw DatabaseError("Cannot bind to null statement");
    }
    const std::string param_name(name);
    const int index = sqlite3_bind_parameter_index(statement_, param_name.c_str());
    if (index <= 0) {
        throw DatabaseError("Unknown SQL parameter name: " + param_name);
    }
    bind(index, value);
}

bool Statement::step() {
    if (!statement_) {
        throw DatabaseError("Cannot step null statement");
    }
    const int rc = sqlite3_step(statement_);
    if (rc == SQLITE_ROW) {
        return true;
    }
    if (rc == SQLITE_DONE) {
        return false;
    }
    sqlite3* db = sqlite3_db_handle(statement_);
    throw DatabaseError(
        std::string("sqlite3_step failed (code ") + std::to_string(rc) + "): " +
        (db ? sqlite3_errmsg(db) : "error"));
}

std::int64_t Statement::column_int64(int column) const {
    if (!statement_ || column < 0) {
        throw DatabaseError("Invalid statement or column index");
    }
    return static_cast<std::int64_t>(sqlite3_column_int64(statement_, column));
}

std::string Statement::column_text(int column) const {
    if (!statement_ || column < 0) {
        throw DatabaseError("Invalid statement or column index");
    }
    const unsigned char* text = sqlite3_column_text(statement_, column);
    const int bytes = sqlite3_column_bytes(statement_, column);
    if (!text || bytes <= 0) {
        return {};
    }
    return std::string(reinterpret_cast<const char*>(text), static_cast<std::size_t>(bytes));
}

bool Statement::column_is_null(int column) const {
    if (!statement_ || column < 0) {
        throw DatabaseError("Invalid statement or column index");
    }
    return sqlite3_column_type(statement_, column) == SQLITE_NULL;
}

void Statement::reset() {
    if (!statement_) {
        throw DatabaseError("Cannot reset null statement");
    }
    const int reset_rc = sqlite3_reset(statement_);
    if (reset_rc != SQLITE_OK) {
        sqlite3* db = sqlite3_db_handle(statement_);
        throw DatabaseError(std::string("sqlite3_reset failed: ") + (db ? sqlite3_errmsg(db) : "error"));
    }
    const int clear_rc = sqlite3_clear_bindings(statement_);
    if (clear_rc != SQLITE_OK) {
        sqlite3* db = sqlite3_db_handle(statement_);
        throw DatabaseError(std::string("sqlite3_clear_bindings failed: ") + (db ? sqlite3_errmsg(db) : "error"));
    }
}

Transaction::Transaction(Database& database) : database_(&database), active_(true) {}

Transaction::~Transaction() noexcept {
    if (active_ && database_) {
        try {
            database_->execute_trusted("ROLLBACK;");
        } catch (...) {
            // Destructors must never throw.
        }
        active_ = false;
    }
}

Transaction::Transaction(Transaction&& other) noexcept
    : database_(other.database_), active_(other.active_) {
    other.database_ = nullptr;
    other.active_ = false;
}

Transaction& Transaction::operator=(Transaction&& other) noexcept {
    if (this != &other) {
        if (active_ && database_) {
            try {
                database_->execute_trusted("ROLLBACK;");
            } catch (...) {
                // Destructors must never throw.
            }
        }
        database_ = other.database_;
        active_ = other.active_;
        other.database_ = nullptr;
        other.active_ = false;
    }
    return *this;
}

void Transaction::commit() {
    if (!active_ || !database_) {
        throw DatabaseError("No active transaction to commit");
    }
    database_->execute_trusted("COMMIT;");
    active_ = false;
}

void Transaction::rollback() {
    if (!active_ || !database_) {
        throw DatabaseError("No active transaction to rollback");
    }
    database_->execute_trusted("ROLLBACK;");
    active_ = false;
}

}