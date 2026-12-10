# DynaLink Voxel 统一体积规格（草案 v0.1）

**目标：只保留一种体积格式，同时包含 Houdini 稠密 Volume 和 OpenVDB 两边的全部功能。**

DynaLink Voxel 定义一种体积格式。在 DynaLink 等使用它的程序里，它就叫 **Volume**。它是分块存储的稀疏结构。节点图和文档里不出现"稀疏 / 稠密""Volume / VDB"这类区分；稠密只是这种体积的一种状态。

状态：规格草案，还没有实现。本文同时是第一版的验收标准。

## 1. 动机

Houdini 有两种体积：先有的稠密 Volume，和后来接进来的 VDB。两者做的是同一类算法，效果相同，但数据结构和节点各成一套，中间要靠 Convert VDB 来回转换。原因是历史，不是算法。DynaLink Voxel 从头设计，不再重复这种分裂。

参照：Bifrost 的体积是分块存储的，节点不区分稀疏和稠密。这里只借用这个思路，不对照它的实现。

## 2. 原则

1. 只有一种类型。所有体积节点和 kernel 都面对同一种 Volume。
2. 稠密是状态：活跃区覆盖整个包围盒、并且不自动回收。没有"转换"，只有"激活"和"回收"。
3. Houdini 稠密 Volume 和 VDB 能做的事，这里都要有对应做法（第 5 节、第 6.1 节）。两边都没有、但只是没人做的功能（例如 VDB 上的 FFT、任意卷积、切片），也在这里补齐。
4. 一个 Volume 里的多个属性共用一套活跃区。

## 3. 数据结构

### 3.1 索引空间

- 体素坐标 `ijk` 是 int32 三元组，没有固定原点，可以为负。
- 块大小 8³ = 512 个体素。块坐标 `B = floor(ijk / 8)`，块内偏移 `ijk − 8B`。
- 激活和回收以块为单位：一个块要么整体活跃，要么整体不存在。第一版没有体素级的活跃标记（与 OpenVDB 的差异，见第 11 节）。

### 3.2 存储

| 部分 | 内容 |
|---|---|
| 块表 | 槽位 → 块坐标，长度 = 已分配槽位数 |
| 页表 | 块坐标 → 槽位。有包围盒时是按块坐标直接索引的扁平数组；无包围盒时是 GPU 上的开放寻址哈希表 |
| 空闲槽位 | 回收的块放回这里，下次激活复用 |
| 属性缓冲 | 每个属性一个大缓冲，按"槽位 × 512 + 块内线性偏移"存放（属性之间是 SoA） |

### 3.3 变换和包围盒

- `transform`：体素坐标到世界坐标。可以是仿射变换，也可以是视锥变换（近大远小）。
- `bounds`：可选，体素坐标的半开区间 `[lo, hi)`。有包围盒时才能使用"填满"和非 constant 的边界行为。

### 3.4 属性

| 字段 | 取值 | 含义 |
|---|---|---|
| 名字 | 如 `density`、`vel` | |
| 类型 | `float`、`float2`、`float3`、`float4`、`int` | |
| `background` | 与类型相同 | 未激活位置的读值 |
| `border` | `constant`、`repeat`、`streak`、`sdf` | 包围盒外的读法（第 4 节） |
| `at` | `center`、`faces` | 值定义在体素中心，还是三个方向的面中心（MAC 网格） |

`at = faces` 时，属性是三个标量分量，第 `a` 个分量存在体素 `ijk` 的低侧面上（`ijk − ½ e_a` 处）。每个轴的高侧最外一层面属于下标 `hi` 的那个体素，所以面属性的有效下标范围在该轴上是 `[lo, hi]`，激活时包围盒在该轴高侧多带一层。

## 4. 读取语义

对任意整数位置 `ijk`，按顺序判断：

1. **在包围盒外**（只有设了包围盒才会出现）：按 `border` 处理
   - `constant`：返回 `background`。
   - `repeat`：把坐标按包围盒尺寸取模，读盒内对应位置。
   - `streak`：把坐标夹到盒内最近的位置去读。
   - `sdf`：夹到盒内最近的位置 `c` 读值，再加上 `ijk` 与 `c` 之间的世界距离。用于有向距离场，盒外继续保持"离表面的距离"的含义。
2. **在盒内（或无包围盒），所在块未激活**：返回 `background`。
3. **所在块已激活**：返回存储值。

第 1 步夹回来的位置如果落在未激活块上，按第 2 步返回 `background`。

**采样**：世界坐标先变换到体素坐标，再对 8 个相邻值做三线性插值。8 个角各自按上面的三步读取。`at = center` 时，体素 `ijk` 的值位于 `ijk + ½`；`at = faces` 时按面中心的位置插值。采样点恰好落在值的位置上时，结果等于该值，不受插值误差影响。

## 5. 稠密体积的能力在这里怎么做

| 稠密体积的能力 | 统一体积里的做法 |
|---|---|
| 固定包围盒和分辨率 | 设 `bounds`，再 Activate 到包围盒 |
| 边界行为 Constant / Repeat / Streak / SDF | 属性的 `border`（第 4 节） |
| O(1) 随机访问 | 有包围盒时页表是扁平数组，一次间接寻址 |
| 硬件三线性采样、视口渲染 | 第一版手写插值；以后做成带 1 体素外边的块图集，用 3D 纹理的硬件插值 |
| FFT、多重网格等需要整块网格的算法 | 内部在包围盒内临时展开成稠密数组，算完写回。用户看不到类型变化 |
| 错位速度场（MAC） | `at = faces` |
| 视锥体积 | `transform` 用视锥变换 |
| 体素下标运算、按切片处理 | 体素坐标是普通整数，切片就是限定某一轴的坐标 |

VDB 那边的能力（无界、背景值、激活、扩张、回收、level set）是这种结构的原生操作。

## 6. 操作

| 操作 | 作用 |
|---|---|
| Activate | 激活包围盒、另一个 Volume 的活跃区，或几何体附近一定距离内的块。用来"变稠密" |
| Dilate | 把活跃区向外扩 n 个体素（按块取整） |
| Prune | 回收所有属性都等于背景值（在容差内）的块。用来"变稀疏" |
| Auto Prune | Volume 上的开关：开时每次 kernel 后自动 Prune；关时保持活跃区不变，也就是稠密状态 |
| Set Bounds / Clear Bounds | 设置或去掉包围盒。去掉后 `border` 一律按 `constant` 处理 |
| Resample | 把属性重新采样到另一个变换和分辨率上 |
| Combine | 两个 Volume 按 并集 / 交集 / 以 A 为准 合并活跃区，再逐体素运算属性 |

kernel（DLK，见 `docs/kernel-language.md`）只遍历活跃块里的体素。运行前，宿主按 kernel 的读取半径自动 Dilate 写入目标。

### 6.1 功能覆盖清单

下表把 Houdini 的体积节点（稠密 Volume 一列、VDB 一列）归到统一 Volume 的操作上。一个操作替代两边的同类节点。节点名来自 Houdini 常用节点，实现前在本机 Houdini 的 Tab 菜单里逐个核对并补漏。

| 类别 | 稠密 Volume 节点 | VDB 节点 | 统一 Volume 的操作 |
|---|---|---|---|
| 创建 | Volume | VDB | Create（可选包围盒） |
| 类型转换 | Convert Volume | Convert VDB | 不需要，删除 |
| 由网格生成 | Iso Offset、Volume SDF | VDB from Polygons、VDB Topology to SDF | Rasterize Mesh（SDF 或雾密度） |
| 由点生成 | Volume Rasterize Attributes | VDB from Particles、VDB from Particle Fluid | Rasterize Points（第二版需要原子累加） |
| 范围和活跃区 | Volume Bound、Volume Resize | VDB Activate、VDB Activate SDF、VDB Clip | Activate、Dilate、Prune、Clip、Set Bounds |
| 逐体素计算 | Volume Wrangle、Volume VOP、Volume Arithmetic、Volume Mix、Volume Ramp、Volume Adjust Fog | VDB Combine（逐值运算部分） | DLK kernel、Combine |
| 合并、拆分 | Volume Merge | VDB Merge、VDB Vector Merge、VDB Vector Split | Merge（活跃区取并集）、属性分量拆合 |
| 滤波 | Volume Blur、Volume Feather | VDB Smooth | Filter：均值、高斯、中值 |
| 卷积 | Volume Convolve 3×3×3 | 无 | Convolve：任意卷积核，半径不限于 1 |
| 微分算子 | Volume Analysis | VDB Analysis | Gradient、Divergence、Curl、Laplacian、Curvature、Length |
| 全局运算 | Volume FFT | 无 | FFT（包围盒内临时展开） |
| 压力和势流 | （DOP 中的投影微解算器） | VDB Project Non-Divergent、VDB Potential Flow | Poisson：FFT 和活跃块上的共轭梯度两种解法 |
| 平流和速度 | Volume Velocity、Volume Trail、Volume Optical Flow | VDB Advect、VDB Advect Points | Advect（DLK 写成）、Trail |
| Level set | — | VDB Renormalize SDF、VDB Reshape SDF、VDB Smooth SDF、VDB Morph SDF、VDB Extrapolate、VDB Fracture、VDB Segment by Connectivity | LevelSet 一组操作，大部分用 DLK 写成 |
| 布尔 | — | VDB Combine（SDF 并、交、差） | Combine 的 SDF 模式 |
| 采样和重采样 | Volume Resample | VDB Resample | Resample |
| 切片 | Volume Slice | 无 | Slice：输出二维图层，可直接接入合成图 |
| 统计 | Volume Reduce | VDB Diagnostics（部分） | Reduce：最小、最大、平均、求和 |
| 提取网格 | Convert（转多边形） | Convert VDB（转多边形）、VDB to Spheres | Mesh：等值面提取；Spheres |
| 显示 | Volume Visualization | VDB Visualize Tree | 视口体渲染、块结构显示 |
| 多分辨率 | — | VDB LOD | 未决（第 13 节自适应分辨率） |
| 点数据 | — | VDB Points 一组 | 不纳入：点就是点几何，用 mesh 的 point 属性加邻域查询 |
| 二维 volume | Heightfield 一组 | — | 地形高度图就是二维 volume，但不强求跟三维 volume 共享实现 |

第一版只实现 Create、Activate、Dilate、Prune、Set Bounds、DLK kernel 和 Resample，其余按本表陆续补齐。每补一个操作，在第 10 节加一条可用自制数据复现的验收用例。

## 7. GPU 实现要点

**实现方式**：所有操作建议用同一套 GPU DSL 写，同一份代码跑 CUDA 后端和 CPU 后端，不维护单独的 CUDA C++ 或 CPU 版本。存储布局保持本文第 3 节的一层 8³ 块加页表，不采用 NanoVDB 的多层树。DLK 降级时直接调用同一套底层函数（遍历、读取、邻居、采样），前端语言和内置操作因此共用一份代码。

**可以从动态 NanoVDB 借用的算法**（Sifakis 等，*Dynamic GPU Sparse Grids and Voxel-sequential Processing in NanoVDB*，ACM TOG / SIGGRAPH Asia 2026；代码在 OpenVDB 仓库 `nanovdb/`，Apache-2.0）。只借算法，按本文第 3 节的块结构重写；真正移植代码时在实现仓库自己的 README「借鉴」表和 NOTICE 里登记具体文件和提交号：

| NanoVDB 里的 | 用在这里 |
|---|---|
| `tools/cuda/TopologyBuilder.cuh` 改拓扑的公共流程（标记、前缀和、建新拓扑，改的时候新旧两份拓扑同时在内存里） | Activate、Dilate、Prune、Clip 和 Combine 的活跃区部分共用的一套流程 |
| `tools/cuda/DilateGrid.cuh` | Dilate，以及 kernel 运行前按读取半径扩张 |
| `tools/cuda/PruneGrid.cuh`（按掩码回收） | Prune、Clip、Combine 的交集和差集 |
| `tools/cuda/MergeGrids.cuh`（活跃区并集） | Merge、Combine 的并集 |
| `tools/cuda/RefineGrid.cuh`、`CoarsenGrid.cuh` | Resample 的 2 倍细分、粗化，以后的多分辨率 |
| `tools/cuda/MeshToGrid.cuh`、`PointsToGrid.cuh` 和 `util/cuda/Rasterization.cuh` | Rasterize Mesh、Rasterize Points 的活跃区部分 |
| `tools/VoxelBlockManager.h` / `tools/cuda/VoxelBlockManager.cuh`（按体素顺序访问，活跃体素序号到块和块内偏移的反查，3×3×3 模板） | `over voxel v` 的遍历和 `neighbors6` |
| `math/Stencils.h`（Grad、WENO、Curvature 模板） | Gradient、Curvature 和 LevelSet 一组 |
| `tools/GridStats.h` | Reduce |

NanoVDB 只给改拓扑这一层，不处理值。布尔（SDF 并、交、差）、Clip 的值、Filter、Convolve、FFT、Poisson、Advect、LevelSet、Resample 的值、提取网格、Slice 都要自己写 kernel。

NanoVDB 的改拓扑代码用 cub / thrust 做前缀和、压缩和排序。换一套 GPU DSL 时如果没有现成的，要先实现这三样并行原语，CUDA 和 CPU 后端都要测。

- 遍历：一维调度，线程数 = 活跃块数 × 512。线程号除以 512 得槽位，查块表得块坐标，加上块内偏移得到 `ijk`。
- 邻居读取：块内的邻居直接算地址；跨块时查页表。**同块快速路径**：当调用方（比如 diffuse、advect、divergence 这类 kernel）已经知道自己体素的槽位和所在块时，把这两样连同待查坐标一起传给读取函数；命中时（邻居落在同一块里）直接用传入的槽位，完全不碰页表或哈希表的查找，不命中（跨块、越界）才落到原来的查找路径。对外的任意点查询接口拿不到这种提示，总是走慢路径。
  动机：以自动向量化为主的 CPU 后端（比如 LLVM 的循环向量化）面对块内固定偏移、无分支的访存本该能向量化，但哈希页表的探测通常是不定次数循环，向量化器处理不了；扁平页表的查找虽是一次数组读，仍是逐线程不同地址的间接寻址。块内邻居是多数情形（diffuse 的 6 邻居里，体素不贴块边时全部命中；divergence 读本体素自身的三个面分量必然命中），绕开查找能让这部分退化成纯局部偏移运算，对 GPU 后端也省一次间接寻址。
- 采样：8 次读取各自查页表，同样套用上面的块内快速路径。第一版不做缓存优化。
- 激活、回收在 GPU 上做：先标记，再对标记做前缀和，得到新槽位，最后更新页表和块表。哈希表第一版可以先在主机侧重建，GPU 只读；要不要搬到 GPU kernel 上取决于改拓扑在整体预算里占多大比例（实测取决于具体用例：如果每帧只读回一次结果，主机往返通常可以接受；如果每个子步都要维护拓扑，往返开销就必须先测过)。

## 8. 与外部数据的关系

- **导入 / 导出 OpenVDB 文件（.vdb）**：一个 VDB grid 对应一个属性，多个 grid 合进一个 Volume 时活跃区取并集。Houdini 的稠密 Volume 在 Houdini 里先转成 VDB 再导出。引入 OpenVDB 库时，在 NOTICE 和 README 里登记版本和许可。
- **视口显示**：现有的气体体渲染器读的是稠密数组。过渡期先在包围盒内展开成稠密数组给它，之后再改成直接读块。

## 9. 从固定稠密盒迁移

常见的稠密气体求解器用固定的开放盒：标量在体素中心，`u, v, w` 是三套独立的 MAC 面网格，压力投影用 FFT。迁移到 Volume 的方式：

- 标量 → `at = center` 的属性，速度 → `at = faces` 的一个属性；
- 包围盒 = 原来的求解域，Auto Prune 关，即稠密状态；
- FFT 投影走第 5 节的"临时展开"路径。

迁移后，原求解器的测试应原样通过。迁移不放进第一版，第一版只交付 Volume 本身和下面的测试。

## 10. 验收测试

所有断言都通过第 4 节的读取接口按坐标取值，不直接比较底层数组。

| 编号 | 用例 | 预期 |
|---|---|---|
| V1 稠密等价 | 32³ 包围盒、全部激活，与一个纯稠密数组的参考实现跑同一个 diffuse 10 步 | 逐体素相等（float 容差 1e-6） |
| V2 激活扩张 | 空 Volume，只在一个位于块边上的体素放 6（它有一个邻格落在相邻块里），diffuse 一步，`rate = 1` | 该体素变 0，六个邻格各为 1，相邻块已被激活，其余为 0 |
| V3 边界行为 | 4×4×4 包围盒，值 = `i`，分别读 `i = −1` 和 `i = 4` | constant 返回背景值；repeat 返回 3 和 0；streak 返回 0 和 3；sdf 返回 0 + h 和 3 + h（`h` 为体素边长） |
| V4 回收 | 把一个块的值全部改回背景值，Prune | 块被回收，读取返回背景值，槽位进入空闲列表 |
| V5 页表等价 | 同一组数据分别用扁平页表和哈希表 | 所有读取结果相同 |
| V6 面属性 | 匀速面速度场，计算每个体素的散度 | 全部为 0；包围盒高侧的最外一层面可读写 |
| V7 采样 | 采样点恰好落在体素中心和面中心 | 返回存储值，不受插值误差影响 |
| V8 平流 | 匀速场，`velocity · dt` 恰好一个体素，写入目标 Dilate 1 | 密度整体平移一格，入流一侧边界为背景值 |

另外记录（不作为过关条件）：V1 中全激活分块相对纯稠密数组的耗时比。

V3 中 `sdf` 用例的值 `i` 只用于检验公式，并非真实的有向距离场。

## 11. 与 OpenVDB 的差异

- 块是固定的一层 8³，不是 VDB 的多层树（5-4-3）。超大范围或分辨率时，页表的内存比 VDB 大；换来的是 GPU 上一次查找就能定位。
- 没有体素级活跃标记，块内全部体素都算活跃。
- 没有 tile 值（整块一个常数而不分配存储）。全是同一个非背景值的块仍然占一整块内存。
- 包围盒和边界行为是 VDB 没有的，来自 Houdini 稠密 Volume。

## 12. 实现顺序

1. 主机侧参考实现（C++，不上 GPU）：块表、扁平页表、第 4 节的读取规则、Activate / Prune。用 V3、V4、V7 验证。
2. GPU 版：在 LuisaCompute 上实现遍历、读取、采样、激活和回收。V1、V2、V8 通过。
3. 哈希页表，V5 通过。
4. 面属性，V6 通过。

## 13. 未决问题

- 块大小：8³ 是否合适，还是 4³ / 16³。
- 自动向量化的 CPU 后端在原子操作和大 kernel 上是否可靠，性能是否够用（第 7 节的同块快速路径只是缓解，不是答案）。
- 是否需要体素级活跃标记，例如只想遍历某个形状内部的体素。
- 自适应分辨率：同一个 Volume 里不同区域用不同体素大小。
- 二维布局（8² 块）是否用来承载地形这类二维 volume（高度图）；是否值得和三维 volume 共享实现。
- 块图集和外边的具体格式，以及它与视口渲染器如何共用。
- 第 6.1 节的清单需在 Houdini 里核对一遍，补上遗漏的节点。
