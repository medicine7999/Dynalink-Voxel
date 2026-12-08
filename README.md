# DynaLink Voxel

**One volume format that does everything Houdini's dense Volume and OpenVDB do.**

DynaLink Voxel 只保留一种体积格式：分块存储的稀疏结构，稠密只是它的一种状态。不再有 Volume / VDB 之分，也不再需要 Convert VDB 来回转换。两边原本缺的功能（VDB 上的 FFT、任意卷积、切片；稠密体积上的 level set）在这里补齐。

状态：主机侧参考实现已完成（`include/dlvoxel/`，单头文件，无依赖），验收 V1–V8 通过。GPU 版本和 DLK 还没做。

## 文档

| 文档 | 内容 |
|---|---|
| [docs/volume.md](docs/volume.md) | 统一体积规格：数据结构、读取语义、稀疏与稠密、操作、Houdini 节点覆盖清单、验收测试、实现顺序 |
| [docs/kernel-language.md](docs/kernel-language.md) | DLK 内核语言：缩进语法、读旧写新、只写当前元素，翻译到 LuisaCompute AST |

## 构建和测试

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

`include/dlvoxel/volume.hpp` 是块表、页表、读取语义和采样；`ops.hpp` 是 diffuse、advect、divergence 参考算子。测试 `tests/test_volume.cpp` 对应 `docs/volume.md` 第 10 节的 V1–V8，全部用自制数据。

## 核心设计

- **一种类型**：所有体积操作和 kernel 面对同一种 Volume。
- **稠密是状态**：设包围盒、全部激活、关闭 Auto Prune，就是稠密体积。没有"转换"，只有 Activate 和 Prune。
- **8³ 块 + 一层页表**：有包围盒时用扁平页表，随机访问只多一次间接寻址；无包围盒时用哈希表。
- **包围盒和边界行为**：constant、repeat、streak、sdf，来自稠密体积。
- **多属性共用一套活跃区**：同时读 density 和 vel 不用先重采样。
- **整块运算**：FFT 在包围盒内临时展开成稠密数组；泊松求解另有只在活跃块上迭代的解法。

## 第一个使用者

DynaLink（节点式几何 / 动力学编辑器，GPU 计算用 LuisaCompute）。规格中的 GPU 实现要点以它为背景。

## License

[Apache-2.0](LICENSE)

## Update log

### 2026-12-08 — 允许在块激活之后再加属性

- `addAttribute` 不再要求先于激活调用；已激活的块里新属性取背景值。求解之后追加导出场（散度、梯度）时需要。验收 V9。
- 借鉴的外部工程：无。

### 2026-12-08 — 主机侧参考实现（规格 §12 第 1 步，外加 V1–V8）

- 做了什么：`Volume`（8³ 块表、空闲槽位、扁平页表和哈希页表、包围盒、四种边界行为、`at = faces` 面属性、三线性采样）；Activate、Dilate、Prune、Auto Prune；参考算子 diffuse、advect、divergence；V1–V8 验收测试。
- 怎么用：把 `include/` 加进包含路径，`#include "dlvoxel/ops.hpp"`。写入未激活的块会自动激活它。
- 实现选择：多分量属性在块内按体素交错存放（AoS）；Int 属性也存成 float（背景值四舍五入）；`at = faces` 时包围盒高侧多带一层，块范围随之多一层；kernel 只遍历包围盒内的体素。
- 已知限制：只有仿射变换，视锥变换未做；没有 GPU、DLK、`.vdb` 导入导出；只有 float 存储；性能不是目标，`read()` 每次都查页表。
- 借鉴的外部工程：无。

### 2026-12-08 — 规格草案

从 DynaLink 的体积与内核语言规格独立出来，改成不依赖 DynaLink 内部文件的版本。尚无代码。
