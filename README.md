# DynaLink Voxel

**One volume format that does everything Houdini's dense Volume and OpenVDB do.**

DynaLink Voxel 只保留一种体积格式：分块存储的稀疏结构，稠密只是它的一种状态。不再有 Volume / VDB 之分，也不再需要 Convert VDB 来回转换。两边原本缺的功能（VDB 上的 FFT、任意卷积、切片；稠密体积上的 level set）在这里补齐。

状态：规格草案，还没有实现。

## 文档

| 文档 | 内容 |
|---|---|
| [docs/volume.md](docs/volume.md) | 统一体积规格：数据结构、读取语义、稀疏与稠密、操作、Houdini 节点覆盖清单、验收测试、实现顺序 |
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

### 2026-12-08 — 开源

加入 Apache-2.0 许可证。第 9 节改为通用的"从固定稠密盒迁移"，去掉对私有仓库文件的引用。

### 2026-12-08 — 改名 DynaLink Voxel

项目由 Univox 改名为 DynaLink Voxel，仓库改为 `dynalink-voxel`。规格内容不变。

### 2026-12-08 — 规格草案

从 DynaLink 的体积与内核语言规格独立出来，改成不依赖 DynaLink 内部文件的版本。尚无代码。
