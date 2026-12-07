#include "session.hpp"
#include "database.hpp"
#include "iso8583_parser.hpp"
#include "logger.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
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
#include <utility>

namespace payment_gateway {

namespace {

constexpr std::size_t kHeaderSize = 2;
constexpr std::size_t kMaxFrameSize = 65535;
constexpr std::int64_t kMaxAmountMinor = 1000000;
constexpr std::size_t kMerchantIdWidth = 15;

enum class PolicyOutcome {
    Allow,
    RejectFormatError,   // DE39 = "30"
    RejectAmountLimit,   // DE39 = "61"
    RejectInvalidPan,    // DE39 = "14"
    RejectUnknownMerchant // DE39 = "03"
};

std::optional<std::string> find_field(const ParsedMessage& message, int de) {
    if (de <= 0 || static_cast<std::size_t>(de) >= message.present.size()) {
        return std::nullopt;
    }
    if (!message.present[static_cast<std::size_t>(de)]) {
        return std::nullopt;
    }
    if (static_cast<std::size_t>(de) < message.fields.size()) {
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

bool is_all_digits(std::string_view value) {
    if (value.empty()) {
        return false;
    }
    for (unsigned char ch : value) {
        if (!std::isdigit(ch)) {
            return false;
        }
    }
    return true;
}

bool passes_luhn(std::string_view pan) {
    if (pan.size() < 12 || pan.size() > 19 || !is_all_digits(pan)) {
        return false;
    }
    int sum = 0;
    bool double_next = false;
    for (std::size_t i = pan.size(); i > 0; --i) {
        int digit = pan[i - 1] - '0';
        if (double_next) {
            digit *= 2;
            if (digit > 9) {
                digit -= 9;
            }
        }
        sum += digit;
        double_next = !double_next;
    }
    return (sum % 10) == 0;
}

std::optional<std::int64_t> parse_amount_minor(std::string_view de4) {
    if (de4.size() != 12 || !is_all_digits(de4)) {
        return std::nullopt;
    }
    try {
        const long long val = std::stoll(std::string(de4));
        if (val < 0) {
            return std::nullopt;
        }
        return static_cast<std::int64_t>(val);
    } catch (...) {
        return std::nullopt;
    }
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

    if (de13_mmdd && de13_mmdd->size() == 4 && is_all_digits(*de13_mmdd)) {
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

bool is_merchant_authorized(Database& db, std::string_view de42) {
    if (de42.size() != kMerchantIdWidth) {
        return false;
    }
    auto stmt = db.prepare(
        "SELECT 1 FROM authorized_merchants "
        "WHERE merchant_ref = :mid LIMIT 1;");
    stmt.bind(":mid", de42);
    return stmt.step();
}

PolicyOutcome evaluate_policy(const ParsedMessage& message) {
    if (message.mti != "0100" && message.mti != "0200") {
        return PolicyOutcome::Allow;
    }

    const auto de4 = find_field(message, 4);
    const auto de2 = find_field(message, 2);
    const auto de42 = find_field(message, 42);

    if (!de4 || de4->empty() || !de2 || de2->empty() || !de42 || de42->empty()) {
        return PolicyOutcome::RejectFormatError;
    }

    const auto amount_minor = parse_amount_minor(*de4);
    if (!amount_minor) {
        return PolicyOutcome::RejectFormatError;
    }
    if (*amount_minor >= kMaxAmountMinor) {
        return PolicyOutcome::RejectAmountLimit;
    }

    if (!passes_luhn(*de2)) {
        return PolicyOutcome::RejectInvalidPan;
    }

    if (de42->size() != kMerchantIdWidth) {
        return PolicyOutcome::RejectFormatError;
    }

    Database* db = worker_database();
    if (!db) {
        throw DatabaseError("ISO8583_DB_PATH is not configured");
    }
    if (!is_merchant_authorized(*db, *de42)) {
        return PolicyOutcome::RejectUnknownMerchant;
    }

    return PolicyOutcome::Allow;
}

std::string format_hex_bitmap_64(const std::array<bool, 129>& present) {
    constexpr char kHex[] = "0123456789ABCDEF";
    std::string hex(16, '0');
    for (std::size_t nibble = 0; nibble < 16; ++nibble) {
        unsigned bits = 0;
        for (unsigned bit = 0; bit < 4; ++bit) {
            const std::size_t de = nibble * 4U + bit + 1U;
            if (de >= 2 && de <= 64 && present[de]) {
                bits |= (1U << (3U - bit));
            }
        }
        hex[nibble] = kHex[bits];
    }
    return hex;
}

std::string pad_decimal(std::size_t value, std::size_t width) {
    std::string s = std::to_string(value);
    if (s.size() >= width) {
        return s;
    }
    return std::string(width - s.size(), '0') + s;
}

std::optional<std::string> build_local_rejection_payload(
    const Iso8583Parser& codec,
    const ParsedMessage& request,
    std::string_view de39_code) {
    (void)codec;
    std::string response_mti;
    if (request.mti == "0100") {
        response_mti = "0110";
    } else if (request.mti == "0200") {
        response_mti = "0210";
    } else {
        return std::nullopt;
    }

    if (de39_code.size() != 2) {
        return std::nullopt;
    }

    const auto specs = Iso8583Parser::nibss_fields();
    std::array<bool, 129> resp_present{};
    std::array<std::string, 129> resp_fields{};

    constexpr int kEchoFields[] = {3, 4, 7, 11, 12, 13, 37, 41, 42, 49};
    for (int de : kEchoFields) {
        const auto val = find_field(request, de);
        if (val && !val->empty()) {
            const auto idx = static_cast<std::size_t>(de);
            const auto& spec = specs[idx];
            if (spec.format == FieldFormat::fixed && val->size() == spec.maximum) {
                resp_present[idx] = true;
                resp_fields[idx] = *val;
            } else if (spec.format != FieldFormat::fixed && spec.format != FieldFormat::unused &&
                       val->size() <= spec.maximum) {
                resp_present[idx] = true;
                resp_fields[idx] = *val;
            }
        }
    }

    resp_present[39] = true;
    resp_fields[39] = std::string(de39_code);

    std::string body;
    for (std::size_t de = 2; de <= 64; ++de) {
        if (!resp_present[de]) {
            continue;
        }
        const auto& spec = specs[de];
        const std::string& val = resp_fields[de];
        switch (spec.format) {
            case FieldFormat::fixed:
                if (val.size() != spec.maximum) {
                    return std::nullopt;
                }
                body.append(val);
                break;
            case FieldFormat::llvar:
                if (val.size() > spec.maximum || val.size() > 99) {
                    return std::nullopt;
                }
                body.append(pad_decimal(val.size(), 2));
                body.append(val);
                break;
            case FieldFormat::lllvar:
                if (val.size() > spec.maximum || val.size() > 999) {
                    return std::nullopt;
                }
                body.append(pad_decimal(val.size(), 3));
                body.append(val);
                break;
            case FieldFormat::llllvar:
                if (val.size() > spec.maximum || val.size() > 9999) {
                    return std::nullopt;
                }
                body.append(pad_decimal(val.size(), 4));
                body.append(val);
                break;
            case FieldFormat::unused:
                return std::nullopt;
        }
    }

    return response_mti + format_hex_bitmap_64(resp_present) + body;
}

void persist_local_rejection(const ParsedMessage& message, std::string_view de39_code) {
    Database* db = worker_database();
    if (!db) {
        return;
    }

    bool is_request = false;
    const auto operation = classify_operation(message.mti, is_request);
    if (!operation || !is_request) {
        return;
    }

    const auto stan = find_field(message, 11);
    const auto rrn = find_field(message, 37);
    if (!stan || stan->empty() || !rrn || rrn->empty()) {
        log("Skipping local rejection persistence: missing STAN (DE11) or RRN (DE37)");
        return;
    }

    const std::string tx_date = derive_transaction_date(find_field(message, 13));
    const std::string now_ts = utc_now_iso8601();
    const auto de4 = find_field(message, 4);
    const auto amount_minor = (de4 && !de4->empty()) ? parse_amount_minor(*de4) : std::nullopt;
    const auto currency = find_field(message, 49);
    const auto merchant_raw = find_field(message, 42);
    const std::optional<std::string> merchant_ref =
        merchant_raw ? std::optional<std::string>(trim_right(*merchant_raw)) : std::nullopt;

    auto tx = db->begin_transaction();

    auto find_stmt = db->prepare(
        "SELECT id FROM transactions "
        "WHERE stan = :stan AND rrn = :rrn AND transaction_date = :day AND operation = :op "
        "ORDER BY id DESC LIMIT 1;");
    find_stmt.bind(":stan", *stan);
    find_stmt.bind(":rrn", *rrn);
    find_stmt.bind(":day", tx_date);
    find_stmt.bind(":op", *operation);

    if (find_stmt.step()) {
        const std::int64_t row_id = find_stmt.column_int64(0);
        auto upd_stmt = db->prepare(
            "UPDATE transactions "
            "SET status = 'DECLINED', outcome_code = :outcome, completed_at = :completed_at "
            "WHERE id = :id;");
        upd_stmt.bind(":outcome", de39_code);
        upd_stmt.bind(":completed_at", now_ts);
        upd_stmt.bind(":id", row_id);
        upd_stmt.step();
    } else {
        auto ins_stmt = db->prepare(
            "INSERT INTO transactions ("
            "stan, rrn, transaction_date, cardholder_ref, merchant_ref, "
            "operation, amount_minor, currency, status, outcome_code, created_at, completed_at"
            ") VALUES ("
            ":stan, :rrn, :day, NULL, :merchant_ref, "
            ":op, :amount_minor, :currency, 'DECLINED', :outcome, :created_at, :completed_at"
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
        ins_stmt.bind(":outcome", de39_code);
        ins_stmt.bind(":created_at", now_ts);
        ins_stmt.bind(":completed_at", now_ts);
        ins_stmt.step();
    }

    tx.commit();
}

void persist_financial_message(const ParsedMessage& message) {
    Database* db = worker_database();
    if (!db) {
        return;
    }

    bool is_request = false;
    const auto operation = classify_operation(message.mti, is_request);
    if (!operation) {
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
            const auto amount_minor = (de4 && !de4->empty()) ? parse_amount_minor(*de4) : std::nullopt;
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

std::string wrap_length_frame(const std::string& payload) {
    const auto len = static_cast<unsigned>(payload.size());
    std::string frame;
    frame.reserve(kHeaderSize + payload.size());
    frame.push_back(static_cast<char>((len >> 8U) & 0xffU));
    frame.push_back(static_cast<char>(len & 0xffU));
    frame.append(payload);
    return frame;
}

}  // namespace

void Session::observe_responses(const char* data, std::size_t size) {
    pending_responses_.append(data, size);
    static const Iso8583Parser parser{};

    while (pending_responses_.size() >= kHeaderSize) {
        const auto b0 = static_cast<unsigned char>(pending_responses_[0]);
        const auto b1 = static_cast<unsigned char>(pending_responses_[1]);
        const std::size_t length = (static_cast<std::size_t>(b0) << 8U) | b1;
        if (length == 0 || length > kMaxFrameSize) {
            log("response invalid frame length");
            pending_responses_.clear();
            return;
        }
        if (pending_responses_.size() - kHeaderSize < length) {
            return;
        }

        const std::string payload = pending_responses_.substr(kHeaderSize, length);
        try {
            const auto message = parser.parse(payload);
            try {
                persist_financial_message(message);
            } catch (const std::exception& db_err) {
                log(std::string("response persistence error: ") + db_err.what());
            }
            const auto count = std::count(message.present.begin(), message.present.end(), true);
            log("response ISO8583 MTI=" + message.mti + " fields=" + std::to_string(count));
        } catch (const ParseError& error) {
            log(std::string("response unparsed ISO8583 frame: ") + error.what());
        }
        pending_responses_.erase(0, kHeaderSize + length);
    }
}

void Session::process_pending_requests() {
    static const Iso8583Parser parser{};

    while (pending_requests_.size() >= kHeaderSize && !stopped_) {
        const auto b0 = static_cast<unsigned char>(pending_requests_[0]);
        const auto b1 = static_cast<unsigned char>(pending_requests_[1]);
        const std::size_t length = (static_cast<std::size_t>(b0) << 8U) | b1;

        if (length == 0 || length > kMaxFrameSize) {
            log("request invalid frame length");
            stop();
            return;
        }
        if (pending_requests_.size() - kHeaderSize < length) {
            return;
        }

        const std::string frame = pending_requests_.substr(0, kHeaderSize + length);
        const std::string payload = pending_requests_.substr(kHeaderSize, length);
        pending_requests_.erase(0, kHeaderSize + length);

        ParsedMessage message{};
        try {
            message = parser.parse(payload);
        } catch (const ParseError& error) {
            log(std::string("request unparsed ISO8583 frame: ") + error.what());
            stop();
            return;
        }

        PolicyOutcome outcome = PolicyOutcome::Allow;
        try {
            outcome = evaluate_policy(message);
        } catch (const std::exception& err) {
            log(std::string("request policy evaluation error: ") + err.what());
            stop();
            return;
        }

        if (outcome == PolicyOutcome::Allow) {
            try {
                persist_financial_message(message);
            } catch (const std::exception& db_err) {
                log(std::string("request persistence error: ") + db_err.what());
            }
            const auto count = std::count(message.present.begin(), message.present.end(), true);
            log("request ISO8583 MTI=" + message.mti + " fields=" + std::to_string(count) + " status=FORWARD");
            enqueue_authorizer_frame(frame);
            continue;
        }

        std::string_view de39 = "30";
        switch (outcome) {
            case PolicyOutcome::RejectFormatError:
                de39 = "30";
                break;
            case PolicyOutcome::RejectAmountLimit:
                de39 = "61";
                break;
            case PolicyOutcome::RejectInvalidPan:
                de39 = "14";
                break;
            case PolicyOutcome::RejectUnknownMerchant:
                de39 = "03";
                break;
            case PolicyOutcome::Allow:
                break;
        }

        try {
            persist_local_rejection(message, de39);
        } catch (const std::exception& db_err) {
            log(std::string("local rejection persistence error: ") + db_err.what());
        }

        log("request ISO8583 MTI=" + message.mti + " status=DECLINED DE39=" + std::string(de39));

        const auto rejection_payload = build_local_rejection_payload(parser, message, de39);
        if (!rejection_payload) {
            stop();
            return;
        }
        enqueue_client_frame(*rejection_payload);
    }
}

void Session::enqueue_client_frame(const std::string& payload) {
    if (stopped_) {
        return;
    }
    client_write_queue_.push_back(wrap_length_frame(payload));
    flush_client_writes();
}

void Session::flush_client_writes() {
    if (stopped_ || writing_client_ || client_write_queue_.empty()) {
        return;
    }
    writing_client_ = true;
    auto self = shared_from_this();
    asio::async_write(
        client_,
        asio::buffer(client_write_queue_.front()),
        [self](const boost::system::error_code& error, std::size_t) {
            self->writing_client_ = false;
            if (self->stopped_) {
                return;
            }
            if (error) {
                self->stop();
                return;
            }
            self->client_write_queue_.pop_front();
            self->flush_client_writes();
        });
}

void Session::enqueue_authorizer_frame(const std::string& frame) {
    if (stopped_) {
        return;
    }
    authorizer_write_queue_.push_back(frame);
    flush_authorizer_writes();
}

void Session::flush_authorizer_writes() {
    if (stopped_ || writing_authorizer_ || authorizer_write_queue_.empty()) {
        return;
    }
    writing_authorizer_ = true;
    auto self = shared_from_this();
    asio::async_write(
        authorizer_,
        asio::buffer(authorizer_write_queue_.front()),
        [self](const boost::system::error_code& error, std::size_t) {
            self->writing_authorizer_ = false;
            if (self->stopped_) {
                return;
            }
            if (error) {
                self->stop();
                return;
            }
            self->authorizer_write_queue_.pop_front();
            self->flush_authorizer_writes();
        });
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
    client_.async_read_some(
        asio::buffer(to_authorizer_),
        [self](const boost::system::error_code& error, std::size_t bytes) {
            if (self->stopped_) {
                return;
            }
            if (error == asio::error::eof) {
                self->client_eof_ = true;
                self->half_close(self->authorizer_);
                self->finish_if_done();
            } else if (error) {
                self->stop();
            } else {
                self->pending_requests_.append(self->to_authorizer_.data(), bytes);
                self->process_pending_requests();
                if (!self->stopped_) {
                    self->read_client();
                }
            }
        });
}

void Session::read_authorizer() {
    auto self = shared_from_this();
    authorizer_.async_read_some(
        asio::buffer(to_client_),
        [self](const boost::system::error_code& error, std::size_t bytes) {
            if (self->stopped_) {
                return;
            }
            if (error == asio::error::eof) {
                self->authorizer_eof_ = true;
                self->half_close(self->client_);
                self->finish_if_done();
            } else if (error) {
                log("Authorizer read error: " + error.message());
                self->stop();
            } else {
                self->observe_responses(self->to_client_.data(), bytes);
                self->client_write_queue_.emplace_back(self->to_client_.data(), bytes);
                self->flush_client_writes();
                if (!self->stopped_) {
                    self->read_authorizer();
                }
            }
        });
}

void Session::half_close(tcp::socket& socket) {
    boost::system::error_code ignored;
    socket.shutdown(tcp::socket::shutdown_send, ignored);
}

void Session::finish_if_done() {
    if (client_eof_ && authorizer_eof_ && client_write_queue_.empty() && authorizer_write_queue_.empty()) {
        stop();
    }
}

void Session::stop() {
    if (stopped_) {
        return;
    }
    stopped_ = true;
    client_write_queue_.clear();
    authorizer_write_queue_.clear();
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