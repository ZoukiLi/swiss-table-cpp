#include "swiss_table.hpp"
#include <array>
#include <cstdlib>
#include <iostream>
#include <random>
#include <unordered_map>

void check(bool ok) {
    if (!ok) { std::cerr << "check failed\n"; std::abort(); }
}
struct Constant { swiss::Word operator()(swiss::Word) const { return (3u << 7) + 42; } };
struct Identity { swiss::Word operator()(swiss::Word x) const { return x; } };

template<class G> void test() {
    swiss::Table<G, Constant> colliding(50);
    for (unsigned i = 0; i < 50; ++i) check(colliding.insert_or_assign(i, i + 10));
    // 49 溢出到了还有 empty 的组。删除时应检查实际所在组。
    check(colliding.erase(49) && colliding.tombstones() == 0);
    check(!colliding.find(49) && colliding.insert_or_assign(49, 59));
    check(colliding.erase(0) && !colliding.erase(0));
    check(colliding.tombstones() == 1);
    check(!colliding.insert_or_assign(48, 300) && colliding.size() == 49);
    check(*colliding.find(48) == 300 && !colliding.find(99));
    check(colliding.insert_or_assign(70, 0) && colliding.tombstones() == 0);
    // 第一组在阈值处尚有空槽，第二组留下墓碑。插入第一组必须触发原容量清理。
    swiss::Table<G, Identity> dirty(28);
    for (unsigned i = 0; i < 12; ++i) dirty.insert_or_assign(i, i);
    for (unsigned i = 0; i < 16; ++i) dirty.insert_or_assign(128 + i, i);
    dirty.erase(128);
    check(dirty.tombstones() == 1);
    dirty.insert_or_assign(25, 0);
    check(dirty.capacity() == 32 && dirty.size() == 28 && dirty.tombstones() == 0);
    dirty.insert_or_assign(26, 0);
    check(dirty.capacity() == 64 && *dirty.find(25) == 0);

    swiss::Table<G> table;
    std::unordered_map<swiss::Word, swiss::Word> ref;
    std::mt19937_64 random(20261126);
    for (int n = 0; n < 150000; ++n) {
        const auto k = random() % 4096, v = random();
        switch (random() % 3) {
        case 0: check(table.insert_or_assign(k, v) == ref.insert_or_assign(k, v).second); break;
        case 1: check(table.erase(k) == (ref.erase(k) != 0)); break;
        default: {
            auto it = ref.find(k);
            auto p = table.find(k);
            check(it == ref.end() ? p == nullptr : p && *p == it->second);
        }}
        check(table.size() == ref.size());
    }
    for (const auto& [k,v] : ref) check(table.find(k) && *table.find(k) == v);
}

int main() {
    test<swiss::Scalar>();
#if SWISS_HAS_SSE2
    test<swiss::Sse2>();
    // 从非对齐地址读 16 字节，穷举命中位置的全部组合，包括空掩码和全命中。
    alignas(16) std::array<swiss::Byte, 17> unaligned{};
    for (unsigned expected = 0; expected < 65536; ++expected) {
        for (unsigned i = 0; i < 16; ++i)
            unaligned[1 + i] = (expected & (1u << i)) ? 42 : swiss::deleted;
        check(swiss::Scalar::match(unaligned.data() + 1, 42) == expected);
        check(swiss::Sse2::match(unaligned.data() + 1, 42) == expected);
    }
    std::array<swiss::Byte, 16> ctrl{};
    for (int i = 0; i < 16; ++i) ctrl[i] = static_cast<swiss::Byte>(i < 2 ? -128 + i : i);
    for (int value = -128; value < 128; ++value)
        check(swiss::Scalar::match(ctrl.data(), value) == swiss::Sse2::match(ctrl.data(), value));
#endif
    std::cout << "OK: masks, collisions, wraparound, erase/reuse, cleanup, growth, differential checks\n";
}
