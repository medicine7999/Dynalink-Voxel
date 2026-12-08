// DynaLink Voxel — 主机侧参考实现（规格：docs/volume.md 第 3、4 节）。
// 单头文件、无第三方依赖，既是第一版 CPU 实现，也是以后 GPU 版本的对照基准。
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace dlv {

constexpr int kBlock = 8;            // 块边长，规格 3.1
constexpr int kBlockVoxels = 512;    // 8^3

struct Int3 {
    int x = 0, y = 0, z = 0;
    int& operator[](int i) { return i == 0 ? x : (i == 1 ? y : z); }
    int operator[](int i) const { return i == 0 ? x : (i == 1 ? y : z); }
    bool operator==(const Int3& o) const { return x == o.x && y == o.y && z == o.z; }
    bool operator!=(const Int3& o) const { return !(*this == o); }
};

struct Float3 { float x = 0, y = 0, z = 0; };

inline int floorDiv(int a, int b) { int q = a / b; if ((a % b != 0) && ((a < 0) != (b < 0))) --q; return q; }
inline int floorMod(int a, int b) { return a - floorDiv(a, b) * b; }

// 体素坐标 -> 世界坐标的仿射变换（规格 3.3）。视锥变换留到以后。
// 约定：索引空间里体素 ijk 覆盖 [ijk, ijk+1)，值定义在 ijk + 0.5（规格 4 节）。
struct Transform {
    float m[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    static Transform scale(float h) { Transform t; t.m[0][0] = t.m[1][1] = t.m[2][2] = h; return t; }
    Float3 apply(Float3 p) const {
        return {m[0][0] * p.x + m[0][1] * p.y + m[0][2] * p.z + m[0][3],
                m[1][0] * p.x + m[1][1] * p.y + m[1][2] * p.z + m[1][3],
                m[2][0] * p.x + m[2][1] * p.y + m[2][2] * p.z + m[2][3]};
    }
    Float3 applyLinear(Float3 p) const {
        return {m[0][0] * p.x + m[0][1] * p.y + m[0][2] * p.z,
                m[1][0] * p.x + m[1][1] * p.y + m[1][2] * p.z,
                m[2][0] * p.x + m[2][1] * p.y + m[2][2] * p.z};
    }
    Transform inverse() const {
        const float a = m[0][0], b = m[0][1], c = m[0][2], d = m[1][0], e = m[1][1], f = m[1][2],
                    g = m[2][0], h = m[2][1], i = m[2][2];
        const float det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
        if (std::fabs(det) < 1e-20f) throw std::runtime_error("Transform is singular");
        const float r = 1.0f / det;
        Transform t;
        t.m[0][0] = (e * i - f * h) * r; t.m[0][1] = (c * h - b * i) * r; t.m[0][2] = (b * f - c * e) * r;
        t.m[1][0] = (f * g - d * i) * r; t.m[1][1] = (a * i - c * g) * r; t.m[1][2] = (c * d - a * f) * r;
        t.m[2][0] = (d * h - e * g) * r; t.m[2][1] = (b * g - a * h) * r; t.m[2][2] = (a * e - b * d) * r;
        const Float3 o = t.applyLinear({m[0][3], m[1][3], m[2][3]});
        t.m[0][3] = -o.x; t.m[1][3] = -o.y; t.m[2][3] = -o.z;
        return t;
    }
};

enum class AttrType { Float, Float2, Float3, Float4, Int };
enum class Border { Constant, Repeat, Streak, Sdf };
enum class At { Center, Faces };   // Faces：三个方向的面中心（MAC），类型必须是 Float3

inline int componentCount(AttrType t) {
    switch (t) { case AttrType::Float: return 1; case AttrType::Float2: return 2;
                 case AttrType::Float3: return 3; case AttrType::Float4: return 4;
                 case AttrType::Int: return 1; }
    return 1;
}

struct AttrDesc {
    std::string name;
    AttrType type = AttrType::Float;
    std::array<float, 4> background{0, 0, 0, 0};  // Int 属性的背景值按四舍五入取整
    Border border = Border::Constant;
    At at = At::Center;
};

class Volume {
public:
    explicit Volume(Transform t = Transform::scale(1.0f)) : transform_(t) {}

    // ---------- 属性 ----------
    int addAttribute(AttrDesc d) {
        if (d.at == At::Faces && d.type != AttrType::Float3)
            throw std::invalid_argument("faces attribute must be Float3");
        Attr a;
        a.desc = std::move(d);
        a.ncomp = componentCount(a.desc.type);
        const bool faces = a.desc.at == At::Faces;
        attrs_.push_back(std::move(a));
        growAttrs();
        if (faces && !anyFaces_) { anyFaces_ = true; if (hasBounds_) rebuildPageTable(); }
        // 已激活的块里，新属性取背景值
        const int idx = int(attrs_.size()) - 1;
        for (size_t slot = 0; slot < blockCoord_.size(); ++slot)
            if (live_[slot]) fillSlotWithBackground(int(slot), idx);
        return idx;
    }
    int attrIndex(const std::string& name) const {
        for (size_t i = 0; i < attrs_.size(); ++i) if (attrs_[i].desc.name == name) return int(i);
        return -1;
    }
    const AttrDesc& attr(int a) const { return attrs_.at(a).desc; }
    int attrCount() const { return int(attrs_.size()); }

    // ---------- 变换、包围盒 ----------
    const Transform& transform() const { return transform_; }
    void setBounds(Int3 lo, Int3 hi) {          // 半开区间 [lo, hi)
        if (hi.x <= lo.x || hi.y <= lo.y || hi.z <= lo.z) throw std::invalid_argument("empty bounds");
        hasBounds_ = true; lo_ = lo; hi_ = hi;
        dropBlocksOutsideBounds();
        rebuildPageTable();
    }
    void clearBounds() { hasBounds_ = false; rebuildPageTable(); }
    bool hasBounds() const { return hasBounds_; }
    // 体素是否在遍历域内：没有包围盒时恒为真，否则要在 [lo, hi) 里（活跃块可以伸出包围盒，kernel 不遍历伸出的部分）
    bool inBounds(Int3 p) const {
        if (!hasBounds_) return true;
        return p.x >= lo_.x && p.y >= lo_.y && p.z >= lo_.z && p.x < hi_.x && p.y < hi_.y && p.z < hi_.z;
    }
    Int3 boundsLo() const { return lo_; }
    Int3 boundsHi() const { return hi_; }

    // 测试用：有包围盒时强制使用哈希页表（规格 3.2、V5）
    void setForceHash(bool v) { forceHash_ = v; rebuildPageTable(); }
    bool usesFlatPageTable() const { return hasBounds_ && !forceHash_; }

    bool autoPrune = false;                      // 规格 6：关 = 稠密状态

    // ---------- 块表 ----------
    static Int3 blockOf(Int3 p) { return {floorDiv(p.x, kBlock), floorDiv(p.y, kBlock), floorDiv(p.z, kBlock)}; }
    static int offsetInBlock(Int3 p) {
        return floorMod(p.x, kBlock) + kBlock * (floorMod(p.y, kBlock) + kBlock * floorMod(p.z, kBlock));
    }
    int slotOf(Int3 b) const {
        if (usesFlatPageTable()) {
            if (b.x < pLo_.x || b.y < pLo_.y || b.z < pLo_.z || b.x > pHi_.x || b.y > pHi_.y || b.z > pHi_.z) return -1;
            return flat_[flatIndex(b)];
        }
        auto it = hash_.find(key(b));
        return it == hash_.end() ? -1 : it->second;
    }
    bool blockActive(Int3 b) const { return slotOf(b) >= 0; }
    int activeBlockCount() const { return liveCount_; }
    int slotCount() const { return int(blockCoord_.size()); }
    Int3 blockOfSlot(int s) const { return blockCoord_.at(s); }
    bool slotLive(int s) const { return live_.at(s) != 0; }
    const std::vector<int>& freeSlots() const { return free_; }
    std::vector<Int3> activeBlocks() const {
        std::vector<Int3> r; r.reserve(liveCount_);
        for (size_t s = 0; s < blockCoord_.size(); ++s) if (live_[s]) r.push_back(blockCoord_[s]);
        return r;
    }

    // 激活一个块，新块的值全为背景值。已激活则什么也不做。返回槽位。
    int activateBlock(Int3 b) {
        int s = slotOf(b);
        if (s >= 0) return s;
        if (!blockInsidePageRange(b)) throw std::out_of_range("block outside bounds");
        if (!free_.empty()) { s = free_.back(); free_.pop_back(); blockCoord_[s] = b; live_[s] = 1; }
        else { s = int(blockCoord_.size()); blockCoord_.push_back(b); live_.push_back(1); growAttrs(); }
        fillSlotWithBackground(s);
        setPage(b, s);
        ++liveCount_;
        return s;
    }
    void deactivateBlock(Int3 b) {
        const int s = slotOf(b);
        if (s < 0) return;
        setPage(b, -1);
        live_[s] = 0;
        free_.push_back(s);
        --liveCount_;
    }

    // 激活整个包围盒（面属性在高侧多带一层）
    void activateBounds() {
        if (!hasBounds_) throw std::logic_error("activateBounds needs bounds");
        for (int z = pLo_.z; z <= pHi_.z; ++z) for (int y = pLo_.y; y <= pHi_.y; ++y)
            for (int x = pLo_.x; x <= pHi_.x; ++x) activateBlock({x, y, z});
    }
    // 激活另一个 Volume 的活跃区
    void activateFrom(const Volume& o) { for (const Int3& b : o.activeBlocks()) tryActivate(b); }
    // 向外扩 n 个体素（按块取整）
    void dilate(int voxels) {
        if (voxels <= 0) return;
        const int r = (voxels + kBlock - 1) / kBlock;
        for (const Int3& b : activeBlocks())
            for (int dz = -r; dz <= r; ++dz) for (int dy = -r; dy <= r; ++dy) for (int dx = -r; dx <= r; ++dx)
                tryActivate({b.x + dx, b.y + dy, b.z + dz});
    }
    // 回收所有属性都等于背景值（容差内）的块，返回回收个数
    int prune(float tolerance = 0.0f) {
        int n = 0;
        for (const Int3& b : activeBlocks()) {
            if (blockIsBackground(slotOf(b), tolerance)) { deactivateBlock(b); ++n; }
        }
        return n;
    }

    // ---------- 读写 ----------
    // 读取语义：规格第 4 节。comp 是分量号（面属性里是方向 0/1/2）。
    float read(int a, Int3 p, int comp = 0) const {
        const Attr& at = attrs_.at(a);
        const AttrDesc& d = at.desc;
        Int3 q = p;
        float add = 0.0f;
        if (hasBounds_) {
            Int3 hiE = hi_;
            if (d.at == At::Faces) hiE[comp] += 1;   // 面属性在该轴高侧多一层有效下标
            bool outside = false;
            for (int k = 0; k < 3; ++k) if (p[k] < lo_[k] || p[k] >= hiE[k]) outside = true;
            if (outside) {
                switch (d.border) {
                case Border::Constant: return bg(at, comp);
                case Border::Repeat:
                    for (int k = 0; k < 3; ++k) q[k] = lo_[k] + floorMod(p[k] - lo_[k], hi_[k] - lo_[k]);
                    break;
                case Border::Streak: case Border::Sdf:
                    for (int k = 0; k < 3; ++k) q[k] = std::min(std::max(p[k], lo_[k]), hiE[k] - 1);
                    if (d.border == Border::Sdf && d.type != AttrType::Int) {
                        const Float3 w = transform_.applyLinear({float(p.x - q.x), float(p.y - q.y), float(p.z - q.z)});
                        add = std::sqrt(w.x * w.x + w.y * w.y + w.z * w.z);
                    }
                    break;
                }
            }
        }
        const int s = slotOf(blockOf(q));
        if (s < 0) return bg(at, comp);               // 第 2 步：未激活 -> 背景值（含夹回后落在未激活块）
        return at.f[(size_t(s) * kBlockVoxels + offsetInBlock(q)) * at.ncomp + comp] + add;
    }
    int readInt(int a, Int3 p) const { return int(std::lround(read(a, p, 0))); }

    // 写入活跃块里的体素；块未激活时先激活它。包围盒外的写入被拒绝。
    void write(int a, Int3 p, int comp, float v) {
        Attr& at = attrs_.at(a);
        if (!writable(at, p, comp)) throw std::out_of_range("write outside bounds");
        const int s = activateBlock(blockOf(p));
        at.f[(size_t(s) * kBlockVoxels + offsetInBlock(p)) * at.ncomp + comp] = v;
    }
    void write(int a, Int3 p, float v) { write(a, p, 0, v); }

    // 三线性采样。pIndex 是索引空间的连续坐标（体素 ijk 的值在 ijk+0.5）。
    float sample(int a, Float3 pIndex, int comp = 0) const {
        const bool face = attrs_.at(a).desc.at == At::Faces;
        float q[3] = {pIndex.x - 0.5f, pIndex.y - 0.5f, pIndex.z - 0.5f};
        if (face) q[comp] += 0.5f;                   // 面 comp 的值在 ijk + 0.5 - 0.5 e_comp
        int i0[3]; float t[3];
        for (int k = 0; k < 3; ++k) { const float f = std::floor(q[k]); i0[k] = int(f); t[k] = q[k] - f; }
        auto L = [](float a_, float b_, float t_) { return t_ == 0.0f ? a_ : (t_ == 1.0f ? b_ : a_ + (b_ - a_) * t_); };
        float c[2][2][2];
        for (int dz = 0; dz < 2; ++dz) for (int dy = 0; dy < 2; ++dy) for (int dx = 0; dx < 2; ++dx) {
            const bool needed = (dx == 0 || t[0] != 0.0f) && (dy == 0 || t[1] != 0.0f) && (dz == 0 || t[2] != 0.0f);
            c[dz][dy][dx] = needed ? read(a, {i0[0] + dx, i0[1] + dy, i0[2] + dz}, comp) : 0.0f;
        }
        const float x00 = L(c[0][0][0], c[0][0][1], t[0]), x10 = L(c[0][1][0], c[0][1][1], t[0]);
        const float x01 = L(c[1][0][0], c[1][0][1], t[0]), x11 = L(c[1][1][0], c[1][1][1], t[0]);
        return L(L(x00, x10, t[1]), L(x01, x11, t[1]), t[2]);
    }
    float sampleWorld(int a, Float3 pWorld, int comp = 0) const {
        return sample(a, transform_.inverse().apply(pWorld), comp);
    }

    // 体素 ijk 的中心在世界里的位置
    Float3 voxelCenterWorld(Int3 p) const { return transform_.apply({p.x + 0.5f, p.y + 0.5f, p.z + 0.5f}); }

    // 属性整体拷贝（kernel 的"读旧写新"双缓冲用）。两个 Volume 的活跃区、属性布局必须相同。
    void copyValuesFrom(const Volume& o) {
        if (o.attrs_.size() != attrs_.size() || o.blockCoord_.size() != blockCoord_.size())
            throw std::logic_error("copyValuesFrom: layout mismatch");
        for (size_t i = 0; i < attrs_.size(); ++i) attrs_[i].f = o.attrs_[i].f;
    }

private:
    struct Attr { AttrDesc desc; int ncomp = 1; std::vector<float> f; };

    static float bg(const Attr& a, int comp) {
        const float v = a.desc.background[comp];
        return a.desc.type == AttrType::Int ? std::round(v) : v;
    }
    static uint64_t key(Int3 b) {
        constexpr int off = 1 << 20;
        return (uint64_t(uint32_t(b.x + off)) << 42) | (uint64_t(uint32_t(b.y + off)) << 21) | uint64_t(uint32_t(b.z + off));
    }
    bool writable(const Attr& a, Int3 p, int comp) const {
        if (!hasBounds_) return true;
        Int3 hiE = hi_;
        if (a.desc.at == At::Faces) hiE[comp] += 1;
        for (int k = 0; k < 3; ++k) if (p[k] < lo_[k] || p[k] >= hiE[k]) return false;
        return true;
    }
    bool blockInsidePageRange(Int3 b) const {
        if (!hasBounds_) return true;
        return b.x >= pLo_.x && b.y >= pLo_.y && b.z >= pLo_.z && b.x <= pHi_.x && b.y <= pHi_.y && b.z <= pHi_.z;
    }
    void tryActivate(Int3 b) { if (blockInsidePageRange(b)) activateBlock(b); }

    void growAttrs() {
        for (Attr& a : attrs_) a.f.resize(blockCoord_.size() * size_t(kBlockVoxels) * a.ncomp);
    }
    void fillSlotWithBackground(int s, int only = -1) {
        for (size_t i = 0; i < attrs_.size(); ++i) {
            if (only >= 0 && int(i) != only) continue;
            Attr& a = attrs_[i];
            for (int v = 0; v < kBlockVoxels; ++v)
                for (int c = 0; c < a.ncomp; ++c) a.f[(size_t(s) * kBlockVoxels + v) * a.ncomp + c] = bg(a, c);
        }
    }
    bool blockIsBackground(int s, float tol) const {
        for (const Attr& a : attrs_)
            for (int v = 0; v < kBlockVoxels; ++v)
                for (int c = 0; c < a.ncomp; ++c)
                    if (std::fabs(a.f[(size_t(s) * kBlockVoxels + v) * a.ncomp + c] - bg(a, c)) > tol) return false;
        return true;
    }

    // 页表：有包围盒用扁平数组，否则用哈希表。面属性高侧多一层，所以块范围取到 hi（含）。
    size_t flatIndex(Int3 b) const {
        return size_t(b.x - pLo_.x) + size_t(pDim_.x) * (size_t(b.y - pLo_.y) + size_t(pDim_.y) * size_t(b.z - pLo_.z));
    }
    void setPage(Int3 b, int s) {
        if (usesFlatPageTable()) flat_[flatIndex(b)] = s;
        else if (s < 0) hash_.erase(key(b));
        else hash_[key(b)] = s;
    }
    void rebuildPageTable() {
        flat_.clear(); hash_.clear();
        if (hasBounds_) {
            pLo_ = blockOf(lo_);
            pHi_ = pageHiBlock();
            pDim_ = {pHi_.x - pLo_.x + 1, pHi_.y - pLo_.y + 1, pHi_.z - pLo_.z + 1};
        }
        if (usesFlatPageTable()) flat_.assign(size_t(pDim_.x) * pDim_.y * pDim_.z, -1);
        for (size_t s = 0; s < blockCoord_.size(); ++s)
            if (live_[s]) setPage(blockCoord_[s], int(s));
    }
    // 有面属性时，高侧最外一层面属于下标 hi 的体素，块范围要包含它
    Int3 pageHiBlock() const {
        Int3 h = hi_;
        if (anyFaces_) { h.x += 1; h.y += 1; h.z += 1; }
        return blockOf({h.x - 1, h.y - 1, h.z - 1});
    }
    void dropBlocksOutsideBounds() {
        const Int3 plo = blockOf(lo_), phi = pageHiBlock();
        for (size_t s = 0; s < blockCoord_.size(); ++s) {
            if (!live_[s]) continue;
            const Int3 b = blockCoord_[s];
            if (b.x < plo.x || b.y < plo.y || b.z < plo.z || b.x > phi.x || b.y > phi.y || b.z > phi.z) {
                live_[s] = 0; free_.push_back(int(s)); --liveCount_;
            }
        }
    }

    Transform transform_;
    std::vector<Attr> attrs_;
    bool hasBounds_ = false, forceHash_ = false, anyFaces_ = false;
    Int3 lo_, hi_, pLo_, pHi_, pDim_;
    std::vector<Int3> blockCoord_;
    std::vector<char> live_;
    std::vector<int> free_;
    int liveCount_ = 0;
    std::vector<int> flat_;
    std::unordered_map<uint64_t, int> hash_;
};

}  // namespace dlv
