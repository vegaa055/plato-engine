#include <plato/core/id.hpp>

#include <random>

namespace plato {
namespace {

constexpr int hex_value(char ch) noexcept {
    if (ch >= '0' && ch <= '9') {
        return ch - '0';
    }
    if (ch >= 'a' && ch <= 'f') {
        return ch - 'a' + 10;
    }
    if (ch >= 'A' && ch <= 'F') {
        return ch - 'A' + 10;
    }
    return -1;
}

constexpr bool is_dash_position(usize index) noexcept {
    return index == 8 || index == 13 || index == 18 || index == 23;
}

std::mt19937_64& uuid_engine() {
    thread_local std::mt19937_64 engine = [] {
        std::random_device device;
        std::seed_seq seed{device(), device(), device(), device(),
                           device(), device(), device(), device()};
        return std::mt19937_64(seed);
    }();
    return engine;
}

} // namespace

Uuid Uuid::generate() {
    auto& engine = uuid_engine();
    const u64 high = engine();
    const u64 low = engine();

    Bytes bytes{};
    for (usize i = 0; i < 8; ++i) {
        const usize shift = 56 - (8 * i);
        bytes[i] = static_cast<u8>(high >> shift);
        bytes[8 + i] = static_cast<u8>(low >> shift);
    }
    bytes[6] = static_cast<u8>((bytes[6] & 0x0FU) | 0x40U); // version 4
    bytes[8] = static_cast<u8>((bytes[8] & 0x3FU) | 0x80U); // RFC 9562 variant
    return from_bytes(bytes);
}

Result<Uuid> Uuid::parse(std::string_view text) {
    constexpr usize canonical_length = 36;
    if (text.size() != canonical_length) {
        return fail(ErrorCode::InvalidArgument, "UUID must be {} characters, got {}",
                    canonical_length, text.size());
    }

    Bytes bytes{};
    usize out = 0;
    for (usize i = 0; i < text.size();) {
        if (is_dash_position(i)) {
            if (text[i] != '-') {
                return fail(ErrorCode::InvalidArgument, "expected '-' at position {} in '{}'", i,
                            text);
            }
            ++i;
            continue;
        }
        const int high = hex_value(text[i]);
        const int low = hex_value(text[i + 1]);
        if (high < 0 || low < 0) {
            return fail(ErrorCode::InvalidArgument, "invalid hex digit at position {} in '{}'", i,
                        text);
        }
        bytes[out++] = static_cast<u8>((high << 4) | low);
        i += 2;
    }
    return from_bytes(bytes);
}

std::string Uuid::to_string() const {
    constexpr std::string_view digits = "0123456789abcdef";
    std::string text;
    text.reserve(36);
    for (usize i = 0; i < bytes_.size(); ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) {
            text.push_back('-');
        }
        text.push_back(digits[static_cast<usize>(bytes_[i] >> 4U)]);
        text.push_back(digits[static_cast<usize>(bytes_[i] & 0x0FU)]);
    }
    return text;
}

} // namespace plato
