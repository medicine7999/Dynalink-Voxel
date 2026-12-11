# DynaLink Voxel

**One volume format that does everything Houdini's dense Volume and OpenVDB do.**

DynaLink Voxel 只保留一种体积格式：分块存储的稀疏结构，稠密只是它的一种状态。不再有 Volume / VDB 之分，也不再需要 Convert VDB 来回转换。两边原本缺的功能（VDB 上的 FFT、任意卷积、切片；稠密体积上的 level set）在这里补齐。

仓库包含 LuisaCompute C++ 实现。入口是 [BlockVolume](include/dynalink/volume_topology.h)，包含稀疏块存储、扁平与哈希页表、激活与回收、体素采样及算子。规格文档描述设计范围，已实现的接口以头文件为准。

## 构建与使用

需要 C++20、CMake 3.24+ 和启用 DSL 的 LuisaCompute。独立构建时，将 `LuisaCompute_DIR` 指向已安装的 LuisaCompute 包中包含 `LuisaComputeConfig.cmake` 的目录。

```sh
cmake -S . -B build -DLuisaCompute_DIR=/path/to/luisa/cmake
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

已有 `luisa::compute` 目标的项目可以通过 `add_subdirectory` 引入该库，链接 `DynaLink::Voxel`，并包含 `<dynalink/volume_topology.h>`。设备和流由调用方创建。要运行后端测试，配置时设置 `DYNALINK_VOXEL_TEST_RUNTIME` 为 LuisaCompute 运行时目录，并设置 `DYNALINK_VOXEL_TEST_BACKENDS`（例如 `fallback;cuda`）。运行测试时需要让系统能找到 LuisaCompute 的动态库。

## 文档

| 文档 | 内容 |
|---|---|
| [docs/volume.md](docs/volume.md) | 统一体积规格：数据结构、读取语义、稀疏与稠密、操作、Houdini 节点覆盖清单、验收测试、实现顺序 |
| [docs/data-structure.md](docs/data-structure.md) | Data structure and operators, an English overview |
| [docs/kernel-language.md](docs/kernel-language.md) | DLK 内核语言：缩进语法、读旧写新、只写当前元素，翻译到 LuisaCompute AST |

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

### 2026-12-10 — English overview of the data structure

Added [docs/data-structure.md](docs/data-structure.md): block layout, page table, attributes, read rules, comparison with OpenVDB and the operator set. It restates the spec; no design change and no code.

### 2026-12-10 — 同步第一个使用者摸出来的几条设计结论

`docs/volume.md` 补了几条在实际实现一种此类体积格式时摸出来的结论（具体实现细节、测试结果和跑分数字仍留在第一个使用者自己的私有仓库里，这里只记规格层面的结论）：

- 第 7 节：建议所有操作用同一套 GPU DSL 写，CUDA 后端和 CPU 后端跑同一份代码，不维护两套实现；存储布局保持本文的一层 8³ 块加页表，不做 NanoVDB 式多层树。
- 第 7 节：补了一张"可以从动态 NanoVDB 借用的算法"对照表（改拓扑的公共流程、Dilate/Prune/Merge、细分粗化、光栅化活跃区、按体素顺序遍历、微分算子模板、统计），注明 NanoVDB 只给改拓扑这一层，值的运算（布尔、Filter、Convolve、FFT、Poisson、Advect、LevelSet 等）都要自己写。
- 第 7 节：加了"同块快速路径"——调用方已知道自己体素的槽位和所在块时跳过页表/哈希表查找，直接用槽位；在自动向量化的 CPU 后端上尤其有用，因为哈希探测这类不定次数循环没法被向量化器处理，而块内邻居是多数情形。
- 第 6.1 节：Heightfield 一行改成"地形高度图就是二维 volume，但不强求跟三维 volume 共享实现"，不再说"目前独立"。
- 第 13 节未决问题加一条：自动向量化的 CPU 后端在原子操作和大 kernel 上是否可靠。

没有 Houdini 节点覆盖清单的变化，没有新增代码；这个仓库仍然只是规格文档，没有实现。

### 2026-12-08 — 规格草案

从 DynaLink 的体积与内核语言规格独立出来，改成不依赖 DynaLink 内部文件的版本。尚无代码。
