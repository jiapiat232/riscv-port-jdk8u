# OpenJDK 8u RISC-V Port 开发与设计文档体系

本项目旨在为 OpenJDK 8u（JDK 8 Updates）提供完整、高性能、工业级的 RISC-V 64位（`riscv64`）原生硬件架构端口（Port）。

本目录下的文档集专为人类开发者与 AI Coding Agent 设计，提供从环境搭建、架构决策、GC 屏障映射到分阶段实施路线的全套指导。

---

## 文档与任务看板索引

0. [项目任务总看板与实施追踪 (TASK-BOARD.md)](file:///Users/wujiahua/code/riscv-port-jdk8u/docs/TASK-BOARD.md)
   * 全局阶段进度矩阵（Phase 0 ~ Phase 12 Master Kanban）。
   * 各阶段编码前专属子看板（Sub-Boards）、细粒度 Sprint 卡片与执行 Checklist。

1. [项目背景与代际断层分析 (01-PROJECT-OVERVIEW-AND-BACKGROUND.md)](file:///Users/wujiahua/code/riscv-port-jdk8u/docs/01-PROJECT-OVERVIEW-AND-BACKGROUND.md)
   * 为什么需要在 2026 年开发 JDK 8u RISC-V Port？
   * 官方 RISC-V 端口（JEP 422）演进现状与 JDK 8u 的历史断层。
   * JDK 8 与现代 JDK（JDK 17/21+）在 HotSpot 核心架构上的四大断层。
   * 二进制兼容基线：为什么选用 Ubuntu 20.04 (Glibc 2.31) 作为构建与分发基准。

2. [Docker 交叉开发与调试环境搭建指南 (02-DEV-ENVIRONMENT-SETUP.md)](file:///Users/wujiahua/code/riscv-port-jdk8u/docs/02-DEV-ENVIRONMENT-SETUP.md)
   * 面向 Apple Silicon Mac (aarch64) 的轻量化容器方案。
   * 三级智能网络穿透策略（直连 -> 本地代理 -> 国内镜像兜底）与 AI Coding Agent 新人引导规范（SOP）。
   * 多架构工具链配置（GCC 9.4 交叉编译、Boot JDK 8、目标架构运行库）。
   * 自动化脚本工具箱使用手册（`configure.sh`, `make.sh`, `qemu-java.sh`, `qemu-gdb.sh`）。
   * QEMU 用户态仿真与 GDB Multiarch 指令级单步调试流水线。

3. [系统架构与子系统设计方案 (03-ARCHITECTURE-AND-DESIGN.md)](file:///Users/wujiahua/code/riscv-port-jdk8u/docs/03-ARCHITECTURE-AND-DESIGN.md)
   * “双镜像”移植策略：以 AArch64 (JDK 8) 为拓扑模板，以 RISC-V (JDK Mainline) 为指令/微架构源泉。
   * 汇编器（Assembler & MacroAssembler）与寄存器分配约定。
   * 内存模型（RVWMO）与并发原子操作（OrderAccess / Atomic）。
   * 全局安全点轮询（Global Safepoint Polling）与信号异常恢复机制。
   * 三大垃圾回收器屏障设计：Parallel Scavenge（卡表）、CMS（并发卡标记）、G1（SATB + Dirty Card 队列）。
   * 模板解释器（Template Interpreter）与 JIT 编译器（C1 / C2 riscv64.ad）设计。
   * 硬件扩展支持策略：RVC（16位压缩指令与缓存行对齐保护）、Zba/Zbb 位操作、RVV 1.0 矢量优化。

4. [分阶段里程碑与实施路线图 (04-ROADMAP-AND-MILESTONES.md)](file:///Users/wujiahua/code/riscv-port-jdk8u/docs/04-ROADMAP-AND-MILESTONES.md)
   * Phase 0 ~ Phase 6 的精确里程碑划分与验收准则。
   * 依赖甘特图与关键路径。
   * 质量保障、测试套件（jtreg, SPECjvm2008）与风险对策。

5. [QEMU on x86 仿真环境下的内存模型鸿沟与 RVWMO 漏洞掩盖深度解析 (05-QEMU-X86-MEMORY-MODEL-ANALYSIS.md)](file:///Users/wujiahua/code/riscv-port-jdk8u/docs/05-QEMU-X86-MEMORY-MODEL-ANALYSIS.md)
   * 什么是 QEMU TCG 动态二进制翻译机制？为什么执行指令的其实是物理 x86 芯片？
   * 硬件内存一致性模型代际鸿沟：x86 TSO（强模型）vs RISC-V RVWMO（极弱模型）。
   * 为什么在 x86 QEMU 下遗漏 `fence` 依然能 100% 跑通并发测试？“虚假安全性”的诞生与消解。
   * HotSpot JVM 致命实战反例：对象构造安全发布、GC 卡表写屏障与 `OrderAccess` 隐患。
   * 架构师应对策略：QEMU 快速迭代与真实 RISC-V 多核物理芯片双轨验证体系。

6. [为什么 QEMU 与 FPGA 仿真在物理与架构层面均无法验证多核弱内存并发（RVWMO）与生产级 JVM 稳定性 (06-WHY-QEMU-AND-FPGA-CANNOT-VALIDATE-CONCURRENCY.md)](file:///Users/wujiahua/code/riscv-port-jdk8u/docs/06-WHY-QEMU-AND-FPGA-CANNOT-VALIDATE-CONCURRENCY.md)
   * QEMU TCG 动态二进制翻译的基本块模型与执行本质。
   * FPGA 原型验证的三大物理死穴：10MHz vs 3GHz 频率陷阱、核心与主存时序“倒挂”、门级容量限制（无法容纳 64/128 核）。
   * QEMU 与 FPGA 必然漏检的四大类 JVM 核心缺陷（对象安全发布、GC 写屏障、JIT 代码 `fence.i` 广播、超多核 LR/SC 活锁）。
   * 数据中心芯片落地闭环：从 QEMU 图纸、FPGA 开机、回片 ES 实验室到生产金丝雀的四道防线体系。

7. [历史的血泪镜鉴：AArch64 服务器芯片商用化初期硬件 Errata 与 HotSpot JVM 弱内存并发缺陷深度实录 (07-HISTORICAL-SILICON-ERRATA-AND-JVM-CONCURRENCY-BUGS.md)](file:///Users/wujiahua/code/riscv-port-jdk8u/docs/07-HISTORICAL-SILICON-ERRATA-AND-JVM-CONCURRENCY-BUGS.md)
   * HotSpot 源码官方实锤：`vm_version_aarch64.cpp` 中直接放弃支持早期硬件工程样片（`guarantee(_variant != 0)`）。
   * OpenJDK JBS 官方五大战役实录：JDK-8179954 (C1/C2 volatile 屏障不一致破坏 JMM)、JDK-8248219 (解释器 fast_storefield 漏屏障报随机 SIGSEGV)、JDK-8369506 (推测读取引发堆损坏与 NPE)、JDK-8327647 (markWord 锁还原缺 LoadLoad 屏障)、JDK-8233839 (数组存根发布屏障缺失)。
   * 多核总线雪崩：Cavium 48~96 核独占监视器互锁与 LL/SC 活锁风暴，催生 ARMv8.1-A LSE 单指令原子革命。
   * Linux 内核官方 `silicon-errata.rst` 硬件勘误清单与补丁机制。
   * 对 OpenJDK 8u RISC-V Port 的四大生死警示与工程规范（AMO 指令首选、屏障镜像统一、动态代码修补、真实物理机 JCStress 检验）。
8. [HotSpot C++ 编码规范与工程铁律 (08-HOTSPOT-CODING-STYLE-AND-STANDARDS.md)](file:///Users/wujiahua/code/riscv-port-jdk8u/docs/08-HOTSPOT-CODING-STYLE-AND-STANDARDS.md)
   * 规范定位与历史脉络（从 OpenJDK Wiki 到现代 hotspot-style.md 演变）。
   * C++98 / C++03 语言基准与禁用现代特性黑名单（禁用 auto, nullptr, constexpr, lambdas, range-for, <atomic>, STL）。
   * 六大内存分配基类契约（`ResourceObj`, `CHeapObj<mtTag>`, `StackObj`, `ValueObj`, `AllStatic`, `MetaspaceObj` 与 NMT 追踪）。
   * 异常处理体系（绝对禁止 C++ `throw`/`catch`，HotSpot 原生 `TRAPS` / `CHECK` 宏范式）。
   * RTTI 禁令与标准库替代品（禁用 `typeid`/`dynamic_cast`，使用 `GrowableArray` 与 `outputStream`）。
   * 断言与防御性检查分级（`assert` vs `guarantee`，`fatal`，`ShouldNotReachHere`，`Unimplemented`）。
   * 并发与无锁编程铁律（RVWMO 屏障映射、AMO 单指令铁律杜绝活锁）。
   * 文件组织三段式（`.hpp` 声明, `.inline.hpp` 热点内联, `.cpp` 实体）与命名排版格式约束。

9. [新架构移植指南：从零构建基础 libjvm.so 的适配矩阵与踩坑实录 (09-NEW-PORT-BOOTSTRAP-AND-PITFALLS-GUIDE.md)](file:///Users/wujiahua/code/riscv-port-jdk8u/docs/09-NEW-PORT-BOOTSTRAP-AND-PITFALLS-GUIDE.md)
   * 架构闭环目标定义：什么是“基础版本 libjvm.so 编译链接基线”（Linkable Minimal Baseline）？
   * 八大核心子系统最小适配矩阵（构建系统三元组、全局宏路由、CPU 寄存器体系、RVWMO 内存屏障/原子操作、Linux OS/CPU 信号粘合、LP64 栈帧回溯、汇编器基座、C1/C2 编译器骨架）。
   * Phase 1 实战踩坑全景复盘（全局寄存器别名 `zero` 污染数学库、C++98 语言基线降级、非 PCH 编译单元 `VM_Version` 包含断裂、ADLC `CallStubImpl`/`HandlerImpl` 链接未决、Serviceability Agent 构建解耦、Linux ELF `EM_RISCV` 与大页识别等 8 大核心陷阱）。
   * 新硬件架构移植工程化核对清单（Step-by-Step 19项阶段验收检查表）。

10. [Phase 6 全量测试加固与 Phase 7 上游（JDK 19 / Mainline）C2 优化及核心设施 Backport 架构指南 (10-PHASE7-C2-AND-INTRINSICS-BACKPORT-GUIDE.md)](file:///Users/wujiahua/code/riscv-port-jdk8u/docs/10-PHASE7-C2-AND-INTRINSICS-BACKPORT-GUIDE.md)
   * 四大工程流 32 项 Backport 特性全景依赖关系图（Feature Dependency DAG）。
   * 模块 1：`riscv_hwprobe` 系统调用探测、`UseConservativeFence=false` 与 38 条 Zba/Zbb/Zbs/Zicond 扩展指令及 [`riscv_b.ad`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv_b.ad) C2 规则库。
   * 模块 2：`StubRoutines::riscv::zero_blocks()`、32B/8B 批量展开 `ArrayCopy`、`BigInteger` 五大算子、四表查表 `CRC32`（解释器/C1/C2）与适配 JDK 8u `char[]` 的 UTF-16 `String`/`Array` 6 大内联算子。
   * 模块 3：C2 `opto/` 共享优化（`does_not_escape_thread`、`compute_MemBar_redundancy`、`RotateLeft/Right`、`Min/Max`、`CopySignF/D`、`UDiv/UMod/UMulHiL` 无符号除模、`SWPointer` 溢出修复与 `PhaseChaitin::split_USE` 修复）。
   * 模块 4：RVWMO 冗余 `MemBar` 消除（`unnecessary_membar_*`）、CompressedOops 优化与动态释放 `R8(fp)` / `R27(heapbase)`。
   * 9 大经典跨版本踩坑实录（Pitfalls `#35` ~ `#43`，含 `fastdebug` `-O3` 内联符号、`release` `jniFastGetField`、JDK 8u `vfork` + `opendir` glibc `main_arena` 死锁 vs JDK 19/27 `POSIX_SPAWN`、`CopySignD` 三元匹配等）。

11. [Phase 8 全栈可观测性（JFR / SA Core Dump）、C2 Wave 2 深度优化与高价值底层 Bug 复盘指南 (11-PHASE8-DIAGNOSTICS-AND-WAVE2-GUIDE.md)](file:///Users/wujiahua/code/riscv-port-jdk8u/docs/11-PHASE8-DIAGNOSTICS-AND-WAVE2-GUIDE.md)
   * Phase 8A：在线 Attach 诊断工具集（35/35）、JFR 全集（434/434）与 RISC-V 64 Serviceability Agent（`libsaproc.so` + `sa-jdi.jar`）离线 Core Dump 完整移植（6/6）。
   * Phase 8B：Ubuntu 24.04 (`noble`) QEMU 8.2.2 混合工具链升级、CodeCache Trampoline Stub 共享去重（`JDK-8280152`）、`Zicond`/`Zba`/`Zbb`/`Zbs` 宏汇编强化、SHA-1/SHA-256/SHA-512 C2 Intrinsics、RVV 1.0 自动探测。
   * 五大高价值底层 Bug 深度复盘（`JDK-8339154` 非 4GB 对齐 `HeapBasedCompressedOops` 下 `storeImmN0` 误写 8B `xheapbase`、`Zicond` `czero.eqz`/`czero.nez` 极性反转、`generate_sha1_implCompress` 多块入口覆盖 `c_rarg0`、`K512[60]` 轮常数修正、SHA CLI 联动与 `IntrinsicPredicates` 白名单）。

12. [高版本（JDK 19 ~ JDK 26）核心性能特性深度剖析与向 JDK 8u Backport 的架构边界指南 (12-HIGH-VERSION-BACKPORT-EVALUATION-AND-BOUNDARIES.md)](file:///Users/wujiahua/code/riscv-port-jdk8u/docs/12-HIGH-VERSION-BACKPORT-EVALUATION-AND-BOUNDARIES.md)
   * 核心工程哲学：“对外死守 JDK 1.8 的对象模型与生态兼容性契约，对内偷师 JDK 21~26 的 C2 编译器与 RISC-V 硬件指令集优化”。
   * 为什么 64-bit MarkWord 紧凑对象头（Project Lilliput / JEP 450 & 519）与上游原版 Project Loom（`stackChunkOop`）属于 JDK 8u 的架构禁区（四座底层大山与并发时序推演）。
   * G1 GC（JDK 19 ~ JDK 26，Thomas Schatzl 博客全系列）深度拆解：单标记位图与并发 Scrubbing、移除 Hot Card Cache、RSet 合并、双卡表 5 色无同步写屏障（`JDK-8340827` / JEP 522）、JEP 423 Region Pinning 与末次 Mixed GC 尖峰消除（`JDK-8351405`）。
   * C2 编译器三大重构：JEP 475 G1 Late Barrier Expansion、SuperWord（`MemPointer` + `VTransform` + 成本模型）与 `MergeStores` 相邻标量写合并（`JDK-8318446`）。
   * Stage B（Wave 2.1 ~ 2.4）真实代码落地状态核对与后续 Phase 9/10 Backport 分级矩阵（Tier A / Tier B / Tier C）。

13. [Phase 9 & 9.5 深度架构指南：C2 `MergeStores`、RVV 1.0 SuperWord 向量化、Vector Crypto 与向量化内联算子全景解析 (13-PHASE9-RVV-MERGESTORES-AND-CRYPTO-GUIDE.md)](file:///Users/wujiahua/code/riscv-port-jdk8u/docs/13-PHASE9-RVV-MERGESTORES-AND-CRYPTO-GUIDE.md)
   * RISC-V Vector (`v0..v31`) 寄存器模型、C2 `RegMask` 257 槽位扩展与 `V0` 掩码隔离契约。
   * RVV 1.0 汇编器基础设施与 Vector Crypto (`Zvkned`/`Zvkg`/`Zvkb`/`Zvbb`/`Zvbc`) 指令编码矩阵。
   * JDK 23/25 `MergeStores` 连续存储合并优化（`JDK-8318446`）与大端 `ReverseBytes` (`rev8`) 折叠（`JDK-8347405`）。
   * C2 SuperWord 自动向量化与 [`riscv_v.ad`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv_v.ad) 64-bit (`vecD`) / 128-bit (`vecX`) 70+ 向量规则。
   * RVV Vector Crypto 硬件加速桩（`AES` / `CBC` / `GHASH`）与 Phase 9.5 补齐（RVV + `Zvbc` `CRC32`、`copy_memory_v`、`clear_array_v` 与 UTF-16 `String`/`Array` 5 大向量化内联算子）。
   * 跨代移植五大深水区陷阱（`PhaseRenumberLive` 位图失步、ADLC `KILL` vs `TEMP` 顺序铁律、UTF-16 `char` vs `byte` 长度契约等）与全量回归验证。

14. [Phase 11 生产就绪架构指南：性能快路径、RVC、G1 并行与内存归还、NUMA/生态工具链与全量验证实录 (14-PHASE11-PRODUCTION-READINESS-AND-VERIFICATION.md)](file:///Users/wujiahua/code/riscv-port-jdk8u/docs/14-PHASE11-PRODUCTION-READINESS-AND-VERIFICATION.md)
   * Phase 10.1–10.4B 基线收官桥接（`9d4083b76b..07c71f8712`）与 Phase 11（M1–M6.3，F1–F21）黄金架构边界（`STATIC_CXX=true`、`<= GLIBC_2.27`、零 Lilliput/Loom、零测试源码修改）。
   * 性能快路径与 RVC 代码密度：[`Bits.unaligned()`](file:///Users/wujiahua/code/riscv-port-jdk8u/jdk/src/share/classes/java/nio/Bits.java) / [`ByteArrayAccess.unaligned()`](file:///Users/wujiahua/code/riscv-port-jdk8u/jdk/src/share/classes/sun/security/provider/ByteArrayAccess.java) 联动 `AvoidUnalignedAccesses`、[`zcrc32.c`](file:///Users/wujiahua/code/riscv-port-jdk8u/jdk/src/share/native/java/util/zip/zlib/zcrc32.c) RV64 64-bit 切片、`-XX:+UseRVC`（默认 `false`）与 `Assembler::CompressibleRegion`（35 条 RV64C 编码器）及残留 `Unimplemented()` 清零。
   * P2 硬件算子与向量内联：`Zicboz` / `Zicbop` 探测与预取、`Adler32` / `Base64` RVV 内联算子（含 M6.2 前向重叠与 RVV 1.0 §6.2 `2*VLMAX` 边界加固）、C1 `emit_string_compare` 与 `< 1.0` ULP 超越函数汇编桩（`dsin`/`dcos`/`dlog`/`dexp`/`dpow`）。
   * G1 生产级 GC 与 NUMA：JEP 307 Parallel Full GC (`G1FullCollector`)、JEP 346 周期性 GC 与 `MADV_DONTNEED` 物理内存归还、G1 轻量调优（`JDK-8288966`/`8343189`/`8351405`）、Linux/RISC-V `-XX:+UseNUMA`、`G1NUMA`（JEP 345）与 Phase 10.3 卡表并发竞态根治。
   * 生态工具链与全量验收：`hsdis-riscv64.so` / Linux `USDT` / 构建变体适配与容器边界、M6.1 & M6.2 15 项深水区修复、双构建无包装 `images/` 与 ABI 验收、30 组 `jtreg` 归档（`hs-compiler-*` `533/0/0`、`jdk-jdi` `148/0/0`、`langtools` `3,122/3,122`）、独立 5 层 E2E（`238/238` / `236/236`）、`AsyncGetCallTrace` + `cgroup v2` 与微基准实测结果。

15. [Phase 12 生产级性能调优与全栈可观测性进阶指南：原生 Linux `perf inject --jit`、`async-profiler` RISC-V `vmx` 移植与 C2 动态硬件 PMU + JFR 实时采样 (15-PHASE12-PERF-JITDUMP-ASPROF-VMX-AND-JIT-PMU-GUIDE.md)](file:///Users/wujiahua/code/riscv-port-jdk8u/docs/15-PHASE12-PERF-JITDUMP-ASPROF-VMX-AND-JIT-PMU-GUIDE.md)
   * 原生 Linux `perf` JIT 支持：[`CodeCache::write_perf_map`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/code/codeCache.cpp)（`-XX:+DumpPerfMapAtExit` / `jcmd Compiler.perfmap`）与零外部 Agent 的 [`PerfJitDump`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/code/perfJitDump.cpp)（`-XX:+PerfJitDump` / `jcmd Compiler.perf_jitdump`，含 `EM_RISCV=243`、`PROT_EXEC` `MMAP2` 标记页、RV64GC 机器码与 `O(1)` `PcDesc -> ScopeDesc` Java 源码行号表）。
   * `async-profiler` RISC-V 64 全模式移植（[`/Users/wujiahua/code/async-profiler`](file:///Users/wujiahua/code/async-profiler)）与 HotSpot [`gcc.make`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/make/linux/makefiles/gcc.make) `-fasynchronous-unwind-tables`（28,890+ 条 `.eh_frame` FDE，消除可变参数 JNI + `-fomit-frame-pointer` 栈回溯漂移，`unknown_roots=0`）。
   * C2 方法级动态硬件 PMU 剖析器 [`JitPmuProfiler`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/compiler/jitPmuProfiler.cpp) 与 [`jdk.JitMethodPmuSample`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/jfr/metadata/metadata.xml) JFR 事件：内联 `rdcycle`/`rdinstret` + RV64A `amoadd.d`/`amomaxu.d` 快路径、`perf_event_open` `cap_user_rdpmc` 扩展后端、在线 `jcmd Compiler.pmu_profile` 热挂载重编译与 Pitfalls `#59`–`#64` 深度复盘。
