// 哈希页表的主机侧检查（不需要 LuisaCompute）。
//   g++ -std=c++17 -I cpp/include tests/host/test_volume_hash.cpp -o test_volume_hash && ./test_volume_hash
// 带参数 "dump" 时打印一组哈希值，Python 侧 tests/test_volume_hash_host.py 用同一公式对照。
#include <cstdio>
#include <array>
#include <cstring>
#include <random>
#include "dynalink/volume_hash.h"

using namespace dynalink;

#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)

int main(int argc, char **argv) {
    if (argc > 1 && !std::strcmp(argv[1], "dump")) {
        const int32_t pts[][3] = {{0, 0, 0}, {1, 0, 0}, {-1, -1, -1}, {123, -456, 789}, {-2147483647 - 1, 2147483647, 5}};
        for (auto &p : pts) std::printf("%d %d %d %u\n", p[0], p[1], p[2], hash_block(p[0], p[1], p[2]));
        return 0;
    }
    // 随机块（含负坐标），建表后每个块都能查到自己的槽位，别处查不到。
    std::mt19937 rng(5);
    std::uniform_int_distribution<int> d(-40, 40);
    for (uint32_t n : {0u, 1u, 7u, 300u, 20000u}) {
        std::vector<int32_t> coords;
        std::vector<std::array<int, 3>> seen;
        std::vector<int32_t> all;
        while (coords.size() < 3u * n) {
            int32_t x = d(rng), y = d(rng), z = d(rng);
            bool dup = false;
            for (size_t i = 0; i < coords.size(); i += 3)
                if (coords[i] == x && coords[i + 1] == y && coords[i + 2] == z) { dup = true; break; }
            if (dup) continue;
            coords.insert(coords.end(), {x, y, z});
        }
        const uint32_t cap = hash_capacity(n);
        CHECK(cap >= 64u && (cap & (cap - 1u)) == 0u && cap >= 2u * n);
        auto table = build_hash_table(coords, cap);
        for (uint32_t s = 0; s < n; ++s) CHECK(find_hash(table, coords, coords[3 * s], coords[3 * s + 1], coords[3 * s + 2]) == int32_t(s));
        uint32_t found = 0;
        for (int x = -41; x <= 41; ++x)
            for (int z = -41; z <= 41; ++z) {
                int32_t s = find_hash(table, coords, x, 3, z);
                if (s >= 0) { ++found; CHECK(coords[3 * s] == x && coords[3 * s + 1] == 3 && coords[3 * s + 2] == z); }
            }
        (void)found;
        if (n == 20000u) break;   // 暴力去重对 2 万块较慢，只跑一次
    }
    // 重复块要报错；容量不是 2 的幂要报错。
    bool threw = false;
    try { build_hash_table({1, 2, 3, 1, 2, 3}, 64); } catch (const std::invalid_argument &) { threw = true; }
    CHECK(threw);
    threw = false;
    try { build_hash_table({1, 2, 3}, 100); } catch (const std::invalid_argument &) { threw = true; }
    CHECK(threw);
    // 满载 1/2 的极端情形：同一行上连续的块。
    std::vector<int32_t> line;
    for (int i = 0; i < 32; ++i) line.insert(line.end(), {i, 0, 0});
    auto table = build_hash_table(line, 64);
    for (int i = 0; i < 32; ++i) CHECK(find_hash(table, line, i, 0, 0) == i);
    CHECK(find_hash(table, line, 99, 0, 0) == -1);
    std::puts("ok");
    return 0;
}
