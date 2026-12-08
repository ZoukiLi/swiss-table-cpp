#include "swiss_table.hpp"
#include <chrono>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>
#include <unordered_map>
#ifdef SWISS_WITH_ABSL
#include <absl/container/flat_hash_map.h>
#endif

using swiss::Word;
struct Trace {
    std::vector<Word> keys, queries;
    Word hits, checksum;
    explicit Trace(const char* path) {
        std::ifstream in(path);
        std::string magic;
        std::size_t n, q;
        if (!(in >> magic >> n >> q >> hits >> checksum) || magic != "SWISS1" || !n || !q)
            throw std::runtime_error("invalid trace");
        keys.resize(n); queries.resize(q);
        in >> std::hex;
        for (auto* entries : {&keys, &queries})
            for (auto& word : *entries) if (!(in >> word)) throw std::runtime_error("truncated trace");
    }
};

template<class Lookup>
void measure(const Trace& t, int warm, int rounds, std::size_t capacity, Lookup lookup) {
    using Clock = std::chrono::steady_clock;
    for (int r = -warm; r < rounds; ++r) {
        Word hits = 0, sum = 0;
        const auto start = Clock::now();
        for (Word k : t.queries) {
            const Word v = lookup(k);
            hits += (v != 0);
            sum += v;
        }
        const double ns = std::chrono::duration<double, std::nano>(Clock::now() - start).count();
        if (sum != t.checksum || hits != t.hits) throw std::runtime_error("incorrect lookup");
        if (r >= 0) std::cout << r << ',' << std::fixed << std::setprecision(3)
                              << ns / t.queries.size() << ',' << hits << ',' << sum << ',' << capacity << '\n';
    }
}

template<class Group> void basic(const Trace& t, int warm, int rounds) {
    swiss::Table<Group> map(t.keys.size());
    for (std::size_t i = 0; i < t.keys.size(); ++i) map.insert_or_assign(t.keys[i], i + 1);
    measure(t, warm, rounds, map.capacity(), [&](Word k) {
        const auto* p = map.find(k); return p ? *p : Word{0};
    });
}
template<class Map> void library(const Trace& t, int warm, int rounds) {
    Map map;
    if constexpr (requires { map.bucket_size(0); }) map.max_load_factor(0.75f); // std::unordered_map
    map.reserve(t.keys.size());
    for (std::size_t i = 0; i < t.keys.size(); ++i) map.emplace(t.keys[i], i + 1);
    measure(t, warm, rounds, map.bucket_count(), [&](Word k) {
        const auto it = map.find(k); return it == map.end() ? Word{0} : it->second;
    });
}
int main(int argc, char** argv) {
    if (argc != 5) { std::cerr << "bench MODE TRACE WARMUP ROUNDS\n"; return 2; }
    const std::string mode = argv[1];
    const Trace t(argv[2]);
    const int warm = std::stoi(argv[3]), rounds = std::stoi(argv[4]);
    if (warm < 0 || rounds < 1) return 2;
    if (mode == "scalar") basic<swiss::Scalar>(t, warm, rounds);
#if SWISS_HAS_SSE2
    else if (mode == "sse2") basic<swiss::Sse2>(t, warm, rounds);
#endif
    else if (mode == "cpp-mix") library<std::unordered_map<Word, Word, swiss::Mix64>>(t, warm, rounds);
    else if (mode == "cpp-default") library<std::unordered_map<Word, Word>>(t, warm, rounds);
#ifdef SWISS_WITH_ABSL
    else if (mode == "absl-mix") library<absl::flat_hash_map<Word, Word, swiss::Mix64>>(t, warm, rounds);
#endif
    else { std::cerr << "unavailable mode: " << mode << '\n'; return 2; }
}
