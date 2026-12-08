# DLK 内核语言规格（草案 v0.1）

DLK（DynaLink Kernel）是 DynaLink 的几何与体积内核语言：独立的文本语言，缩进语法，用 C++ 写的翻译器直接构建 LuisaCompute 的 AST（`FunctionBuilder`），不经过它的 C++ DSL。源文件扩展名 `.dlk`。名字是暂定的，改名只影响本文和扩展名。

状态：规格草案，还没有可运行的程序。本文同时是第一版的验收标准。

## 1. 目标

1. 验证 LuisaCompute 的 AST 层能否承担 Houdini 几何（多边形、体积）与动力学模块中的逐元素计算。
2. 提供一门精简的命令式前端语言，定位相当于 VEX 的 wrangle：一个 kernel 对一类元素做一次并行遍历。
3. 只有一种体积，不再有 Volume / VDB 之分（见 `docs/volume.md`）。

### 第一版不做

- 改拓扑：增删点和图元、Fuse、Extrude、Boolean。
- 往别的元素上写（散射）和原子归约。
- 字符串、动态数组、字典、用户自定义函数、递归。
- 自适应分辨率体积、二维布局体积。
- 多个 kernel 在一个文件里互相调用；kernel 之间的串联由节点图负责。

## 2. 总体结构

```
.dlk 文本 ──解析──▶ 语法树 ──语义检查──▶ 类型化语法树 ──降级──▶ Luisa AST (FunctionBuilder)
                                                                 │
宿主运行时：属性缓冲、邻接表、体积块和页表、双缓冲交换、活跃区扩张 ◀──┘ 调度
```

- 翻译器、运行时都是 C++。
- 同一份 kernel 按"源码 + 绑定的属性类型"缓存编译结果。
- 后端优先用 CUDA。DX 后端在 DynaLink 中遇到过 XIR→DXIL 生成非法着色器的问题。

## 3. 几何数据模型

### 3.1 mesh（多边形）

沿用 Houdini 的四级属性：point、vertex、primitive、detail。多边形用"每个图元的顶点偏移数组 + 顶点到点的索引数组"存储。

第一版只开放：

- point 属性的读写；
- `mesh.neighbors(p)`：与 `p` 共享一条边的点。宿主侧从多边形拓扑生成 CSR 邻接表（`offsets`、`indices`），拓扑不变时缓存复用。

### 3.2 volume

只有一种体积，规格见 [`docs/volume.md`](volume.md)：分块稀疏存储，稠密是它的一种状态；属性带背景值、边界行为和采样位置。

## 4. 体积在 kernel 里的行为

### 4.1 遍历与活跃区扩张

- `over voxel v` 遍历的是写入目标在扩张后的活跃体素。
- 运行前，宿主按 kernel 的读取半径扩张活跃区：
  - `neighbors6` 的半径是 1，由翻译器静态得出；
  - `sample` 的读取位置在运行时才知道。第一版由节点参数 `dilate`（体素数，默认 0）指定；处于稠密状态的体积不需要扩张。

## 5. 语言

### 5.1 示例（三段验收 kernel）

```
kernel smooth(mesh, step: float) over point p:
    read  position: float3
    write position
    center = average(position[n] for n in mesh.neighbors(p), default = position[p])
    position[p] = lerp(position[p], center, step)

kernel diffuse(volume, rate: float) over voxel v:
    read  density: float
    write density
    around = average(density[n] for n in volume.neighbors6(v), default = density[v])
    density[v] = lerp(density[v], around, rate)

kernel advect(volume, dt: float) over voxel v:
    read  density: float, velocity: float3
    write density
    source = volume.position(v) - velocity[v] * dt
    density[v] = density.sample(source)
```

### 5.2 词法

- 缩进表示块，只允许空格，每层 4 个。
- `#` 到行尾是注释。
- 标识符：`[A-Za-z_][A-Za-z0-9_]*`。
- 数字：`1`、`1.0`、`1e-3`。整数字面量在需要浮点的位置自动转成 `float`。

### 5.3 语法（简化 EBNF）

```
file      = { kernel }
kernel    = "kernel" NAME "(" GEO { "," param } ")" "over" DOMAIN NAME ":" INDENT
              read write { stmt } DEDENT
GEO       = "mesh" | "volume"
DOMAIN    = "point" | "voxel"
param     = NAME ":" type
read      = "read" attrdecl { "," attrdecl }
write     = "write" NAME { "," NAME }
attrdecl  = NAME ":" type
type      = "float" | "int" | "bool" | "float2" | "float3" | "float4"
stmt      = NAME "=" expr
          | NAME "[" NAME "]" "=" expr
          | "if" expr ":" block [ "else" ":" block ]
expr      = 常规的算术、比较、逻辑运算 | call | index | reduction
index     = NAME "[" NAME "]"
reduction = REDUCER "(" expr "for" NAME "in" range "," "default" "=" expr ")"
REDUCER   = "average" | "sum" | "min" | "max"
```

`mesh` 必须配 `point`，`volume` 必须配 `voxel`。局部变量第一次赋值时确定类型，之后不能改变类型。

### 5.4 内置

| 类别 | 名称 |
|---|---|
| 数学 | `lerp`、`clamp`、`abs`、`min`、`max`（两参数）、`floor`、`sqrt`、`exp`、`sin`、`cos` |
| 向量 | `float3(x, y, z)`、`.x .y .z`、`dot`、`cross`、`length`、`normalize` |
| mesh | `mesh.neighbors(p)` |
| volume | `volume.neighbors6(v)`、`volume.position(v)`、`volume.voxel_size`、`attr.sample(world_pos)` |
| 归约 | `average`、`sum`、`min`、`max`，都必须写 `default` |

带生成式参数的 `min` / `max` 是归约，两个普通参数的是数学函数。

## 6. 语义规则

1. **读写必须声明。** 读未声明在 `read` 里的属性、写未声明在 `write` 里的属性，都是编译错误。写入的属性如果也要读，必须同时出现在 `read` 里。
2. **读旧写新。** 同一个名字同时在 `read` 和 `write` 里时，运行时为它准备两份缓冲：读到的都是 kernel 开始前的值，写进去的在 kernel 结束后统一生效。
3. **只写当前元素。** 赋值左边的下标必须是 `over` 引入的遍历变量。`position[n] = …` 是编译错误。
4. **归约必须给默认值。** 邻居集合为空时返回 `default`。`default` 表达式在任何情况下都要求值并做类型检查，但只在集合为空时被采用。
5. **每个写入属性在所有控制流路径上最多赋值一次。** 有路径没有赋值时，写入当前的旧值（相当于不变）。
6. **体积边界。** `neighbors6` 跳过包围盒外的邻格，只对剩下的求平均；包围盒内但未激活的邻格读背景值。`sample` 按 `docs/volume.md` 第 4 节的读取规则取值。
7. **坐标约定。** `volume.position(v)` 是体素中心的世界坐标，`sample` 用同一约定：采样点恰好在体素中心时返回该体素的值，不做插值。

## 7. 降级到 Luisa AST

| DLK | Luisa AST |
|---|---|
| `kernel … over point p` | 一维 kernel，`dispatch_id().x` 即 `p`，线程数 = 点数，越界提前返回 |
| `kernel … over voxel v` | 一维 kernel，线程数 = 活跃块数 × 512；由块号查块坐标表，再加块内偏移得到 `v` |
| 读属性 `x[i]` | 对旧缓冲的 `buffer.read` |
| 写属性 `x[p] = e` | 对新缓冲的 `buffer.write` |
| 标量参数 | kernel 参数（uniform） |
| `mesh.neighbors(p)` 上的归约 | 在 CSR 区间 `offsets[p] … offsets[p+1]` 上循环，累加和与计数，最后用 `select(count > 0, …, default)` |
| `neighbors6` 上的归约 | 展开成 6 次读取，每次带包围盒判断和页表查找 |
| `attr.sample` | 世界坐标 → 体素坐标，8 次页表查找 + 手写三线性插值 |

宿主每次调度负责：绑定新旧缓冲、需要时生成邻接表、按第 4.1 节扩张活跃区、调度结束后交换缓冲，Auto Prune 开启时再回收块。

## 8. 验收测试

所有体积测试按世界坐标读取体素值来断言，不直接比较底层数组，所以同一组断言同时适用于稠密状态和分块状态。

| 用例 | 输入 | 预期 |
|---|---|---|
| smooth | 三个点连成一条线，高度 0、3、0，`step = 0.5` | 三个点高度全是 1.5 |
| diffuse | 足够大的空网格，中心放 6，`rate = 1`，一开始只有中心块活跃 | 中心变 0，六个邻格各为 1 并且已被激活，其余为 0 |
| advect | 匀速场，`velocity · dt` 正好一个体素，`dilate = 1` | 密度整体平移一格，入流一侧边界为背景值 0 |

编译错误用例（每条都必须报错，错误信息指出行号）：

- `position[n] = …`：写到非当前元素；
- `average(…)` 没写 `default`；
- 读了没在 `read` 里声明的属性；
- 写了没在 `write` 里声明的属性；
- `mesh` 配 `over voxel`；
- `default` 的类型和归约结果的类型不一致。

## 9. 实现顺序与关卡

| 步骤 | 内容 | 过关条件 |
|---|---|---|
| 0 | 在本机 LuisaCompute（`next` 分支）确认 DSL 是否仍然先生成 AST、再转 XIR，确定翻译器的目标层 | 写一段说明放进本文第 10 节 |
| 1 | 手工用 `FunctionBuilder` 构建"每个元素加 1"，在 CUDA 后端跑通 | 结果正确；**过不了就不投入解析器** |
| 2 | 手工用 `FunctionBuilder` 构建 smooth（含 CSR 归约） | 第 8 节 smooth 用例通过 |
| 3 | 解析器 + 语义检查 + 降级，依次支持 smooth、diffuse、advect | 第 8 节全部用例通过，包括编译错误用例 |

## 10. 未决问题

- 步骤 0 的结论：翻译目标是 AST 还是 XIR。
- `sample` 的扩张半径能否从速度场的最大值自动估算，代替 `dilate` 参数。
- 第二版的散射写入和 addpoint：计划用原子计数器 + 追加缓冲区 + 事后压缩，语义上对应 VEX 的"先排队、跑完统一生效"。
