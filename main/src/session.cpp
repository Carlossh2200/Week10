#include "session.hpp"
#include "database.hpp"
#include "logger.hpp"
#include "iso8583_parser.hpp"

#include <algorithm>
#include <cstdlib>
#include <ctime>
#include <iomanip>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unistd.h>

namespace payment_gateway {

namespace {

std::optional<std::string> find_field(const ParsedMessage& message, int de) {
    // Adjust this lookup if ParsedMessage exposes a helper method or different container.
    if (de <= 0 || static_cast<std::size_t>(de) >= message.present.size()) {
        return std::nullopt;
    }
    if (!message.present[static_cast<std::size_t>(de)]) {
        return std::nullopt;
    }
    if (static_cast<std::size_t>(de) < message.fields.size() && !message.fields[static_cast<std::size_t>(de)].empty()) {
        return message.fields[static_cast<std::size_t>(de)];
    }
    return std::nullopt;
}

std::string trim_right(std::string_view input) {
    while (!input.empty() && (input.back() == ' ' || input.back() == '\t')) {
        input.remove_suffix(1);
    }
    return std::string(input);
}

std::string utc_now_iso8601() {
    const std::time_t now = std::time(nullptr);
    std::tm utc_tm{};
#if defined(_WIN32)
    gmtime_s(&utc_tm, &now);
#else
    gmtime_r(&now, &utc_tm);
#endif
    std::ostringstream oss;
    oss << std::put_time(&utc_tm, "%Y-%m-%dT%H:%M:%SZ");
    return oss.str();
}

std::string derive_transaction_date(const std::optional<std::string>& de13_mmdd) {
    const std::time_t now = std::time(nullptr);
    std::tm utc_tm{};
#if defined(_WIN32)
    gmtime_s(&utc_tm, &now);
#else
    gmtime_r(&now, &utc_tm);
#endif
    const int current_year = utc_tm.tm_year + 1900;

    if (de13_mmdd && de13_mmdd->size() == 4 &&
        std::isdigit(static_cast<unsigned char>((*de13_mmdd)[0])) &&
        std::isdigit(static_cast<unsigned char>((*de13_mmdd)[1])) &&
        std::isdigit(static_cast<unsigned char>((*de13_mmdd)[2])) &&
        std::isdigit(static_cast<unsigned char>((*de13_mmdd)[3]))) {
        const std::string mm = de13_mmdd->substr(0, 2);
        const std::string dd = de13_mmdd->substr(2, 2);
        return std::to_string(current_year) + "-" + mm + "-" + dd;
    }

    std::ostringstream oss;
    oss << std::put_time(&utc_tm, "%Y-%m-%d");
    return oss.str();
}

std::optional<std::string> classify_operation(const std::string& mti, bool& is_request) {
    if (mti == "0100") { is_request = true;  return "AUTHORIZATION"; }
    if (mti == "0110") { is_request = false; return "AUTHORIZATION"; }
    if (mti == "0200") { is_request = true;  return "FINANCIAL"; }
    if (mti == "0210") { is_request = false; return "FINANCIAL"; }
    if (mti == "0220") { is_request = true;  return "ADVICE"; }
    if (mti == "0230") { is_request = false; return "ADVICE"; }
    if (mti == "0420") { is_request = true;  return "REVERSAL"; }
    if (mti == "0430") { is_request = false; return "REVERSAL"; }
    return std::nullopt;
}

Database* worker_database() {
    const char* db_path_env = std::getenv("ISO8583_DB_PATH");
    if (!db_path_env || *db_path_env == '\0') {
        return nullptr;
    }
    const std::string db_path(db_path_env);

    thread_local std::string active_path;
    thread_local std::unique_ptr<Database> conn;

    if (!conn || active_path != db_path) {
        conn.reset();
        conn = std::make_unique<Database>(db_path);
        active_path = db_path;
    }
    return conn.get();
}

void persist_financial_message(const ParsedMessage& message) {
    Database* db = worker_database();
    if (!db) {
        return;
    }

    bool is_request = false;
    const auto operation = classify_operation(message.mti, is_request);
    if (!operation) {
        // Ignore network/administrative messages like 0800/0810 or out-of-scope MTIs.
        return;
    }

    const auto stan = find_field(message, 11);
    const auto rrn = find_field(message, 37);
    if (!stan || stan->empty() || !rrn || rrn->empty()) {
        log("Skipping persistence: missing STAN (DE11) or RRN (DE37)");
        return;
    }

    const std::string tx_date = derive_transaction_date(find_field(message, 13));
    const std::string now_ts = utc_now_iso8601();

    auto tx = db->begin_transaction();

    if (is_request) {
        // Avoid duplicating an existing PENDING row for the same operation + correlation key.
        auto check_stmt = db->prepare(
            "SELECT id FROM transactions "
            "WHERE stan = :stan AND rrn = :rrn AND transaction_date = :day AND operation = :op "
            "ORDER BY id DESC LIMIT 1;");
        check_stmt.bind(":stan", *stan);
        check_stmt.bind(":rrn", *rrn);
        check_stmt.bind(":day", tx_date);
        check_stmt.bind(":op", *operation);

        if (!check_stmt.step()) {
            const auto de4 = find_field(message, 4);
            std::optional<std::int64_t> amount_minor;
            if (de4 && !de4->empty()) {
                try {
                    amount_minor = std::stoll(*de4);
                } catch (...) {
                    amount_minor = std::nullopt;
                }
            }

            const auto currency = find_field(message, 49);
            const auto merchant_raw = find_field(message, 42);
            const std::optional<std::string> merchant_ref =
                merchant_raw ? std::optional<std::string>(trim_right(*merchant_raw)) : std::nullopt;

            auto ins_stmt = db->prepare(
                "INSERT INTO transactions ("
                "stan, rrn, transaction_date, cardholder_ref, merchant_ref, "
                "operation, amount_minor, currency, status, outcome_code, created_at, completed_at"
                ") VALUES ("
                ":stan, :rrn, :day, NULL, :merchant_ref, "
                ":op, :amount_minor, :currency, 'PENDING', NULL, :created_at, NULL"
                ");");

            ins_stmt.bind(":stan", *stan);
            ins_stmt.bind(":rrn", *rrn);
            ins_stmt.bind(":day", tx_date);
            if (merchant_ref) {
                ins_stmt.bind(":merchant_ref", *merchant_ref);
            } else {
                ins_stmt.bind_null(5);
            }
            ins_stmt.bind(":op", *operation);
            if (amount_minor) {
                ins_stmt.bind(":amount_minor", *amount_minor);
            } else {
                ins_stmt.bind_null(7);
            }
            if (currency && !currency->empty()) {
                ins_stmt.bind(":currency", *currency);
            } else {
                ins_stmt.bind_null(8);
            }
            ins_stmt.bind(":created_at", now_ts);

            ins_stmt.step();
        }
    } else {
        const auto de39 = find_field(message, 39);
        const std::string outcome = de39.value_or("");
        const std::string new_status = (outcome == "00") ? "APPROVED" : "DECLINED";

        // Update the matching PENDING row for this operation and STAN + RRN + transaction_date.
        auto upd_stmt = db->prepare(
            "UPDATE transactions "
            "SET status = :status, outcome_code = :outcome, completed_at = :completed_at "
            "WHERE id = ("
            "  SELECT id FROM transactions "
            "  WHERE stan = :stan AND rrn = :rrn AND transaction_date = :day "
            "    AND operation = :op AND status = 'PENDING' "
            "  ORDER BY id DESC LIMIT 1"
            ");");

        upd_stmt.bind(":status", new_status);
        if (!outcome.empty()) {
            upd_stmt.bind(":outcome", outcome);
        } else {
            upd_stmt.bind_null(2);
        }
        upd_stmt.bind(":completed_at", now_ts);
        upd_stmt.bind(":stan", *stan);
        upd_stmt.bind(":rrn", *rrn);
        upd_stmt.bind(":day", tx_date);
        upd_stmt.bind(":op", *operation);

        upd_stmt.step();
    }

    tx.commit();
}

} // namespace

void Session::observe_frames(std::string& pending, const char* data, std::size_t size, const char* direction) {
    constexpr std::size_t header_size = 2;
    constexpr std::size_t max_frame_size = 65535;
    pending.append(data, size);
    static const Iso8583Parser parser{};

    while (pending.size() >= header_size) {
        const auto b0 = static_cast<unsigned char>(pending[0]);
        const auto b1 = static_cast<unsigned char>(pending[1]);
        const std::size_t length = (static_cast<std::size_t>(b0) << 8U) | b1;
        if (length == 0 || length > max_frame_size) {
            log(std::string(direction) + " invalid frame length");
            pending.clear();
            return;
        }
        if (pending.size() - header_size < length) {
            return;
        }
        const std::string payload = pending.substr(header_size, length);
        try {
            const auto message = parser.parse(payload);
            try {
                persist_financial_message(message);
            } catch (const std::exception& db_err) {
                log(std::string(direction) + " persistence error: " + db_err.what());
            }
            const auto count = std::count(message.present.begin(), message.present.end(), true);
            log(std::string(direction) + " ISO8583 MTI=" + message.mti + " fields=" + std::to_string(count));
        } catch (const ParseError& error) {
            log(std::string(direction) + " unparsed ISO8583 frame: " + error.what());
        }
        pending.erase(0, header_size + length);
    }
}

Session::Session(asio::io_context& io, tcp::endpoint destination)
    : client_(io), authorizer_(io), destination_(destination) {}

tcp::socket& Session::client() { return client_; }

void Session::start() {
    boost::system::error_code error;
    authorizer_.connect(destination_, error);
    if (error) {
        log("Authorizer connection failed: " + error.message());
        stop();
        return;
    }
    read_client();
    read_authorizer();
}

void Session::read_client() {
    auto self = shared_from_this();
    client_.async_read_some(asio::buffer(to_authorizer_), [self](const boost::system::error_code& error, std::size_t bytes) {
        if (self->stopped_) return;
        if (error == asio::error::eof) {
            self->client_eof_ = true;
            self->half_close(self->authorizer_);
            self->finish_if_done();
        } else if (error) {
            self->stop();
        } else {
            self->observe_frames(self->pending_requests_, self->to_authorizer_.data(), bytes, "request");
            asio::async_write(self->authorizer_, asio::buffer(self->to_authorizer_.data(), bytes), [self](const boost::system::error_code& write_error, std::size_t) {
                if (write_error) self->stop();
                else if (!self->stopped_) self->read_client();
            });
        }
    });
}

void Session::read_authorizer() {
    auto self = shared_from_this();
    authorizer_.async_read_some(asio::buffer(to_client_), [self](const boost::system::error_code& error, std::size_t bytes) {
        if (self->stopped_) return;
        if (error == asio::error::eof) {
            self->authorizer_eof_ = true;
            self->half_close(self->client_);
            self->finish_if_done();
        } else if (error) {
            self->stop();
        } else {
            self->observe_frames(self->pending_responses_, self->to_client_.data(), bytes, "response");
            asio::async_write(self->client_, asio::buffer(self->to_client_.data(), bytes), [self](const boost::system::error_code& write_error, std::size_t) {
                if (write_error) self->stop();
                else if (!self->stopped_) self->read_authorizer();
            });
        }
    });
}

void Session::half_close(tcp::socket& socket) {
    boost::system::error_code ignored;
    socket.shutdown(tcp::socket::shutdown_send, ignored);
}

void Session::finish_if_done() { if (client_eof_ && authorizer_eof_) stop(); }

void Session::stop() {
    if (stopped_) return;
    stopped_ = true;
    boost::system::error_code ignored;
    client_.close(ignored);
    authorizer_.close(ignored);
}

void serve_client(tcp::socket::native_handle_type fd, tcp::endpoint destination) {
    try {
        asio::io_context io;
        auto session = std::make_shared<Session>(io, destination);
        boost::system::error_code error;
        session->client().assign(tcp::v4(), fd, error);
        if (error) {
            ::close(fd);
            throw std::runtime_error("Socket assignment: " + error.message());
        }
        session->start();
        io.run();
    } catch (const std::exception& error) {
        log(std::string("Session failure: ") + error.what());
    }
}

}