# 瑞士表实验：用 16 个控制字节筛选 16 个槽位

单线程 C++20 哈希表，键和值都是 64 位无符号整数。支持查询、插入或覆盖、删除、扩容与墓碑清理。标量版和 SSE2 版共用同一个 `Table`，唯一替换的是“给一组控制字节和一个目标字节，返回匹配位置”的函数。[完整实现](swiss_table.hpp) · [可运行的单组示例](show_group.cpp)

## 先看一次查找

```sh
mkdir -p build
g++ -std=c++20 -O3 show_group.cpp -o build/show_group
./build/show_group
objdump -d -Mintel --disassemble=simd_mask build/show_group
```

示例故意把指纹相同的三个键放到第 2、7、13 槽。查找 298 时，三个键的指纹都是 `0x2a`，第 4 槽已经删除。指纹命中只说明“值得读一次完整键”。

```text
H2=0x2a  mask=0x2084  bits[15..0]=0010000010000100
lane 2: key=42 -> fingerprint collision
lane 7: key=170 -> fingerprint collision
lane 13: key=298 -> match
```

| C++ 操作 | CPU 所做的事 |
|---|---|
| `_mm_loadu_si128` | 一次读出 16 个连续的控制字节 |
| `_mm_set1_epi8` | 把查询指纹复制到寄存器的全部 16 个字节位置 |
| `_mm_cmpeq_epi8` | 对应位置逐字节比较，相同处变成 `0xff`，不同处变成零 |
| `_mm_movemask_epi8` | 每个字节取一个最高位，压成 16 位候选掩码 |
| `std::countr_zero(mask)` 与 `mask &= mask - 1` | 找到下一个候选槽位，然后清掉这一位 |

这次 GCC 在 `simd_mask` 中实际生成了 `movdqu`、`pcmpeqb`、`pmovmskb`。只需要对候选位置读取完整的 64 位键。若一组有 12 个不同的键，且 7 位指纹均匀独立，一次查找不存在的键平均产生 12/128 个假候选。是否需要探测下一组还取决于该组有没有空位。[Abseil 官方设计说明](https://abseil.io/about/design/swisstables)

## 顺着源码读其他优化

1. **先扫元数据。** 每个槽位有一个控制字节，表示空、已删除，或已占用时的 7 位指纹。键值连续存放在另一块数组。代码在 `probe` 中先用指纹产生候选，再用完整键确认。表按 16 槽分组，每次读取都在分配范围内。
2. **从一组探测到下一组。** 本实现用哈希的低 7 位作为指纹，用其余位选择起始组。组数是 2 的幂，按三角数偏移 0、1、3、6……探测，可以走遍所有组。组内先验证全部候选，再用空位判断是否可以结束未命中查找。
3. **删除后保持查找路径连通。** 检查被删键实际所在的固定组。组内已有 empty，就把该槽直接标为 empty；组内没有 empty，就留下墓碑，以便查到后续组中的键。插入时记下第一个墓碑，继续确认没有重复键后再复用。
4. **控制探测长度。** 活跃槽与墓碑合计最多占 7/8。碰到阈值时，活跃元素装得下就用原容量重建清理墓碑，装不下才翻倍。有 n 个待测键时用 `Table(n)` 一次预留容量。数组增长会使旧指针失效。

### 正确性

```sh
g++ -std=c++20 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer test.cpp -o build/test
./build/test
```

测试穷举 SSE2 的 65,536 种候选掩码，包括非对齐读取。强制全部键的完整哈希相同，覆盖跨组、回绕、越过墓碑更新重复键及复用墓碑。另测同容量清理、翻倍扩容，每种扫描实现各与 `std::unordered_map` 差分检查 15 万次随机操作。已在 WSL x86-64 跑过 ASan 与 UBSan。

## 速度怎么比

| 具体对照 | 固定的条件 | 能回答的问题 |
|---|---|---|
| 自写标量 ↔ 自写 SSE2 | 同一份 C++、键值布局、完整哈希、初始容量、探测顺序，仅分组比较不同 | SIMD 扫控制字节带来了多少变化？ |
| 自写 SSE2 ↔ Abseil `flat_hash_map` ↔ libstdc++ `unordered_map` | 都使用相同的 64 位 Mix64、键和值及输入文件 | 连续槽位与节点式实现的整体代价如何？Abseil 自己控制分组、寻址及容量策略。 |
| Rust `std::collections::HashMap` 默认 ↔ 指定 Mix64 | 相同容器、编译器和输入，更换 `BuildHasher` | 小整数键上，默认哈希策略与表本身各占多少影响？默认随机种子也会改变探测路径。 |
| Java `HashMap<Long,Long>` ↔ `HashMap<Key,Long>` | 相同输入，查询键对象在计时前创建，JVM 预热 | 同一 JDK 节点式表面对默认整数键和自定义哈希键表现如何？自定义键类型与比较路径也随之变化。 |

Mix64 采用 SplitMix64 的终结混合步骤。C++ 和 Rust 控制组获得相同的 64 位输出。Java 的 `hashCode()` 接口只有 32 位，自定义键把相同 Mix64 的高、低半部异或折叠，OpenJDK 随后再做 `h ^ (h >>> 16)`。Java 的装箱、GC、JIT 和对象访问都属于实际执行成本。Rust 的标准表基于 SwissTable，文档所列默认哈希为带随机种子的 SipHash 1-3，会随版本变化。相同表家族仍可能有不同的探测次数、内存访问成本和机器码。[Rust 标准库](https://doc.rust-lang.org/std/collections/struct.HashMap.html) · [OpenJDK HashMap 源码](https://github.com/openjdk/jdk21u/blob/master/src/java.base/share/classes/java/util/HashMap.java) · [libstdc++ 哈希表源码](https://github.com/gcc-mirror/gcc/blob/releases/gcc-14.2.0/libstdc%2B%2B-v3/include/bits/hashtable.h)

### 重跑基准

在 Linux/WSL 的项目目录执行。只跑 C++ 时只需 G++ 和 Python 3，其他驱动是可选项。

```sh
mkdir -p build/classes
g++ -std=c++20 -O3 -DNDEBUG -fno-tree-vectorize bench.cpp -o build/bench
taskset -c 2 python3 bench/run.py --cpp ./build/bench --out build/cpp-run
```

下面是完整对照。系统需有 Rust、JDK 17+、Abseil 的开发头文件和 pkg-config 元数据。将核号 2 换成当前系统允许使用的 CPU。非 x86 平台可以向驱动传 `--scalar-only`。允许编译器自动向量化的对照只需去掉 `-fno-tree-vectorize`，把结果写入另一目录。

```sh
g++ -std=c++20 -O3 -DNDEBUG -fno-tree-vectorize -DSWISS_WITH_ABSL bench.cpp \
  $(pkg-config --cflags --libs absl_flat_hash_map) -o build/bench
rustc --edition=2021 -C opt-level=3 bench/rust_map.rs -o build/rust_bench
javac --release 17 -d build/classes bench/JavaMap.java
taskset -c 2 python3 bench/run.py --cpp ./build/bench --absl --rust ./build/rust_bench \
  --java java --classes build/classes --out build/all-run
```

[基准驱动](bench/run.py)生成唯一键和与之不相交的缺失键，各实现按完全相同的顺序建表和查询。每轮都按独立预期值核对命中数与结果校验和。默认测 12,288 / 98,304 个键，命中率 0%、50%、100%，每轮 131,072 次查询。输入、建表、Java 装箱和输出均在计时区间外，计时含哈希、查找与校验和累加。同一查询流重复使用，测的是预热后的批量查询。驱动打乱独立进程的执行次序，各进程顺序运行。

- `manifest.json` 记录随机种子、CPU 亲和范围和每份输入的 SHA-256。重跑前用它核对数据。
- `rounds.csv` 保留每一轮的平均 ns/op 和容量字段。自写表报槽数，libstdc++ 与 Abseil 报 `bucket_count()`。Rust 的 `capacity()` 是无需重新分配可容纳的元素数，Java 报构造器请求容量。以大表为例，自写表为 131,072 槽（75%），libstdc++ 为 136,607 桶（约 72%），Rust 上报 114,688。原始字段不能直接作为各语言相同的负载因子。
- `summary.csv` 先取每个进程各轮的中位数，再对三个进程取中位数，同时保留进程间的最小值与最大值。这是批量平均查找成本，不提供逐请求尾延迟。

## 第一次实测

WSL2，Intel Core Ultra 5 125H，固定逻辑 CPU 2。GCC/libstdc++ 13.3、Rust 1.98.1（LLVM 22.1.8）、OpenJDK 21.0.3 HotSpot（128–512 MiB 堆）、Ubuntu Abseil 20220623.1。每组开 3 个进程，各预热 12 轮、采样 7 轮。下表选 **98,304 个键**，单位为 ns/次。[六种工作负载汇总](results/2026-11-26-wsl2/summary.csv) · [逐轮数据](results/2026-11-26-wsl2/rounds.csv) · [输入与核号](results/2026-11-26-wsl2/manifest.json)

| 实现与哈希 | 全未命中 | 半数命中 | 全命中 |
|---|---:|---:|---:|
| 自写标量 · Mix64 | 20.47 | 23.69 | 12.11 |
| 自写 SSE2 · Mix64 | 6.92 | 11.31 | 4.59 |
| Abseil flat_hash_map · Mix64 | 6.15 | 11.00 | 4.49 |
| C++ unordered_map · Mix64 | 19.53 | 27.26 | 14.00 |
| C++ unordered_map · 默认 | 17.36 | 23.10 | 13.25 |
| Rust HashMap · Mix64 | 6.05 | 11.21 | 3.95 |
| Rust HashMap · 默认 | 10.86 | 16.57 | 11.97 |
| Java HashMap · Mix64 折叠到 32 位 | 25.63 | 44.84 | 30.09 |
| Java HashMap · 默认 Long | 30.95 | 31.59 | 49.46 |

在半数命中的大表上，显式 SIMD 相对自写标量快约 2.10 倍。主测的 C++ 禁止编译器自动向量化，显式 SSE2 仍然生效。第二次使用常规 GCC `-O3`，标量为 **23.48**、SSE2 为 **12.68 ns/次**；检查独立掩码函数的汇编，前者仍用逐字节判断，后者用 `pcmpeqb/pmovmskb`。两次运行都支持 SIMD 有收益，倍数会变。主测标量三个进程的中位数范围为 22.51–45.11 ns/次，细小差距应留待更多重复或裸机复测。[自动向量化开启时的结果](results/2026-11-26-wsl2/auto/summary.csv)

## 接下来最值得单独测的变量

| 实验 | 怎样保持可比 | 记录什么 |
|---|---|---|
| 负载与缓存 | 以固定槽数为基准把自写表填到 50%、75%、87.5%，分别跨越 CPU 缓存容量。相同输入和哈希函数，每次只调整一个条件 | 查询组数、完整键比较次数、ns/op、缓存未命中。计数器与纯计时分开跑 |
| 插入、删除、墓碑 | 回放同一串插入、删除、更新。固定活跃键数，另做允许扩容的端到端测试，用参考表逐步比结果 | 操作吞吐、墓碑比例、重建次数、重建尖峰 |
| 内存与后端 | 单独进程测空表及填充后的增量分配，并补一组近似相同内存预算。Java 单列对象分配与 GC，裸机固定核并记录频率策略 | 每个活跃键的字节数、硬件计数器、不同键长或分布下的结果 |
| Java 复核 | 将同一输入接入 JMH，逐 fork 预热，记录 JIT/GC 与误差，再与本驱动交叉核对 | 多次独立 JVM 的分布及分配量。[OpenJDK JMH](https://openjdk.org/projects/code-tools/jmh/) |
