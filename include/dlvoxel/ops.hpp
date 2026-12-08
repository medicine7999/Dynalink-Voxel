// 参考算子（主机侧）。语义对应 DLK 的 diffuse / advect 验收 kernel 和面属性散度。
// 它们是 GPU 版本的对照基准，不追求速度。
#pragma once
#include "volume.hpp"

namespace dlv {

// kernel 之后若开了 autoPrune 就回收（规格 6）。
inline void finishKernel(Volume& v) { if (v.autoPrune) v.prune(0.0f); }

// diffuse：density[v] = lerp(density[v], average(6 邻居), rate）。运行前按读取半径 1 扩张活跃区（规格 4.1）。
inline void diffuse(Volume& vol, int a, float rate) {
    vol.dilate(1);
    const Volume old = vol;                     // 读旧写新
    for (const Int3& b : vol.activeBlocks())
        for (int z = 0; z < kBlock; ++z) for (int y = 0; y < kBlock; ++y) for (int x = 0; x < kBlock; ++x) {
            const Int3 p{b.x * kBlock + x, b.y * kBlock + y, b.z * kBlock + z};
            if (!vol.inBounds(p)) continue;
            const float c = old.read(a, p);
            const float sum = old.read(a, {p.x - 1, p.y, p.z}) + old.read(a, {p.x + 1, p.y, p.z}) +
                              old.read(a, {p.x, p.y - 1, p.z}) + old.read(a, {p.x, p.y + 1, p.z}) +
                              old.read(a, {p.x, p.y, p.z - 1}) + old.read(a, {p.x, p.y, p.z + 1});
            vol.write(a, p, 0, c + (sum / 6.0f - c) * rate);
        }
    finishKernel(vol);
}

// advect：density[v] = density.sample(position(v) - velocity[v] * dt)，velocity 是 center 的 Float3。
inline void advect(Volume& vol, int density, int velocity, float dt) {
    vol.dilate(1);
    const Volume old = vol;
    for (const Int3& b : vol.activeBlocks())
        for (int z = 0; z < kBlock; ++z) for (int y = 0; y < kBlock; ++y) for (int x = 0; x < kBlock; ++x) {
            const Int3 p{b.x * kBlock + x, b.y * kBlock + y, b.z * kBlock + z};
            if (!vol.inBounds(p)) continue;
            Float3 w = vol.voxelCenterWorld(p);
            w.x -= old.read(velocity, p, 0) * dt;
            w.y -= old.read(velocity, p, 1) * dt;
            w.z -= old.read(velocity, p, 2) * dt;
            vol.write(density, p, 0, old.sampleWorld(density, w));
        }
    finishKernel(vol);
}

// 面属性的散度，写到 out（center, Float）。体素边长取变换 x 轴的缩放。
inline void divergence(Volume& vol, int faces, int out) {
    const Float3 e = vol.transform().applyLinear({1, 0, 0});
    const float h = std::sqrt(e.x * e.x + e.y * e.y + e.z * e.z);
    for (const Int3& b : vol.activeBlocks())
        for (int z = 0; z < kBlock; ++z) for (int y = 0; y < kBlock; ++y) for (int x = 0; x < kBlock; ++x) {
            const Int3 p{b.x * kBlock + x, b.y * kBlock + y, b.z * kBlock + z};
            if (!vol.inBounds(p)) continue;
            const float d = (vol.read(faces, {p.x + 1, p.y, p.z}, 0) - vol.read(faces, p, 0) +
                             vol.read(faces, {p.x, p.y + 1, p.z}, 1) - vol.read(faces, p, 1) +
                             vol.read(faces, {p.x, p.y, p.z + 1}, 2) - vol.read(faces, p, 2)) / h;
            vol.write(out, p, 0, d);
        }
}

}  // namespace dlv
