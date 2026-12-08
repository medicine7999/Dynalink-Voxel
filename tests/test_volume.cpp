// 验收测试 V1–V8（docs/volume.md 第 10 节）。全部用自制数据，通过 read() 按坐标取值。
#include <cstdio>
#include <functional>
#include <vector>
#include "dlvoxel/ops.hpp"

using namespace dlv;

static int g_fail = 0, g_run = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); ++g_fail; } } while (0)
#define CHECK_NEAR(a, b, tol) do { const double _a = (a), _b = (b); if (std::fabs(_a - _b) > (tol)) { \
    std::printf("  FAIL %s:%d  %s=%g vs %s=%g\n", __FILE__, __LINE__, #a, _a, #b, _b); ++g_fail; } } while (0)
static void run(const char* name, const std::function<void()>& f) { std::printf("%s\n", name); ++g_run; f(); }

static AttrDesc scalar(const char* n, Border b = Border::Constant, float bgv = 0) {
    AttrDesc d; d.name = n; d.border = b; d.background = {bgv, 0, 0, 0}; return d;
}
static AttrDesc facesVec(const char* n) {
    AttrDesc d; d.name = n; d.type = AttrType::Float3; d.at = At::Faces; return d;
}

int main() {
    run("V1 稠密等价：32^3 全激活 diffuse 10 步 == 纯稠密数组", [] {
        const int N = 32;
        Volume v; const int a = v.addAttribute(scalar("density"));
        v.setBounds({0, 0, 0}, {N, N, N}); v.activateBounds(); v.autoPrune = false;
        std::vector<float> ref(N * N * N, 0.0f), tmp(ref);
        auto at = [&](const std::vector<float>& g, int x, int y, int z) {
            return (x < 0 || y < 0 || z < 0 || x >= N || y >= N || z >= N) ? 0.0f : g[x + N * (y + N * z)]; };
        uint32_t s = 12345;
        for (int z = 0; z < N; ++z) for (int y = 0; y < N; ++y) for (int x = 0; x < N; ++x) {
            s = s * 1664525u + 1013904223u; const float r = float(s >> 8) / float(1 << 24);
            ref[x + N * (y + N * z)] = r; v.write(a, {x, y, z}, r);
        }
        for (int it = 0; it < 10; ++it) {
            diffuse(v, a, 0.5f);
            for (int z = 0; z < N; ++z) for (int y = 0; y < N; ++y) for (int x = 0; x < N; ++x) {
                const float c = at(ref, x, y, z);
                const float sum = at(ref, x - 1, y, z) + at(ref, x + 1, y, z) + at(ref, x, y - 1, z) +
                                  at(ref, x, y + 1, z) + at(ref, x, y, z - 1) + at(ref, x, y, z + 1);
                tmp[x + N * (y + N * z)] = c + (sum / 6.0f - c) * 0.5f;
            }
            ref = tmp;
        }
        float worst = 0;
        for (int z = 0; z < N; ++z) for (int y = 0; y < N; ++y) for (int x = 0; x < N; ++x)
            worst = std::max(worst, std::fabs(v.read(a, {x, y, z}) - ref[x + N * (y + N * z)]));
        CHECK(worst <= 1e-6f);
        CHECK(v.activeBlockCount() == 64);   // 稠密状态：没有多激活，也没有被回收
    });

    run("V2 激活扩张：块边上的体素 diffuse 一步", [] {
        Volume v; const int a = v.addAttribute(scalar("density")); v.autoPrune = true;
        v.write(a, {7, 3, 3}, 6.0f);       // x=7 是块 0 的最后一层，+x 邻格在块 1
        diffuse(v, a, 1.0f);
        CHECK_NEAR(v.read(a, {7, 3, 3}), 0.0, 1e-6);
        const Int3 nb[6] = {{6, 3, 3}, {8, 3, 3}, {7, 2, 3}, {7, 4, 3}, {7, 3, 2}, {7, 3, 4}};
        for (const Int3& p : nb) CHECK_NEAR(v.read(a, p), 1.0, 1e-6);
        CHECK(v.blockActive({1, 0, 0}));   // 相邻块已被激活
        CHECK_NEAR(v.read(a, {20, 3, 3}), 0.0, 1e-6);
    });

    run("V3 边界行为：4^3 包围盒，值 = i，读 i=-1 和 i=4", [] {
        const Border bs[4] = {Border::Constant, Border::Repeat, Border::Streak, Border::Sdf};
        const float h = 0.25f;
        const float expect[4][2] = {{-9, -9}, {3, 0}, {0, 3}, {0 + h, 3 + h}};
        for (int k = 0; k < 4; ++k) {
            Volume v(Transform::scale(h)); const int a = v.addAttribute(scalar("f", bs[k], -9));
            v.setBounds({0, 0, 0}, {4, 4, 4}); v.activateBounds();
            for (int z = 0; z < 4; ++z) for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) v.write(a, {x, y, z}, float(x));
            CHECK_NEAR(v.read(a, {-1, 1, 1}), expect[k][0], 1e-6);
            CHECK_NEAR(v.read(a, {4, 1, 1}), expect[k][1], 1e-6);
        }
    });

    run("V4 回收：块值改回背景后 Prune，槽位进空闲列表", [] {
        Volume v; const int a = v.addAttribute(scalar("d", Border::Constant, 2.0f));
        v.write(a, {1, 1, 1}, 5.0f); v.write(a, {20, 1, 1}, 5.0f);
        CHECK(v.activeBlockCount() == 2);
        v.write(a, {1, 1, 1}, 2.0f);
        CHECK(v.prune() == 1);
        CHECK(v.activeBlockCount() == 1);
        CHECK_NEAR(v.read(a, {1, 1, 1}), 2.0, 0);
        CHECK(v.freeSlots().size() == 1);
        const int slot = v.freeSlots().back();
        v.write(a, {40, 0, 0}, 1.0f);       // 复用空闲槽位，且新块被背景值填满
        CHECK(v.freeSlots().empty());
        CHECK(v.blockOfSlot(slot) == (Int3{5, 0, 0}));
        CHECK_NEAR(v.read(a, {41, 0, 0}), 2.0, 0);
    });

    run("V5 页表等价：扁平页表 vs 哈希页表", [] {
        Volume f, h;
        for (Volume* v : {&f, &h}) { v->addAttribute(scalar("d")); v->setBounds({-8, -8, -8}, {24, 24, 24}); }
        h.setForceHash(true);
        CHECK(f.usesFlatPageTable()); CHECK(!h.usesFlatPageTable());
        uint32_t s = 7;
        for (int i = 0; i < 400; ++i) {
            s = s * 1664525u + 1013904223u; const int x = int(s >> 8) % 32 - 8;
            s = s * 1664525u + 1013904223u; const int y = int(s >> 8) % 32 - 8;
            s = s * 1664525u + 1013904223u; const int z = int(s >> 8) % 32 - 8;
            f.write(0, {x, y, z}, float(i)); h.write(0, {x, y, z}, float(i));
        }
        diffuse(f, 0, 0.3f); diffuse(h, 0, 0.3f);
        bool same = f.activeBlockCount() == h.activeBlockCount();
        for (int z = -12; z < 28; ++z) for (int y = -12; y < 28; ++y) for (int x = -12; x < 28; ++x)
            same = same && f.read(0, {x, y, z}) == h.read(0, {x, y, z});
        CHECK(same);
    });

    run("V6 面属性：匀速面速度场散度为 0，最外层面可读写", [] {
        Volume v; const int u = v.addAttribute(facesVec("vel")); const int div = v.addAttribute(scalar("div", Border::Constant, 1));
        v.setBounds({0, 0, 0}, {16, 16, 16}); v.activateBounds();
        CHECK(v.activeBlockCount() == 27);           // 最外层面 x=16 落在块 2 里，所以每轴 3 块
        const float val[3] = {2.0f, -1.0f, 0.5f};
        for (int c = 0; c < 3; ++c)
            for (int z = 0; z <= (c == 2 ? 16 : 15); ++z) for (int y = 0; y <= (c == 1 ? 16 : 15); ++y)
                for (int x = 0; x <= (c == 0 ? 16 : 15); ++x) v.write(u, {x, y, z}, c, val[c]);
        divergence(v, u, div);
        float worst = 0;
        for (int z = 0; z < 16; ++z) for (int y = 0; y < 16; ++y) for (int x = 0; x < 16; ++x)
            worst = std::max(worst, std::fabs(v.read(div, {x, y, z})));
        CHECK(worst < 1e-6f);
        CHECK_NEAR(v.read(u, {16, 3, 3}, 0), 2.0, 0);     // 最外层 x 面可读
        CHECK_NEAR(v.read(u, {17, 3, 3}, 0), 0.0, 0);     // 再往外是 constant 背景
    });

    run("V7 采样：值的位置上返回存储值", [] {
        Volume v; const int u = v.addAttribute(facesVec("vel")); const int a = v.addAttribute(scalar("d"));
        v.write(a, {3, 4, 5}, 0.7f); v.write(u, {3, 4, 5}, 1, 0.3f); v.write(u, {3, 4, 5}, 0, -0.2f);
        CHECK(v.sample(a, {3.5f, 4.5f, 5.5f}) == 0.7f);           // 体素中心
        CHECK(v.sample(u, {3.5f, 4.0f, 5.5f}, 1) == 0.3f);        // y 面中心 ijk + 0.5 - 0.5 e_y
        CHECK(v.sample(u, {3.0f, 4.5f, 5.5f}, 0) == -0.2f);       // x 面中心
        CHECK_NEAR(v.sample(a, {4.0f, 4.5f, 5.5f}), 0.35, 1e-6);  // 两个体素中心的中点
    });

    run("V8 平流：速度 * dt 恰好一个体素，密度整体平移一格", [] {
        Volume v; const int a = v.addAttribute(scalar("density"));
        AttrDesc vd; vd.name = "vel"; vd.type = AttrType::Float3; const int vel = v.addAttribute(vd);
        v.setBounds({0, 0, 0}, {16, 8, 8}); v.activateBounds(); v.autoPrune = false;
        for (int z = 0; z < 8; ++z) for (int y = 0; y < 8; ++y) for (int x = 0; x < 16; ++x) {
            v.write(vel, {x, y, z}, 0, 1.0f); v.write(a, {x, y, z}, 0, float(x + 1));
        }
        advect(v, a, vel, 1.0f);
        for (int x = 1; x < 16; ++x) CHECK_NEAR(v.read(a, {x, 3, 3}), double(x), 1e-6);   // 原 x-1 处的值 x
        CHECK_NEAR(v.read(a, {0, 3, 3}), 0.0, 1e-6);                                      // 入流侧 = 背景值
    });

    run("V9 后加属性：块激活之后再加属性，已有块里取背景值，原属性不变", [] {
        Volume v; const int a = v.addAttribute(scalar("d"));
        v.write(a, {1, 2, 3}, 4.0f); v.write(a, {20, 0, 0}, 5.0f);
        const int b = v.addAttribute(scalar("extra", Border::Constant, 7.0f));
        CHECK_NEAR(v.read(a, {1, 2, 3}), 4.0, 0);
        CHECK_NEAR(v.read(b, {1, 2, 3}), 7.0, 0);     // 已激活块里
        CHECK_NEAR(v.read(b, {100, 0, 0}), 7.0, 0);   // 未激活块：背景值
        v.write(b, {1, 2, 3}, 1.5f);
        CHECK_NEAR(v.read(b, {1, 2, 3}), 1.5, 0);
        CHECK_NEAR(v.read(a, {1, 2, 3}), 4.0, 0);
    });

    std::printf("\n%d 组测试，%d 处失败\n", g_run, g_fail);
    return g_fail == 0 ? 0 : 1;
}
