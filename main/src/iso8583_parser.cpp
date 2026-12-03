#include "iso8583_parser.hpp"

#include <cctype>
#include <utility>

namespace payment_gateway {

namespace {

int hex_nibble(char ch) {
    if (ch >= '0' && ch <= '9') {
        return ch - '0';
    }
    if (ch >= 'a' && ch <= 'f') {
        return 10 + (ch - 'a');
    }
    if (ch >= 'A' && ch <= 'F') {
        return 10 + (ch - 'A');
    }
    throw ParseError("invalid hexadecimal character in ISO 8583 bitmap");
}

std::string parse_var_field(const std::string& wire,
                            std::size_t& offset,
                            std::size_t prefix_digits,
                            std::size_t maximum) {
    if (offset > wire.size() || prefix_digits > wire.size() - offset) {
        throw ParseError("truncated variable-length prefix");
    }

    std::size_t declared_length = 0;
    for (std::size_t i = 0; i < prefix_digits; ++i) {
        const unsigned char ch = static_cast<unsigned char>(wire[offset + i]);
        if (!std::isdigit(ch)) {
            throw ParseError("non-digit character in variable-length prefix");
        }
        declared_length = declared_length * 10 + static_cast<std::size_t>(ch - '0');
    }

    if (declared_length > maximum) {
        throw ParseError("variable-length field exceeds configured maximum");
    }

    offset += prefix_digits;
    return Iso8583Parser::parse_fixed(wire, offset, declared_length);
}

void decode_bitmap_block(const std::string& wire,
                         std::size_t& offset,
                         std::size_t base_de,
                         Iso8583Parser::PresenceMap& present,
                         bool& secondary_flag_out) {
    secondary_flag_out = false;
    const std::string hex = Iso8583Parser::parse_fixed(wire, offset, 16);

    for (std::size_t i = 0; i < 16; ++i) {
        const int nibble = hex_nibble(hex[i]);
        for (int bit = 0; bit < 4; ++bit) {
            const bool is_set = ((nibble >> (3 - bit)) & 0x1) != 0;
            const std::size_t de = base_de + i * 4 + static_cast<std::size_t>(bit);
            if (de == 1) {
                secondary_flag_out = is_set;
                present[1] = false;
            } else if (de <= 128) {
                present[de] = is_set;
            }
        }
    }
}

} // namespace

Iso8583Parser::Iso8583Parser(FieldTable fields)
    : fields_(std::move(fields)) {}

Iso8583Parser::FieldTable Iso8583Parser::nibss_fields() {
    FieldTable table{};

    // NIBSS POS v1.16 common Data Elements (ASCII wire representation)
    table[2] = {FieldFormat::llvar, 19};    // Primary Account Number (PAN)
    table[3] = {FieldFormat::fixed, 6};     // Processing Code
    table[4] = {FieldFormat::fixed, 12};    // Transaction Amount
    table[7] = {FieldFormat::fixed, 10};    // Transmission Date and Time
    table[11] = {FieldFormat::fixed, 6};    // System Trace Audit Number (STAN)
    table[12] = {FieldFormat::fixed, 6};    // Local Transaction Time
    table[13] = {FieldFormat::fixed, 4};    // Local Transaction Date
    table[14] = {FieldFormat::fixed, 4};    // Expiration Date
    table[18] = {FieldFormat::fixed, 4};    // Merchant Category Code (MCC)
    table[22] = {FieldFormat::fixed, 3};    // POS Entry Mode
    table[23] = {FieldFormat::fixed, 3};    // Card Sequence Number
    table[25] = {FieldFormat::fixed, 2};    // POS Condition Code
    table[26] = {FieldFormat::fixed, 2};    // POS PIN Capture Code
    table[28] = {FieldFormat::fixed, 9};    // Transaction Fee Amount
    table[32] = {FieldFormat::llvar, 11};   // Acquiring Institution ID Code
    table[35] = {FieldFormat::llvar, 37};   // Track 2 Data
    table[37] = {FieldFormat::fixed, 12};   // Retrieval Reference Number
    table[38] = {FieldFormat::fixed, 6};    // Authorization Identification Response
    table[39] = {FieldFormat::fixed, 2};    // Response Code
    table[40] = {FieldFormat::fixed, 3};    // Service Restriction Code
    table[41] = {FieldFormat::fixed, 8};    // Card Acceptor Terminal ID
    table[42] = {FieldFormat::fixed, 15};   // Card Acceptor ID Code
    table[43] = {FieldFormat::fixed, 40};   // Card Acceptor Name/Location
    table[49] = {FieldFormat::fixed, 3};    // Transaction Currency Code
    table[52] = {FieldFormat::fixed, 16};   // PIN Data (ASCII-hex block)
    table[53] = {FieldFormat::fixed, 16};   // Security Related Control Info
    table[54] = {FieldFormat::lllvar, 120}; // Additional Amounts
    table[55] = {FieldFormat::lllvar, 255}; // ICC System Related Data (EMV)
    table[56] = {FieldFormat::lllvar, 999}; // Message Reason Code
    table[59] = {FieldFormat::lllvar, 999}; // Transport / Echo Data
    table[60] = {FieldFormat::lllvar, 999}; // Reserved Private
    table[62] = {FieldFormat::lllvar, 999}; // Reserved Private
    table[64] = {FieldFormat::fixed, 16};   // Primary MAC (ASCII-hex)
    table[123] = {FieldFormat::lllvar, 999}; // POS Data Code
    table[124] = {FieldFormat::lllvar, 999}; // POS / NFC Data
    table[128] = {FieldFormat::fixed, 16};  // Secondary MAC (ASCII-hex)

    return table;
}

std::string Iso8583Parser::parse_fixed(const std::string& wire,
                                       std::size_t& offset,
                                       std::size_t length) {
    if (offset > wire.size() || length > wire.size() - offset) {
        throw ParseError("truncated FIXED field");
    }

    std::string value = wire.substr(offset, length);
    offset += length;
    return value;
}

std::string Iso8583Parser::parse_llvar(const std::string& wire,
                                       std::size_t& offset,
                                       std::size_t maximum) {
    return parse_var_field(wire, offset, 2, maximum);
}

std::string Iso8583Parser::parse_lllvar(const std::string& wire,
                                        std::size_t& offset,
                                        std::size_t maximum) {
    return parse_var_field(wire, offset, 3, maximum);
}

Iso8583Parser::PresenceMap Iso8583Parser::parse_bitmaps(
    const std::string& wire, std::size_t& offset) {
    PresenceMap present{};
    bool has_secondary = false;

    decode_bitmap_block(wire, offset, 1, present, has_secondary);
    if (has_secondary) {
        bool ignored_tertiary = false;
        decode_bitmap_block(wire, offset, 65, present, ignored_tertiary);
    }

    return present;
}

ParsedMessage Iso8583Parser::parse(const std::string& payload) const {
    std::size_t offset = 0;
    ParsedMessage message{};

    message.mti = parse_fixed(payload, offset, 4);
    message.present = parse_bitmaps(payload, offset);

    for (std::size_t de = 2; de <= 128; ++de) {
        if (!message.present[de]) {
            continue;
        }

        const FieldSpec& spec = fields_[de];
        switch (spec.format) {
            case FieldFormat::fixed:
                message.fields[de] = parse_fixed(payload, offset, spec.maximum);
                break;
            case FieldFormat::llvar:
                message.fields[de] = parse_llvar(payload, offset, spec.maximum);
                break;
            case FieldFormat::lllvar:
                message.fields[de] = parse_lllvar(payload, offset, spec.maximum);
                break;
            case FieldFormat::unused:
            default:
                throw ParseError("unsupported or unconfigured ISO 8583 data element");
        }
    }

    if (offset != payload.size()) {
        throw ParseError("unexpected trailing bytes after ISO 8583 payload");
    }

    return message;
}

} // namespace payment_gateway