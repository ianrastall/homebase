#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace chesscore::detail {

// XXH64 with seed 0, fed in parts. It finds damage, not tampering.
class Hash64 {
public:
    void add(std::string_view bytes) noexcept
    {
        size_ += bytes.size();
        if (kept_ != 0) {
            const auto taken = std::min(bytes.size(), rest_.size() - kept_);
            std::memcpy(rest_.data() + kept_, bytes.data(), taken);
            kept_ += taken;
            bytes.remove_prefix(taken);
            if (kept_ < rest_.size()) return;
            stripes({rest_.data(), rest_.size()});
            kept_ = 0;
        }
        const auto whole = bytes.size() / rest_.size() * rest_.size();
        stripes(bytes.substr(0, whole));
        kept_ = bytes.size() - whole;
        if (kept_ != 0) std::memcpy(rest_.data(), bytes.data() + whole, kept_);
    }

    [[nodiscard]] std::uint64_t value() const noexcept
    {
        auto hash = prime5;
        if (size_ >= rest_.size()) {
            hash = std::rotl(lanes_[0], 1) + std::rotl(lanes_[1], 7) + std::rotl(lanes_[2], 12) + std::rotl(lanes_[3], 18);
            for (const auto lane : lanes_) hash = (hash ^ round(0, lane)) * prime1 + prime4;
        }
        hash += size_;
        const char* at = rest_.data();
        auto left = kept_;
        for (; left >= 8; left -= 8, at += 8) hash = std::rotl(hash ^ round(0, load<std::uint64_t>(at)), 27) * prime1 + prime4;
        if (left >= 4) {
            hash = std::rotl(hash ^ load<std::uint32_t>(at) * prime1, 23) * prime2 + prime3;
            left -= 4;
            at += 4;
        }
        for (; left != 0; --left, ++at) hash = std::rotl(hash ^ static_cast<unsigned char>(*at) * prime5, 11) * prime1;
        hash = (hash ^ (hash >> 33)) * prime2;
        hash = (hash ^ (hash >> 29)) * prime3;
        return hash ^ (hash >> 32);
    }

private:
    static constexpr std::uint64_t prime1 = 0x9E3779B185EBCA87;
    static constexpr std::uint64_t prime2 = 0xC2B2AE3D27D4EB4F;
    static constexpr std::uint64_t prime3 = 0x165667B19E3779F9;
    static constexpr std::uint64_t prime4 = 0x85EBCA77C2B2AE63;
    static constexpr std::uint64_t prime5 = 0x27D4EB2F165667C5;

    template<typename Integer>
    [[nodiscard]] static std::uint64_t load(const char* bytes) noexcept
    {
        static_assert(std::endian::native == std::endian::little);
        Integer value;
        std::memcpy(&value, bytes, sizeof value);
        return value;
    }

    [[nodiscard]] static std::uint64_t round(std::uint64_t lane, std::uint64_t value) noexcept
    {
        return std::rotl(lane + value * prime2, 31) * prime1;
    }

    void stripes(std::string_view bytes) noexcept
    {
        auto [a, b, c, d] = lanes_;
        for (const auto *at = bytes.data(), *end = at + bytes.size(); at != end; at += 32) {
            a = round(a, load<std::uint64_t>(at));
            b = round(b, load<std::uint64_t>(at + 8));
            c = round(c, load<std::uint64_t>(at + 16));
            d = round(d, load<std::uint64_t>(at + 24));
        }
        lanes_ = {a, b, c, d};
    }

    std::array<std::uint64_t, 4> lanes_{prime1 + prime2, prime2, 0, 0 - prime1};
    std::array<char, 32> rest_{};
    std::size_t kept_ = 0;
    std::uint64_t size_ = 0;
};

[[nodiscard]] inline std::uint64_t hash64(std::string_view bytes) noexcept
{
    Hash64 hash;
    hash.add(bytes);
    return hash.value();
}

}
