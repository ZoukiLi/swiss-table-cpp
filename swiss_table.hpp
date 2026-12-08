#pragma once

#include <algorithm>
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <emmintrin.h>
#define SWISS_HAS_SSE2 1
#else
#define SWISS_HAS_SSE2 0
#endif

namespace swiss {
using Word = std::uint64_t;
using Byte = std::int8_t;
using Mask = std::uint16_t;
inline constexpr std::size_t width = 16;
inline constexpr Byte empty = -128;
inline constexpr Byte deleted = -2;

// SplitMix64 的可逆终结混合函数。各语言使用同样的无符号 64 位运算。
struct Mix64 {
    Word operator()(Word x) const noexcept {
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
        return x ^ (x >> 31);
    }
};

struct Scalar {
    static Mask match(const Byte* group, Byte wanted) noexcept {
        Mask bits = 0;
#ifdef _MSC_VER
#pragma loop(no_vector)
#endif
        for (unsigned lane = 0; lane < width; ++lane)
            if (group[lane] == wanted) bits |= Mask(1u << lane);
        return bits;
    }
};

#if SWISS_HAS_SSE2
struct Sse2 {
    static Mask match(const Byte* group, Byte wanted) noexcept {
        // lane i 对应返回值的第 i 位。只读控制字节，尚未访问完整键。
        const __m128i controls = _mm_loadu_si128(reinterpret_cast<const __m128i*>(group));
        const __m128i needle = _mm_set1_epi8(wanted);
        const __m128i equal = _mm_cmpeq_epi8(controls, needle);
        return static_cast<Mask>(_mm_movemask_epi8(equal));
    }
};
#endif

// 单线程 uint64 -> uint64。16 槽对齐分组，不需要尾部镜像或越界加载。
template<class Group, class Hash = Mix64>
class Table {
    struct Slot { Word key, value; };
    struct Position { std::size_t index; bool found; };
    static constexpr std::size_t absent = std::numeric_limits<std::size_t>::max();
    std::vector<Byte> controls_;
    std::vector<Slot> slots_;
    std::size_t live_ = 0;
    std::size_t tombstones_ = 0;
    Hash hash_;

    static std::size_t limit(std::size_t cap) { return cap - cap / 8; }
    static std::size_t grow(std::size_t cap) {
        if (cap > std::numeric_limits<std::size_t>::max() / 2)
            throw std::length_error("table capacity overflow");
        return cap * 2;
    }

    template<bool inserting>
    Position probe(Word key, Word hash) const {
        const Byte h2 = static_cast<Byte>(hash & 0x7f);
        const auto group_mask = controls_.size() / width - 1;
        std::size_t group = static_cast<std::size_t>(hash >> 7) & group_mask;
        std::size_t first_deleted = absent;
        for (std::size_t step = 1; ; ++step) {
            const auto base = group * width;
            const Byte* ctrl = controls_.data() + base;
            Mask candidates = Group::match(ctrl, h2);
            while (candidates) {
                const auto i = base + std::countr_zero(candidates);
                if (slots_[i].key == key) return {i, true};
                candidates &= static_cast<Mask>(candidates - 1); // 清掉最右边的 1
            }
            if constexpr (inserting) {
                if (first_deleted == absent) {
                    const Mask holes = Group::match(ctrl, deleted);
                    if (holes) first_deleted = base + std::countr_zero(holes);
                }
            }
            const Mask free = Group::match(ctrl, empty);
            if (free) {
                if constexpr (inserting)
                    return {first_deleted != absent ? first_deleted : base + std::countr_zero(free), false};
                return {absent, false};
            }
            // 组数是 2 的幂。三角数偏移 0,1,3,6,... 遍历全部组。
            assert(step <= group_mask);
            group = (group + step) & group_mask;
        }
    }

    void rehash(std::size_t capacity) {
        Table rebuilt(0, hash_);
        rebuilt.controls_.assign(capacity, empty);
        rebuilt.slots_.resize(capacity);
        for (std::size_t i = 0; i < controls_.size(); ++i) {
            if (controls_[i] >= 0) rebuilt.insert_or_assign(slots_[i].key, slots_[i].value);
        }
        controls_.swap(rebuilt.controls_);
        slots_.swap(rebuilt.slots_);
        tombstones_ = 0;
    }

public:
    explicit Table(std::size_t expected = 0, Hash hash = {}) : hash_(hash) {
        std::size_t cap = width;
        while (limit(cap) < expected) cap = grow(cap);
        controls_.assign(cap, empty);
        slots_.resize(cap);
    }
    Table(const Table&) = delete;
    Table& operator=(const Table&) = delete;
    std::size_t size() const { return live_; }
    std::size_t capacity() const { return controls_.size(); }
    std::size_t tombstones() const { return tombstones_; }

    // 返回值的指针在扩容、重建或删除该键后失效。
    const Word* find(Word key) const {
        const auto pos = probe<false>(key, hash_(key));
        return pos.found ? &slots_[pos.index].value : nullptr;
    }
    bool insert_or_assign(Word key, Word value) {
        const Word hash = hash_(key);
        auto pos = probe<true>(key, hash);
        if (pos.found) {
            slots_[pos.index].value = value;
            return false;
        }
        if (controls_[pos.index] == empty && live_ + tombstones_ >= limit(capacity())) {
            rehash(live_ + 1 > limit(capacity()) ? grow(capacity()) : capacity());
            pos = probe<true>(key, hash);
        }
        if (controls_[pos.index] == deleted) --tombstones_;
        slots_[pos.index] = {key, value};
        controls_[pos.index] = static_cast<Byte>(hash & 0x7f);
        ++live_;
        return true;
    }
    bool erase(Word key) {
        const auto pos = probe<false>(key, hash_(key));
        if (!pos.found) return false;
        const auto base = pos.index - pos.index % width;
        // 组中已有 empty 时，这一组本来就能终止探查。
        if (Group::match(controls_.data() + base, empty)) {
            controls_[pos.index] = empty;
        } else {
            controls_[pos.index] = deleted;
            ++tombstones_;
        }
        --live_;
        return true;
    }
};
} // namespace swiss
