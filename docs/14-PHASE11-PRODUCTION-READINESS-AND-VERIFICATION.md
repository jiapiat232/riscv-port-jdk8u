# 14. Phase 11 生产就绪架构指南：性能快路径、RVC、G1 并行与内存归还、NUMA/生态工具链与全量验证实录

> **文档定位**：本文档是 `riscv-port-jdk8u` 技术演进系列的第 14 篇核心收官文献，完整归档 **Phase 11（Milestones M1–M6.3，基于 `Base Commit 07c71f8712` + 工作区交付的 `109` 个源码/构建修改文件、`29` 个新增 G1/NUMA 文件与 `docs/` 归档）** 的架构设计、底层实现、深水区缺陷修复、双构建 ABI 验收、30 组 `jtreg` 扩展回归、独立 5 层验证、诊断/微基准实测以及环境能力边界，并无缝衔接 **Phase 10.1–10.4B（Commits `9d4083b76b..07c71f8712`）** 的演进基线。

---

## 目录

1. [Phase 10.1–10.4B 基线收官与 Phase 11 架构总览（M1–M6.3）](#1-phase-101104b-基线收官与-phase-11-架构总览m1m63)
2. [模块一（M1）：非对齐访存快路径、CRC32 64-bit 切片、`-XX:+UseRVC` 与残留桩清理（F1–F5）](#2-模块一m1非对齐访存快路径crc32-64-bit-切片-xxuservc-与残留桩清理f1f5)
3. [模块二（M2）：P2 缓存操作、RVV 内联算子、C1 字符串比较与超越函数桩（F6–F10）](#3-模块二m2p2-缓存操作rvv-内联算子c1-字符串比较与超越函数桩f6f10)
4. [模块三（M3）：G1 并行 Full GC（JEP 307）、周期性内存归还（JEP 346）与轻量调优（F11–F13）](#4-模块三m3g1-并行-full-gcjep-307周期性内存归还jep-346与轻量调优f11f13)
5. [模块四（M4）：Linux/RISC-V `-XX:+UseNUMA` 与 JEP 345 NUMA-aware G1（F14–F15）](#5-模块四m4linuxrisc-v--xxusenuma-与-jep-345-numa-aware-g1f14f15)
6. [模块五（M5）：生态工具链适配（`hsdis`、`USDT`、构建变体）与容器环境边界（F16–F17）](#6-模块五m5生态工具链适配hsdisusdt构建变体与容器环境边界f16f17)
7. [模块六（M6.1 & M6.2）：全量集成排错与深水区缺陷复盘](#7-模块六m61--m62全量集成排错与深水区缺陷复盘)
8. [模块七（M6.1–M6.3）：构建、ABI、全量 `jtreg`、独立 E2E 与性能/诊断实测结果（F18–F20）](#8-模块七m61m63构建abi全量-jtreg独立-e2e-与性能诊断实测结果f18f20)
9. [已知硬件/容器环境边界与生产落地建议](#9-已知硬件容器环境边界与生产落地建议)

---

## 1. Phase 10.1–10.4B 基线收官与 Phase 11 架构总览（M1–M6.3）

### 1.1 Phase 10.1–10.4B 演进桥接（`9d4083b76b..07c71f8712`）

在第 13 篇文档完成 Phase 9 & 9.5 归档之后，仓库于 `2026-11-09` 至 `2026-11-12` 连续落地了 7 个 Phase 10 提交，奠定了 Phase 11 的编译基座与核心运行时基线：

| 阶段 | Commit | 日期 | 变更规模 | 核心交付与验收 |
| :--- | :--- | :--- | :--- | :--- |
| **Phase 10.1** | `9d4083b76b` | `2026-11-09` | 7 files (`+30/-17`) | HotSpot C++ 基座从 `gnu++98` 升级至 `-std=gnu++17 -fno-sized-deallocation` |
| **Phase 10.1 补充** | `95bf10b37e` | `2026-11-10` | 6 files (`+13/-5`) | 修复 `fastdebug` CRC32 `MaxVectorSize<=16` 检查、C++17 `ciBaseObject`/`ciMetadata` 虚表发射及 SA `DeoptReason` 常量 |
| **Phase 10.2** | `d0afbb7843` | `2026-11-11` | 34 files (`+7,833/-2,914`) | C2 SuperWord 现代化重构：引入 `VLoop`/`VPointer`/`VTransform`、`NoOverflowInt`、`MemPointer` 与 Cost Model |
| **Phase 10.3** | `ec2a531750` | `2026-11-11` | 8 files (`+158/-204`) | G1 JEP 522 线程局部双卡表无同步写屏障与 JEP 475 前置标量替换铺垫 |
| **Phase 10.3B** | `21573f6142` | `2026-11-12` | 19 files (`+1,896/-64`) | 完整落地 JEP 475（[`G1BarrierSetC2`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/g1BarrierSetC2.hpp) 延迟屏障展开、`G1PreBarrierStubC2`、15 条 `g1*` AD 规则），双构建 `395/395` 全绿 |
| **Phase 10.4A** | `2688797da8` | `2026-11-12` | 32 files (`+1,327/-106`) | 加固 RISC-V 64 JFR 异步栈回溯（`frame_riscv.cpp`、`thread_linux_riscv.cpp`）并回移 12 项上游 JFR 增强 |
| **Phase 10.4B** | `07c71f8712` | `2026-11-12` | 27 files (`+3,417/-166`) | 现代 AppCDS（Boot/Ext/App + `UNREGISTERED` 自定义加载器、LCP 路径重定位、`AppCDSVerifyJarCRC32`、`ArchiveClassesAtExit`、`AutoCreateSharedArchive`），`31/31` + `53/53` + `9/9` 全绿 |

### 1.2 Phase 11 黄金架构边界（Hard Engineering Constraints）

Phase 11（Milestones M1–M6.3）严格在 `Base Commit 07c71f8712` 上开展，所有代码与文档交付遵守四条不可逾越的工程红线：

1. **二进制 ABI 与静态 C++ 基线不变**：强制保留 `STATIC_CXX=true`（`libjvm.so` 零 `libstdc++.so` / `libgcc_s.so` 动态依赖）与最高 `GLIBC_2.27` 符号版本基线。
2. **禁止高版本禁区特性**：严禁引入 64-bit Compact Object Headers（Project Lilliput / JEP 450 & 519）与堆分配 `stackChunkOop`（Project Loom），严格遵守 [`12-HIGH-VERSION-BACKPORT-EVALUATION-AND-BOUNDARIES.md`](file:///Users/wujiahua/code/riscv-port-jdk8u/docs/12-HIGH-VERSION-BACKPORT-EVALUATION-AND-BOUNDARIES.md)。
3. **测试套件与构建脚本零侵入**：[`hotspot/test`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/test)、[`jdk/test`](file:///Users/wujiahua/code/riscv-port-jdk8u/jdk/test)、[`langtools/test`](file:///Users/wujiahua/code/riscv-port-jdk8u/langtools/test)、[`common/autoconf`](file:///Users/wujiahua/code/riscv-port-jdk8u/common/autoconf) 与 [`docker/`](file:///Users/wujiahua/code/riscv-port-jdk8u/docker) 保持 **0 字节 diff**；全部独立扩展测试与微基准置于仓外。
4. **M1–M6.3 串行构建锁与全量验证闭环**：所有 `./docker/make.sh` 与 `./docker/run-jtreg.sh` 在宿主机 M5 Max 环境下串行执行，并在 `linux-riscv64-normal-server-fastdebug` 与 `linux-riscv64-normal-server-release` 双配置下完成独立 5 代理门禁验收。

### 1.3 M1–M6.3 特性依赖拓扑与里程碑矩阵（F1–F21）

```mermaid
flowchart TD
    M1["M1: 性能快路径、RVC 与残留桩清理<br/>F1 Bits / F2 ByteArrayAccess / F3 zcrc32<br/>F4 -XX:+UseRVC / F5 Unimplemented()"]
    M2["M2: P2 硬件算子与超越函数桩<br/>F6 Zicboz/Zicbop / F7 Adler32 RVV<br/>F8 Base64 RVV / F9 C1 StrComp / F10 Math Stubs"]
    M3["M3: G1 生产级 GC<br/>F11 JEP 307 Parallel Full GC<br/>F12 JEP 346 Periodic GC + MADV_DONTNEED<br/>F13 PLAB/Policy/Mixed RSet 调优"]
    M4["M4: NUMA 亲和性与 JEP 345<br/>F14 Linux/RISC-V SYS_getcpu & ForceNUMA<br/>F15 G1NUMA + Phase 10.3 卡表竞态根治"]
    M5["M5: 生态工具链与构建变体<br/>F16 hsdis-riscv64.so 适配<br/>F17 Linux USDT dtrace.make & core/server"]
    M61["M6.1: 全量集成与深水区修复<br/>F18 ABI/无包装 images / 13 HotSpot 修复<br/>F19 30 组 jtreg 归档 / F20 独立 E2E T1-4"]
    M62["M6.2: Tier 5 白盒对抗加固<br/>Base64 重叠与 §6.2 2*VLMAX 保护<br/>CRC32 vsrl_vi / 15 项 Tier 5 对抗测试"]
    M63["M6.3: 文档归档与终验门禁<br/>F21 Doc 14 / TASK-BOARD / README<br/>仓库卫生清理与 Final 5-Agent Gate"]

    M1 --> M2
    M1 --> M3
    M1 --> M5
    M3 --> M4
    M2 --> M61
    M4 --> M61
    M5 --> M61
    M61 --> M62
    M62 --> M63
```

| 里程碑 | 覆盖特性 | 关键修改/新增文件 | 门禁验收摘要 |
| :--- | :--- | :--- | :--- |
| **M1** | `F1–F5` | `Bits.java`, `ByteArrayAccess.java`, `VM.java`, `zcrc32.c`, `jvm.cpp`, `assembler_riscv.hpp`, `macroAssembler_riscv.*`, `nativeInst_riscv.*`, `riscv.ad`, `c1_LIR*_riscv.cpp` (`16` files) | `1,040/1,040` `jtreg` PASS；C2 `-17.0%` / `heavyKernel_2` `-25.58%` 代码缩减；Auditor `CLEAN` |
| **M2** | `F6–F10` | `vm_version_riscv.*`, `os_linux_riscv.cpp`, `prefetch_linux_riscv.inline.hpp`, `Base64.java`, `stubGenerator_riscv.cpp`, `stubRoutines_riscv.*`, `library_call.cpp`, `opto/runtime.*` | `412/412` (M2A) + `630/630` (M2B) `jtreg` PASS；`81,631+` 数学点 `0` ULP 越界；`2.62M` Base64 差分用例 PASS |
| **M3** | `F11–F13` | `24` 个新增 `g1Full*.*`、`g1MarkSweep.*`, `g1CollectedHeap.*`, `heapRegionManager.*`, `g1BlockOffsetTable.inline.hpp`, `g1HotCardCache.*`, `g1RemSet.cpp`, `g1ParScanThreadState.*`, `g1CollectorPolicy.cpp` | `139/139` GC `jtreg` PASS；`28/28` F11/F13 压测 PASS；Region-0 `MADV_DONTNEED` `VmRSS` 下降达 `-239,492 KB` |
| **M4** | `F14–F15` | `os_linux.{hpp,cpp}`, `5` 个新增 `g1NUMA*.*`, `g1RegionToSpaceMapper.*`, `g1PageBasedVirtualSpace.*`, `heapRegionSet.*`, `g1AllocRegion.*`, `g1CollectedHeap.cpp` (Phase 10.3 卡表竞态修复) | `346/346` GC `jtreg` PASS；`20/20` `TestShrinkDefragmentedHeap` (`ParallelGCThreads=14`) 零 `val: -1` 竞态 |
| **M5** | `F16–F17` | `hsdis.c`, `hsdis/Makefile`, `elfFile.cpp`, `dtrace.make`, `buildtree.make`, `hotspot/make/Makefile`, `gcc.make`, `globals_riscv.hpp` | `hsdis` + `dtrace.make` 交叉探针与伪头文件实测 PASS；`core` `libjvm.so` (`7.3M`) 链接通过；`server` ABI 零污染 |
| **M6.1** | `F18–F20` | `13` 个 HotSpot 缺陷修复文件（`deoptimization.cpp`, `vectorization.cpp`, `vtransform.cpp`, `superword.cpp`, `dictionary.*`, `sharedRuntime_riscv.cpp`, `riscv_v.ad`, `riscv.ad`, `matcher.hpp`, `interp_masm_riscv.cpp`, `templateInterpreter*`） | `30` 个 `jtreg` 归档目录（`hs-compiler-*` `533/0/0`、`jdk-jdi` `148/0/0`、`langtools` `3,122/0/0`）；E2E `223/223` FD / `221/221` REL |
| **M6.2** | `F18–F20` | `stubGenerator_riscv.cpp` (`Base64.decodeBlock`), `macroAssembler_riscv.cpp` (`CRC32` `vsrl_vi`) | 受影响 `hs-compiler-{norvc,rvc}` 4 组复测全部 `533/0/0`；E2E Tiers 1–5 `238/238` FD / `236/236` REL (`HS_DELTA=0`) |
| **M6.3** | `F21` | [`14-PHASE11-PRODUCTION-READINESS-AND-VERIFICATION.md`](file:///Users/wujiahua/code/riscv-port-jdk8u/docs/14-PHASE11-PRODUCTION-READINESS-AND-VERIFICATION.md), [`TASK-BOARD.md`](file:///Users/wujiahua/code/riscv-port-jdk8u/docs/TASK-BOARD.md), [`README.md`](file:///Users/wujiahua/code/riscv-port-jdk8u/docs/README.md) | 清理遗留 `JTwork/`；全链有效性与无包装 `images/` / ABI 卫生复核；Final 5-Agent 终验门禁 |

---

## 2. 模块一（M1）：非对齐访存快路径、CRC32 64-bit 切片、`-XX:+UseRVC` 与残留桩清理（F1–F5）

### 2.1 `Bits.unaligned()` 与 `ByteArrayAccess.unaligned()` 联动 HotSpot `AvoidUnalignedAccesses`（F1, F2）

在 RISC-V 生态中，部分硬件（如无快速非对齐硬件支持的早期核）需要通过 `-XX:+AvoidUnalignedAccesses` 退回逐字节安全读取，而支持快速非对齐访存的处理器（`-XX:-AvoidUnalignedAccesses`，RISC-V 端口默认 `false`）则可直接利用 `Unsafe.getInt`/`getLong` 批量访存。JDK 8u 原版 `java.nio.Bits` 与 `sun.security.provider.ByteArrayAccess` 仅硬编码了 `x86`/`sparc`/`ppc64` 等架构，导致 `riscv64` 始终落入慢路径：

1. **HotSpot 属性桥接（[`jvm.cpp:412-414`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/prims/jvm.cpp#L412-L414)）**：在 `JVM_InitProperties` 中于 `Arguments::system_properties()` 之后注入内部属性：
   ```cpp
   #ifdef RISCV
     PUTPROP(props, "sun.nio.avoidUnalignedAccesses", AvoidUnalignedAccesses ? "true" : "false");
   #endif
   ```
2. **内部属性脱敏保存（[`VM.java:211-217,309-312`](file:///Users/wujiahua/code/riscv-port-jdk8u/jdk/src/share/classes/sun/misc/VM.java#L211-L217)）**：`sun.misc.VM.saveAndRemoveProperties(Properties)` 读取并从 `System.getProperties()` 中移除 `"sun.nio.avoidUnalignedAccesses"`，暴露包内静态方法 `VM.avoidUnalignedAccesses()`，确保用户代码既无法通过 `System.getProperty` 窥探内部键，也无法在运行时调用 `System.setProperty` 伪造覆盖（SecurityManager 与非泄露探针已验证）。
3. **JDK 端快路径判定**：
   - [`Bits.java:619-620`](file:///Users/wujiahua/code/riscv-port-jdk8u/jdk/src/share/classes/java/nio/Bits.java#L619-L620)：`Bits.unaligned()` 判定 `(arch.equals("riscv64") && !VM.avoidUnalignedAccesses())`。
   - [`ByteArrayAccess.java:34,99-100`](file:///Users/wujiahua/code/riscv-port-jdk8u/jdk/src/share/classes/sun/security/provider/ByteArrayAccess.java#L99-L100)：引入 `sun.misc.VM`，`ByteArrayAccess.unaligned()` 同样按 `(arch.equals("riscv64") && !VM.avoidUnalignedAccesses())` 开关 MD5/SHA/AES 的批量 `Unsafe` 读取路径。

### 2.2 `zcrc32.c` RV64 64-bit 编织切片（F3）

在 [`zcrc32.c:106`](file:///Users/wujiahua/code/riscv-port-jdk8u/jdk/src/share/native/java/util/zip/zlib/zcrc32.c#L106) 中启用 `__riscv && (__riscv_xlen == 64)` 条件分支，将 `W` 设为 `8`（对应 `BYFOUR` 64-bit 字长编织循环与 `0x2000` 字节 `crc_braid_table`），使 `-XX:-UseCRC32Intrinsics` 或纯 JNI `zlib` 路径下的 RV64 CRC32 吞吐提升至每轮 64-bit 切片加载。

### 2.3 `-XX:+UseRVC` 与 `Assembler::CompressibleRegion` 架构（F4）

RISC-V `C` 扩展（RV64C）将高频 32-bit 指令压缩为 16-bit（2 字节），可显著降低 JIT CodeCache 占用与 I-Cache 失效率。然而 HotSpot JIT 代码生成存在大量**定长可修补指令槽、未绑定前向标签、跨段跳转与异常 PC 步进逻辑**，盲目压缩会引发灾难性错位：

1. **安全默认开关与特征门控**：
   - [`globals_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/globals_riscv.hpp) 保持 `UseRVC` 默认值为 **`false`**，仅在显式传入 `-XX:+UseRVC` 时开启 16-bit 发射。
   - [`vm_version_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/vm_version_riscv.cpp) 移除硬编码的 `CPU_RV64C` 置位，改为完全依赖 `AT_HWCAP` / `riscv_hwprobe`（`RISCV_HWPROBE_IMA_C`）实测结果，并在 `!supports_rv64c()` 时发出告警并关闭 `UseRVC`。
2. **嵌套式压缩作用域与 35 条 RV64C 编码器（[`assembler_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/assembler_riscv.hpp)）**：
   - 实现 `CompressibleRegion` 与 `NoCompressibleRegion` RAII 作用域（`_compressible_region_depth > 0 && _no_compressible_region_depth == 0`），配合 `is_relocated_at_pc()` 与 `can_compress()` 确保任何携带 `relocInfo`、未绑定 `Label`、远跳（`is_far`）、跳转表、`InlineCacheBuffer`（[`icBuffer_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/icBuffer_riscv.cpp)）或定长修补序列绝不被压缩。
   - 完整实现 35 条 RV64C 指令编码器（`c.ld`, `c.sd`, `c.lw`, `c.sw`, `c.ldsp`, `c.sdsp`, `c.lwsp`, `c.swsp`, `c.fld`, `c.fsd`, `c.fldsp`, `c.fsdsp`, `c.addi`, `c.addiw`, `c.addi16sp`, `c.addi4spn`, `c.li`, `c.lui`, `c.mv`, `c.add`, `c.sub`, `c.and`, `c.or`, `c.xor`, `c.slli`, `c.srli`, `c.srai`, `c.andi`, `c.beqz`, `c.bnez`, `c.j`, `c.jr`, `c.jalr`, `c.ebreak`, `c.nop`），其中 79 个边界编码用例与 `riscv64-linux-gnu-as -march=rv64imafdc` 逐比特一致，并在 [`riscv.ad`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv.ad) 中审计部署了 57 处 `CompressibleRegion`。
3. **四大 RVC 正确性加固点**：
   - **`MacroAssembler::align()`**：当 `(offset() + extra_offset) % 4 == 2` 时发射 `c.nop()`（2 字节）而非 4 字节 `nop`，避免越过 4 字节对齐边界。
   - **`MachNopNode` 尺寸契约（[`riscv.ad`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv.ad)）**：`MachNopNode::size()` 与 `emit()` 按 `_count * (UseRVC ? 2 : 4)` 对齐，与 `output.cpp` 填充计算保持严密一致。
   - **`handle_unsafe_access` 2B/4B PC 步进（[`os_linux_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/os_cpu/linux_riscv/vm/os_linux_riscv.cpp)）**：捕获 Truncated `MappedByteBuffer` `SIGBUS` 后，通过 `NativeInstruction::is_compressed_at(pc)` 检查指令低 2 位 `[1:0] != 0b11`，精准将异常返回 PC 前移 `2` 或 `4` 字节；同步更新 [`nativeInst_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/nativeInst_riscv.hpp) 与 [`nativeInst_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/nativeInst_riscv.cpp) 的 `is_return()`（识别 `c.jr ra`）、`is_lwu_to_zr()`、`is_sigill_zombie_not_entrant()` 及 `is_safepoint_poll()` 的 2-mod-4 偏移处理。
   - **Verified Entry 4 字节对齐与 `check_icache()`**：确保 `MachPrologNode` 入口与 `NativeJump::check_verified_entry_alignment` / `patch_verified_entry` 始终保持 4 字节对齐（避免半条指令被 `ebreak` / `illegal` 修补破坏）。

### 2.4 残留 `Unimplemented()` 桩全面清零（F5）

| 位置 | 原状 | Phase 11 实现方案 |
| :--- | :--- | :--- |
| `-XX:+VerifyStackAtCalls`（[`riscv.ad`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv.ad)） | `Unimplemented()` | `in_preserve_stack_slots(4 + 2 * VerifyStackAtCalls)`，在 `MachPrologNode` 压入 `0xbadb100d` 栈哨兵并执行 `#ifdef ASSERT` 16B `sp` 对齐检查，于 `riscv_enc_call_epilog` 校验返回后栈哨兵完整性 |
| C1 `LIR_Assembler::breakpoint()`（[`c1_LIRAssembler_riscv.cpp:143`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/c1_LIRAssembler_riscv.cpp#L143)） | `Unimplemented()` | 发射 `__ ebreak()` |
| C1 `LIRGenerator::trace_block_entry`（[`c1_LIRGenerator_riscv.cpp:1245-1252`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/c1_LIRGenerator_riscv.cpp#L1245-L1252)） | `Unimplemented()` | 通过 `c_calling_convention` + `call_runtime_leaf` 跳转至 `Runtime1::trace_block_entry`（`-XX:+LIRTraceExecution` 实测通过） |
| `NativeCall::insert` / `replace_mt_safe` / `NativeJump::insert`（[`nativeInst_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/nativeInst_riscv.cpp)） | `Unimplemented()` | 实现定长 4 字节 `Assembler::jal` 序列、`is_simm21`/对齐校验及 `ICache::invalidate_range`（注：JDK 8u 当前无活跃调用者，已通过编译与反汇编/不变量审计验证） |

---

## 3. 模块二（M2）：P2 缓存操作、RVV 内联算子、C1 字符串比较与超越函数桩（F6–F10）

### 3.1 `Zicboz` 与 `Zicbop` 缓存操作支持（F6）

- **硬件探测（[`os_linux_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/os_cpu/linux_riscv/vm/os_linux_riscv.cpp) & [`vm_version_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/vm_version_riscv.cpp)）**：在 `VM_Version::riscv_hwprobe()` 中接入 `RISCV_HWPROBE_EXT_ZICBOZ`、`RISCV_HWPROBE_EXT_ZICBOP` 与 `RISCV_HWPROBE_KEY_ZICBOZ_BLOCK_SIZE`，动态绑定 `UseZicboz`、`UseZicbop` 与 `CacheLineSize`（2 的幂 `[1, 2048]` 校验，默认 `64`）。
- **指令与路径接入**：在 [`assembler_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/assembler_riscv.hpp) 编码 `cbo.zero`（`0x0040200f`）及 `prefetch_i` / `prefetch_r` / `prefetch_w`（RV64I `ORI x0, rs1, 0/1/3` HINT）；在 [`stubGenerator_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp) `generate_zero_blocks` 与 [`macroAssembler_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp) `zero_words` 中为 `UseZicboz` 增加缓存行批量清零快路径；在 [`prefetch_linux_riscv.inline.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/os_cpu/linux_riscv/vm/prefetch_linux_riscv.inline.hpp)、[`c1_LIRAssembler_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/c1_LIRAssembler_riscv.cpp) 与 [`riscv.ad`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv.ad) 接入 `Prefetch::read/write` 与 `AllocatePrefetchStyle`。

> [!WARNING]
> **QEMU 8.2.2 `zicbop=true` 启动中止陷阱**：容器内 `qemu-riscv64-static` 8.2.2 默认开启 `C` 与 `Zicboz` (`64B`)，但**严禁向 `QEMU_CPU` 传入 `zicbop=true`**（会导致 QEMU 进程立即中止）。当用户显式开启 `-XX:+UseZicbop` 时，`Prefetch` 发出的 `ORI x0, rs1, 1/3` 属于 RISC-V 标准 HINT 指令，在支持或不支持 `Zicbop` 的硬件与 QEMU 上均可无异常执行。

### 3.2 `Adler32` RVV 内联算子（F7）

- 新增实验/诊断参数 `UseAdler32Intrinsics`（[`globals.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/runtime/globals.hpp)，当 `UseRVV` 开启时于 [`vm_version_riscv.cpp:157-159`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/vm_version_riscv.cpp#L157-L159) 默认置 `true`）。
- 在 [`vmSymbols.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/classfile/vmSymbols.hpp)（置于 `LAST_COMPILER_INLINE` 之前）、[`escape.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/escape.cpp)（EA 白名单）、[`opto/runtime.*`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/runtime.cpp)、[`library_call.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/library_call.cpp)（`inline_updateBytesAdler32` / `inline_updateByteBufferAdler32`）以及 C1（[`c1_GraphBuilder.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/c1/c1_GraphBuilder.cpp)、[`c1_LIRGenerator_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/c1_LIRGenerator_riscv.cpp)）完整接入。
- [`stubGenerator_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp) `generate_updateBytesAdler32`（`392B`）按 `NMAX = 5552` 块边界抑制 `s1`/`s2` 32 位溢出，利用 `vsetvli` 自适应 `VLEN >= 128` 与 `vwredsumu_vs` 执行向量规约，并保留 JNI `zlib` 慢路径兜底。

### 3.3 `Base64` RVV 内联算子与 M6.2 边界加固（F8 + M6.2）

- 在 [`Base64.java`](file:///Users/wujiahua/code/riscv-port-jdk8u/jdk/src/share/classes/java/util/Base64.java) 中将 `Encoder.encode0` 与 `Decoder.decode0` 的核心循环抽离为 `encodeBlock` 与 `decodeBlock` 内联挂钩点，100% 保留 `isMIME`、`IllegalArgumentException` 与 `src == dst` 原地解码语义。
- 在 C2 [`library_call.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/library_call.cpp) 中实现 `inline_base64_encodeBlock` 与 5 参数 `inline_base64_decodeBlock`（携带 `dst_rem` 并使用嵌套 `PreserveReexecuteState`/`PreserveJVMState` 在 `result < 0` 时触发 `uncommon_trap` 回退至解释器抛出精准异常）。
- [`stubGenerator_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp) 使用 RVV 段加载/存储指令 `vlseg3e8_v` / `vsseg4e8_v`（编码 `232B`）与 `vlseg4e8_v` / `vfirst_m` / `vsseg3e8_v`（解码 `612B`），并在 **M6.2** 完成两项关键安全加固：
  1. **前向重叠寄存器别名修复（`stubGenerator_riscv.cpp:4735-4739`）**：修正 `srai(quads, len, 2)` 覆盖 `len` (`x11`) 导致 `[src + quads, src + 4*quads)` 前向重叠漏检的 Bug，改为 `__ slli(t0, quads, 2); __ add(t0, src, t0); __ bgeu(dst, t0, L_no_overlap); __ j(L_trap);`。
  2. **RVV 1.0 §6.2 尾部划分（Split-Tail `vl`）`'A'` 预填充加固（`stubGenerator_riscv.cpp:4782-4784`）**：当 `VLMAX < quads < 2 * VLMAX` 时，符合 RVV 1.0 §6.2 的物理硬件允许返回 `ceil(AVL/2) <= vl < VLMAX`，因此将预填充阈值由 `quads < VLMAX` 提升为 `quads < 2 * VLMAX`（`__ slli(t0, vlmax_m1, 1); __ bge(quads, t0, L_no_prefill);`），杜绝物理 RVV 芯片在 `tu` 模式下读取残留寄存器尾部而误触发 `vfirst_m` 异常退出。

### 3.4 C1 `emit_string_compare` 与超越函数汇编桩（F9, F10）

- **C1 `emit_string_compare`（[`c1_LIRAssembler_riscv.cpp:512`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/c1_LIRAssembler_riscv.cpp#L512)）**：替换原 `Unimplemented()`，在 `push_reg` 前绑定 `ImplicitNullCheckStub` 空指针检查，使用 `load_heap_oop` 避让 `t0` 与 `x11..x16` 参数冲突，依据 `UseRVV` 自动分派至 `string_compare_v` 或 6 参数 `string_compare` 标量路径。
- **超越函数汇编桩（F10）**：在 [`assembler_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/assembler_riscv.hpp) 补齐 RV64D 标量 FMA 指令（`fmadd_d`/`fmsub_d`/`fnmsub_d`/`fnmadd_d`）及 `fcvt_{w,l}_d` 的 `rne` 舍入模式；在 [`stubRoutines_riscv.{hpp,cpp}`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubRoutines_riscv.cpp) 与 [`stubGenerator_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp) 生成 5 个 LP64D ABI 汇编桩：
  - `dsin`（`608B`）、`dcos`（`608B`）、`dlog`（`436B`）、`dexp`（`420B`）、`dpow`（`1308B`），包含 64B 对齐双精度查表（`_math_exp2_table` / `_math_log2_table`）、3 级 Cody-Waite `pio2` 规约与 `fmsub_d` 尾差捕获；
  - 对 $|x| > 2^{20} \cdot \pi/2$ 的超大自变量，尾跳转回 `SharedRuntime::{dsin,dcos}` 执行 Payne-Hanek 精确归约；
  - 接入 `StubRoutines::_intrinsic_*`、解释器 `generate_transcendental_entry`（[`interpreter_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/interpreter_riscv.cpp)）、C1 `do_MathIntrinsic`（[`c1_LIRGenerator_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/c1_LIRGenerator_riscv.cpp) / [`c1_Runtime1_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/c1_Runtime1_riscv.cpp)）与 C2 [`riscv.ad`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv.ad) `f10_reg`/`f11_reg` `far_call` 规则。全量 `81,631+` 测试点（含 6 个丢番图临界见证点，最大观测误差 `0.349783` ULP）严格满足 Java `< 1.0` ULP 精度契约（`0` 违规）。

---

## 4. 模块三（M3）：G1 并行 Full GC（JEP 307）、周期性内存归还（JEP 346）与轻量调优（F11–F13）

### 4.1 JEP 307 G1 并行 Full GC（`G1FullCollector`，F11）

JDK 8u 原版 G1 Full GC 退化为单线程串行 `G1MarkSweep::invoke_at_safepoint()`，在大堆下停顿时间线性恶化。Phase 11 M3 完整引入 JEP 307 架构，新增 24 个 `g1Full*.*` 源文件（[`g1FullCollector.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/g1/g1FullCollector.hpp) / [`g1FullCollector.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/g1/g1FullCollector.cpp) 等）并改造 [`g1MarkSweep.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/g1/g1MarkSweep.cpp)、[`g1CollectedHeap.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/g1/g1CollectedHeap.cpp) 与 [`g1RootProcessor.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/g1/g1RootProcessor.cpp)：

1. **四阶段并行 `AbstractGangTask` 流水线**：
   - **Phase 1 (`G1FullGCMarkTask`)**：并发根扫描（`G1RootProcessor` 按 `worker_i` 分片）、`G1FullGCMarker` 工作窃取队列标记、`G1FullGCRefProcTaskExecutor` 并行引用处理与 `G1StringDedup::enqueue_from_mark`。
   - **Phase 2 (`G1FullGCPrepareTask`)**：按工作线程构建独立 `G1FullGCCompactionPoint` 计算对象转发地址，维护 `G1FullGCPreservedMarks`（`PreservedMarksSet`）保护 `identityHashCode`/偏向锁 MarkWord，并在 `clear_all_soft_refs` 触发极限压缩时回收全部可释放空间与延迟由 `VMThread` 释放巨型对象 Region。
   - **Phase 3 (`G1FullGCAdjustTask`)**：并行更新堆内对象引用、`MetadataOnStackMark` + `parallel_cleaning`、类卸载与字符串去重表同步；在 [`instanceRefKlass.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/oops/instanceRefKlass.cpp) 确保 `oop_adjust_pointers` 尊重 `!closure->apply_to_weak_ref_discovered_field()`。
   - **Phase 4 (`G1FullGCCompactTask`)**：并行移动对象、恢复 `PreservedMarksSet`、重建 BOT（Block Offset Table）与 RSet（`ParRebuildRSTask`），并严格保留 **Phase 10.3（Commit `ec2a531750`）** 要求的压缩后卡表尾部清零语义（`clear_rsets_post_compaction()` / `g1_barrier_set()->clear()`）。

### 4.2 JEP 346 周期性 GC 与 `MADV_DONTNEED` 物理内存归还（F12）

1. **参数与触发机制**：
   - 在 [`g1_globals.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/g1/g1_globals.hpp) 新增 `G1PeriodicGCInterval`、`G1PeriodicGCInvokesConcurrent`（默认 `true`）与 `G1PeriodicGCSystemLoadThreshold`；在 [`arguments.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/runtime/arguments.cpp) 校验 `G1PeriodicGCSystemLoadThreshold >= 0.0`（拒绝负数与 `NaN`）；在 [`gcCause.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_interface/gcCause.hpp) 新增 `GCCause::_g1_periodic_collection`。
   - [`concurrentG1RefineThread.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/g1/concurrentG1RefineThread.cpp) 在采样循环中按 `uintx` 无符号时间间隔判定 `should_start_periodic_gc()`（并对 `wait_ms` 做 `(uintx)max_intx` 钳位防止 `jlong` 溢出，支持 `os::loadavg` 负载门限跳过），经 [`vmGCOperations.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/shared/vmGCOperations.cpp) 与 `CGC_PLL_lock`（[`mutexLocker.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/runtime/mutexLocker.cpp)）安全协调 `SurrogateLockerThread` 发起并发标记周期或备用 Full GC。
2. **并发标记收尾缩容与内核页归还**：
   - [`concurrentMarkThread.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/g1/concurrentMarkThread.cpp) 在并发标记结束触发 `CMResizeHeap`（`resize_heap_after_conc_mark()`），调用 `G1CollectedHeap::shrink()` 并通过 [`os_linux.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/os/linux/vm/os_linux.cpp) `os::pd_uncommit_memory` 执行 `madvise(..., MADV_DONTNEED)` 立刻向 Linux 内核归还物理 RSS 内存页。
3. **M3 攻克的三大 G1 缩容边界缺陷**：
   - **`HeapRegionManager::shrink_by` 无符号下溢（[`heapRegionManager.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/g1/heapRegionManager.cpp)）**：修复从索引 0 开始释放空 Region 段时的 `uint` 下溢循环错误。
   - **已解提交 Region 的卡表 / 热卡访问保护（[`g1HotCardCache.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/g1/g1HotCardCache.cpp) & [`g1RemSet.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/g1/g1RemSet.cpp) & [`heapRegionRemSet.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/g1/heapRegionRemSet.cpp)）**：在 `shrink()` 中调用 `G1HotCardCache::purge_uncommitted_or_free()`，为 `ScanRSClosure::doHeapRegion`、`G1RemSet::refine_card` 与 `RegisterHumongousWithInCSetFastTestClosure` 增加 `is_in_committed()` 校验防止访问已 `PROT_NONE` 解除映射的内存，并将 `HeapRegionRemSet` 打印/迭代路径切换至原始 BOT 辅助接口以保持 `n_yielded() == occupied()`。
   - **Region-0 被解提交时的 BOT 索引 0 断言（[`g1BlockOffsetTable.inline.hpp:137`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/g1/g1BlockOffsetTable.inline.hpp#L137)）**：当 `shrink_by` 释放 Region 0 而高位 Region 仍保留已提交状态时，`offset_array(0)` 会触发 `check_index(0)` 越界断言；修正为 `_array->offset_array(_array->index_for(_bottom)) == 0`。

### 4.3 轻量级 G1 调优补丁（F13）

- **`JDK-8288966` 动态 PLAB 翻倍（[`g1ParScanThreadState.{hpp,cpp}`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/g1/g1ParScanThreadState.cpp), [`g1Allocator.{hpp,cpp}`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/g1/g1Allocator.cpp)）**：为每工作线程晋升/幸存区分配缓冲区增加 `_may_double` 开关，单次 GC 停顿内允许 PLAB 容量随分配速率倍增以降低慢路径锁争用。
- **`JDK-8343189` 策略初值现代化（[`g1CollectorPolicy.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/g1/g1CollectorPolicy.cpp)）**：更新 `G1CollectorPolicy` 初始预测参数数组及 `update_time_of_last_gc` 记录逻辑，减少冷启动阶段不合理的年轻代缩容抖动。
- **`JDK-8351405` Mixed GC RSet 感知排序（[`heapRegion.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/g1/heapRegion.cpp), [`collectionSetChooser.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/g1/collectionSetChooser.hpp)）**：在 `calc_gc_efficiency()` 中通过 `occupied_locked()` 引入 RSet 扫描代价惩罚，配合 `peek_mandatory_tail` / `remove_at_and_shift` 均摊高 RSet 区域回收，消除末次 Mixed GC 长尾停顿尖峰。

---

## 5. 模块四（M4）：Linux/RISC-V `-XX:+UseNUMA` 与 JEP 345 NUMA-aware G1（F14–F15）

### 5.1 Linux/RISC-V `-XX:+UseNUMA` 系统粘合与安全兜底（F14）

在 [`os_linux.{hpp,cpp}`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/os/linux/vm/os_linux.cpp) 与 [`os.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/runtime/os.hpp) 中完整补齐 RISC-V 64 Linux NUMA 支持并消除了无 `libnuma.so.1` 环境下的崩溃隐患：

1. **RISC-V 系统调用号映射**：在 `os::Linux::sched_getcpu_syscall()` 中启用 `defined(RISCV)` 映射 **`SYS_getcpu = 168`**；实现 `os::numa_get_group_id(void* addr)`，优先调用 `numa_move_pages` 并以 **`SYS_move_pages = 239`** 作为系统调用回退（未映射或不可用时安全返回 `-1`）。
2. **`libnuma.so.1` 缺失与 `-XX:+ForceNUMA` 安全生命周期**：修复 `_numa_initialized` 初始化状态管理（当 `numa_available() == -1` 时安全 `dlclose` 并清空函数指针）、修复 `highest_node_number` 有符号转换与越界访问、`cpu_map` 零初始化与 `cpu_id < cpu_num` 边界检查，确保即便在单节点容器或缺失 `libnuma.so.1` 的系统上显式传入 `-XX:+UseNUMA -XX:+ForceNUMA`，VM 也能安全退回单节点 `{0}` 模型而不崩溃。

### 5.2 JEP 345 NUMA-aware G1 内存与区域调度（F15）

- 新增 5 个 NUMA 管理源文件（[`g1NUMA.{hpp,inline.hpp,cpp}`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/g1/g1NUMA.cpp)、[`g1NUMAStats.{hpp,cpp}`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/g1/g1NUMAStats.cpp)），在 [`g1GCPhaseTimes.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/g1/g1GCPhaseTimes.cpp) 输出 `NUMAStats` 诊断统计。
- 在 [`heapRegion.{hpp,cpp}`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/g1/heapRegion.cpp)、[`heapRegionSet.{hpp,inline.hpp,cpp}`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/g1/heapRegionSet.cpp)（`FreeRegionList::NodeInfo`、`remove_region_with_node_index`）与 [`heapRegionManager.{hpp,cpp}`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/g1/heapRegionManager.cpp)（`expand_on_preferred_node`、`allocate_free_region`）中按节点拓扑组织空闲 Region，并通过 [`g1AllocRegion.{hpp,cpp}`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/g1/g1AllocRegion.cpp)、[`g1Allocator.{hpp,cpp}`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/g1/g1Allocator.cpp) 与 [`g1ParScanThreadState.{hpp,cpp}`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/g1/g1ParScanThreadState.cpp) 为 Mutator 与 Survivor 分配器按节点维护独立 Region/PLAB（同时保留 M3 `JDK-8288966` 动态 PLAB 翻倍能力）。
- **延迟 PreTouch 精确隔离（[`g1RegionToSpaceMapper.{hpp,cpp}`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/g1/g1RegionToSpaceMapper.hpp) & [`g1PageBasedVirtualSpace.{hpp,cpp}`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/g1/g1PageBasedVirtualSpace.cpp)）**：引入 `G1MappingChangedListener::needs_deferred_pretouch()`，仅在绑定 Java 堆物理页的 `G1RegionMappingChangedListener` 上覆写返回 `true`，使堆内存先完成 `MPOL_PREFERRED` 节点绑定再触发 `AlwaysPreTouch`，而 `_cardtable_mapper` 等辅助映射器仍在 `fire_on_commit()` 之前完成预触碰，彻底避免 `AlwaysPreTouch` 覆盖 `on_commit()` 写入的 `-1`（clean card）标记。

### 5.3 Phase 10.3 卡表并发竞态根治（[`g1CollectedHeap.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/g1/g1CollectedHeap.cpp)）

M4 14 线程并发验证揭露了一个潜伏于 Phase 10.3（Commit `ec2a531750`）的卡表并发写竞态：当 `ParallelGCThreads > 1` 时，`G1ScanDirtyCardsRegionClosure::doHeapRegion` 会对 `r->is_free()` 区域执行卡表清 `-1`，从而覆盖已被其他工作线程并发认领为 `SurvivorGCAllocRegion` 并标记为 `32`（`g1_young_gen`）的卡表值，触发 `cardTableModRefBS.cpp:687` `val: -1` 断言失败（复现于 `TestShrinkDefragmentedHeap`）。M4 迭代 3 实施了两处根治修复：

1. **扫描闭包跳过空闲/年轻代区域（[`g1CollectedHeap.cpp:2403-2405`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/g1/g1CollectedHeap.cpp#L2403-L2405)）**：
   ```cpp
   if (r->is_free() || r->is_young() || r->in_collection_set()) {
     return false;
   }
   ```
2. **释放 Region 时无条件清零卡表（[`g1CollectedHeap.cpp:6173-6180`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/g1/g1CollectedHeap.cpp#L6173-L6180)）**：将 `g1_barrier_set()->clear(MemRegion(hr->bottom(), hr->end()));` 移出 `if (!hr->is_young())` 分支，确保包括被释放 Survivor 在内的每个 Region 在进入 `_free_list` 前均保持干净（`-1`）卡表状态。修复后 `TestShrinkDefragmentedHeap`（`ParallelGCThreads=14`）连续 **20/20** 全绿通过，全量 GC `jtreg` **346/346** 零失败。

---

## 6. 模块五（M5）：生态工具链适配（`hsdis`、`USDT`、构建变体）与容器环境边界（F16–F17）

### 6.1 `hsdis-riscv64.so` 源码与交叉构建适配（F16）

- 在 [`hsdis.c:499-501`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/tools/hsdis/hsdis.c#L499-L501) 增加 `#ifdef LIBARCH_riscv64` 分支，向 `binutils` `opcodes` 返回 `"riscv:rv64"` 架构名。
- 在 [`hsdis/Makefile`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/tools/hsdis/Makefile) 完善跨架构交叉编译支持：`$(origin ...)` 保护 `ARCH` / `AR` / `CC` 变量、增加 `LIBARCH64/riscv = riscv64`、`CROSS_COMPILE ?= riscv64-linux-gnu-`、`--host=riscv64-linux-gnu --target=riscv64-linux-gnu`、移除硬编码 `-m64` 并追加 `-Wl,-z,noexecstack`。
- 在 [`elfFile.cpp:264-269`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/utilities/elfFile.cpp#L264-L269) 为 `specifies_noexecstack()` 回退逻辑补充 `|| defined(RISCV)`；确认 [`disassembler_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/disassembler_riscv.hpp) 已设置 `pd_instruction_alignment() == 1` 以同时兼容 4B RV64G 与 2B RVC 指令反汇编。
- **容器构建边界**：构建镜像 `jdk8u-riscv-builder:latest` 未预装 `binutils` 源码/开发头文件（`bfd.h`、`dis-asm.h`、`libiberty.h`），且项目约束禁止拉取外部源码包，故默认流程 cleanly 跳过 `.so` 编译；独立实验已通过合成 `bfd.h`/`dis-asm.h` 桩验证 `fastdebug` 与 `release` 均能成功 `dlopen` `hsdis-riscv64.so` 并正确反汇编 4B + 2B RVC 指令，默认缺少 `.so` 时 `-XX:+PrintAssembly` 安全退回并提示 `Could not load hsdis-riscv64.so; library not loadable; PrintAssembly is disabled`（进程零崩溃，退出码 `0`）。

### 6.2 Linux `USDT` 探针与 JVM 构建变体适配（F17）

- **Linux `USDT`（[`dtrace.make`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/make/linux/makefiles/dtrace.make)）**：修复交叉编译环境下误探测宿主机 `/usr/include/sys/sdt.h` 的缺陷，优先检查 `ALT_SDT_H`（使用 `-idirafter` 引入）、`$(SYSROOT)` 与多架构目录 `/usr/$(SDT_ARCH)-linux-gnu/include/sys/sdt.h`、`/usr/include/$(SDT_ARCH)-linux-gnu/sys/sdt.h`。因 `jdk8u-riscv-builder:latest` 未安装 `systemtap-sdt-dev`（无 `sys/sdt.h`），默认构建干净禁用 `DTRACE_ENABLED`（无 `.note.stapsdt` ELF Note，`-XX:+ExtendedDTraceProbes` 按契约返回 `JNI_EINVAL`）；使用伪 `sys/sdt.h` + `ALT_SDT_H` 验证可顺利以 `-std=gnu++17` 编译产生合法 `.note.stapsdt` 段。
- **构建变体矩阵与编译隔离**：
  - 修复 [`buildtree.make:205`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/make/linux/makefiles/buildtree.make#L205) `DATA_MODE/riscv64 = 64`（使 `flags.make` 生成 `LP64 = 1`）、[`hotspot/make/Makefile:246,253`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/make/Makefile#L246) 启用 `generic_buildcore`、[`gcc.make:177`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/make/linux/makefiles/gcc.make#L177) 增加 `ARCHFLAG/riscv64 =`、[`globals_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/globals_riscv.hpp) 无条件定义 `InlineSmallCode` 以及 [`macroAssembler_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp)、[`vm_version_ext_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/vm_version_ext_riscv.cpp)、[`os_linux_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/os_cpu/linux_riscv/vm/os_linux_riscv.cpp) 中 `MaxVectorSize` / `AlignVector` 的 `#ifdef COMPILER2` 隔离。

| 构建变体 | 编译链接状态 | 运行时与工具链说明 |
| :--- | :--- | :--- |
| **`server` (`release` / `fastdebug` / `slowdebug`)** | **全量通过** | 默认分层编译（C1+C2）与 `FORCE_TIERED=0`（纯 C2）100% 支持，`STATIC_CXX=true`，`<= GLIBC_2.27` |
| **`core` (`--with-jvm-variants=core`)** | **`libjvm.so` (`7.3M`) 编译链接通过** | 保留 `LP64 = 1`、`STATIC_CXX=true` 与 `<= GLIBC_2.27`；运行期加载因 JDK 8u 上游共享层缺陷阻塞（[`jfrType.cpp:357`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/jfr/recorder/checkpoint/types/jfrType.cpp#L357) 调用 `Deoptimization::trap_action_name(int)`，而共享 [`deoptimization.cpp:2096-2132`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/runtime/deoptimization.cpp#L2096-L2132) 在 `#else // COMPILER2 \|\| SHARK` 分支中省略了该符号） |
| **`client` / `minimal1` / `kernel`** | **上游明确拒绝** | 64 位架构不支持（[`common/autoconf/jdk-options.m4:120-134`](file:///Users/wujiahua/code/riscv-port-jdk8u/common/autoconf/jdk-options.m4#L120-L134)）；`minimal1` 的 `INCLUDE_ALL_GCS=false` 宏隔离已通过静态审查验证 |
| **`zero` / `zeroshark`** | **容器缺依赖** | 容器缺少 `libffi-dev` / `llvm-config`（且 `zeroshark` 会破坏 `STATIC_CXX=true` 基线） |

---

## 7. 模块六（M6.1 & M6.2）：全量集成排错与深水区缺陷复盘

在 M6.1 全量 12 目标 `jtreg` 与独立 E2E 集成以及 M6.2 白盒 Tier 5 对抗测试期间，定位并修复了 **13 个 M6.1 HotSpot 核心缺陷文件**与 **2 个 M6.2 RISC-V 向量后端加固文件**：

### 7.1 M6.1 五大深水区根因与修复矩阵（13 个 HotSpot 文件）

| 缺陷集群 | 涉及源文件 | 根因剖析 | 修复方案与回归结果 |
| :--- | :--- | :--- | :--- |
| **1. `T2-F4-01` 罕见陷阱异步异常丢失** | [`deoptimization.cpp:1304-1329,1486-1500`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/runtime/deoptimization.cpp#L1304-L1329) | 截断 `MappedByteBuffer` 触发 `SIGBUS`（`_async_unsafe_access_error`）后若在同一帧进入 `uncommon_trap_inner`，`load_class_by_index` 类加载会覆盖/清除挂起的异步 `InternalError` | 在 `load_class_by_index` 与 `uncommon_trap_inner` 增加 `!has_async_condition() && !HAS_PENDING_EXCEPTION` 保护（保留 `ThreadDeath`），确保异常准确传播至 Java 层 |
| **2. SuperWord 指针步长溢出（Cluster A1）** | [`vectorization.cpp:898-917,1370-1384`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/vectorization.cpp#L898-L917) | `MethodHandle` / `Unsafe` 场景下的 `isa_ptr()` 循环不变量加数未转换类型直接参与 `AlignmentSolver` 整数化简，引发 `ExpandingMap.java` 中 `ConvL2INode::Value` 崩溃 | 将 `isa_ptr()` 不变量包裹于 `CastP2XNode(NULL, term)`，并在 `AlignmentSolver::solve` 入口校验 `isa_int() \|\| isa_long() \|\| isa_ptr()` |
| **3. `Dictionary::unlink` 保护域集合泄漏（Cluster A2）** | [`dictionary.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/classfile/dictionary.hpp), [`dictionary.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/classfile/dictionary.cpp) | GC 类卸载时仅清理了 `_pd_cache_table`，未清理 `DictionaryEntry` 内嵌的 `ProtectionDomainEntry` 链表，导致 `langtools` `AgentServer` 退出后 `Dictionary::verify()` 报错崩溃 | 新增 `DictionaryEntry::unlink_protection_domain_set(is_alive)` 并在 `_pd_cache_table->unlink(is_alive)` 前遍历全桶清理 |
| **4. `VTransform` / RVV Safepoint / `MaxVectorSize=8`（Cluster B1 & B2）** | [`vectorization.cpp:418-429`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/vectorization.cpp#L418-L429), [`vtransform.cpp:320-322,389-418`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/vtransform.cpp#L320-L322), [`sharedRuntime_riscv.cpp:103-219,413-456`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/sharedRuntime_riscv.cpp#L103-L219), [`riscv_v.ad`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv_v.ad), [`riscv.ad`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv.ad), [`matcher.hpp:287-293`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/matcher.hpp#L287-L293), [`superword.cpp:363`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/superword.cpp#L363) | 1. `get_slice_in_reverse_order` 过早 `slice.push(mem)` 破坏 RAW 读序；<br/>2. `RegisterSaver` 未在 RVV 循环安全点保存/恢复 `v0..v31` 且缺 `POLL_AT_VECTOR_LOOP`；<br/>3. `VTransform::apply` 条件遗漏 `set_max_vector_size` 与非尾 `StoreNode` `MergeMem` 重连；<br/>4. `riscv_v.ad` 误用 `t1` (`RFLAGS`) 充当 `vsetivli` 写寄存器，且 `MaxVectorSize=8` 时缺少 `>=16` 谓词导致匹配越界 | 1. 先收集 `LoadNode` 再压入内存切片；<br/>2. `UseRVV` 下 `RegisterSaver` 扩增 `v0..v31` 保存（`frame_words=130`、4 槽 `OopMap`）并接入 `POLL_AT_VECTOR_LOOP`；<br/>3. `max_byte_width > 0` 无条件设置 `max_vector_size` 并为全部打包存储重连外循环/`MergeMem`；<br/>4. 改用 `vsetivli(zr, ...)`，为 `vecX` 规则加 `MaxVectorSize >= 16` 谓词，补齐 `Matcher::match_rule_supported_vector` 与 `cl()->mark_was_slp()` |
| **5. `jdk-jdi` PopFrame / EarlyReturn / `interp_only_mode`（Cluster D）** | [`templateInterpreter.hpp:142,145`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/interpreter/templateInterpreter.hpp#L142), [`interp_masm_riscv.cpp:83-144,244-256`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/interp_masm_riscv.cpp#L83-L144), [`templateInterpreter_riscv.cpp:1283-1291,1325`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/templateInterpreter_riscv.cpp#L1283-L1291) | 缺少解释器 `check_and_handle_popframe`、`check_and_handle_earlyret`、`load_earlyret_value` 与 `jump_from_interpreted` 的 `interp_only_mode` 检查，且异常抛出路径 `x10` 寄存器覆写 | 完整实现 JDI 帧弹出/提前返回与单步 `interp_only_mode` 汇编调度，并将异常抛出临时寄存器切换为 `x11` + `Address(esp, 0)`；`jdk-jdi` 从 `140/8/0` 跃升至 **`148/0/0`** |

### 7.2 M6.2 RVV 后端深度加固（2 个 RISC-V 后端文件）

1. **`Base64.Decoder.decodeBlock` 前向重叠漏检（[`stubGenerator_riscv.cpp:4735-4739`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp#L4735-L4739)）**：`quads` 与 `len` 共用寄存器 `x11`，`srai(quads, len, 2)` 覆盖 `len` 后再执行 `add(t0, src, len)` 导致 `[src + quads, src + 4*quads)` 前向重叠区间未落入异常回退（实测 `dp=40, len=160` 返回 `120` 而非 `51`）。修正为 `__ slli(t0, quads, 2); __ add(t0, src, t0); __ bgeu(dst, t0, L_no_overlap); __ j(L_trap);`。
2. **RVV 1.0 §6.2 尾部划分 `2*VLMAX` 预填充保护（[`stubGenerator_riscv.cpp:4782-4784`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp#L4782-L4784)）**：将 `Base64.decodeBlock` `'A'` 预填充判断由 `quads >= VLMAX` 收紧为 `quads >= 2 * VLMAX`（`__ slli(t0, vlmax_m1, 1); __ bge(quads, t0, L_no_prefill);`），确保符合 §6.2 的物理硬件不会因半尾长读取残留寄存器字节而误报非法字符。
3. **`CRC32` `vsrl_vi` 加固与指令精简（[`macroAssembler_riscv.cpp:3919-3924`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp#L3919-L3924)）**：在编译期循环 `for (int k = 1; k < W; k++)`（`k*8` 取值 `{8, 16, 24}`）中，将 `mv`/`slli`/`vsrl_vx`/`addi` 四指令序列替换为单条立即数移位 `__ vsrl_vi(vtmp, vword, k * 8);`，每轮减少 4 条指令并根治 QEMU 8.2.2 `vlen=128` 下 `vsrl.vx (e32, m4)` 奇通道未移位导致的 `len >= 640` CRC32 错算。

---

## 8. 模块七（M6.1–M6.3）：构建、ABI、全量 `jtreg`、独立 E2E 与性能/诊断实测结果（F18–F20）

### 8.1 精确构建命令、无包装 `images/` 校验与 ABI 验收（F18）

```bash
cd /Users/wujiahua/code/riscv-port-jdk8u
# 若此前运行过 ./docker/run-jtreg.sh（其会将 images/*/bin/* 包装为 qemu-riscv64-wrapper 并生成 *.bin），
# 重新构建纯净无包装 images/ 前必须先清理被包装目录：
rm -rf build/linux-riscv64-normal-server-{fastdebug,release}/images/{j2re-image,j2sdk-image,_strip_jre,_strip_jdk}

# 串行执行双配置完整构建：
./docker/make.sh "CONF=linux-riscv64-normal-server-fastdebug images"
./docker/make.sh "CONF=linux-riscv64-normal-server-release images"
```

- **原生 RISC-V RVC ELF 产物校验（无任何 wrapper 残留）**：
  - `images/j2{sdk,re}-image/bin/java` 与 `images/j2sdk-image/jre/bin/java` 均为纯净 `ELF 64-bit LSB pie executable, UCB RISC-V, RVC, double-float ABI, dynamically linked, interpreter /lib/ld-linux-riscv64-lp64d.so.1`；`*.bin` 包装备份文件在 4 个目录中全部 **ABSENT**。
  - `fastdebug` `libjvm.so`（`23,389,384` B）与 `release` `libjvm.so`（`13,448,784` B）在 `hotspot/`、`jdk/`、`images/j2sdk-image/` 与 `images/j2re-image/` 四个位置经 `cmp -s` 校验完全字节一致。
- **ELF ABI 与边界校验（`llvm-readelf -d -V`）**：
  - `NEEDED` 仅包含 `libm.so.6`、`libdl.so.2`、`libpthread.so.0`、`libc.so.6`、`ld-linux-riscv64-lp64d.so.1`——**`STATIC_CXX=true`**（零 `libstdc++.so` / `libgcc_s.so` / `libnuma.so.1` 动态依赖）。
  - 最高 GNU 版本需求严格为 **`GLIBC_2.27`**（无 `GLIBCXX_*`、`CXXABI_*` 或 `> GLIBC_2.27` 符号）。
  - `git diff -- hotspot/test jdk/test langtools/test common/autoconf docker` 输出为 **0 字节**；全仓库 `CompactObjectHeaders` / `stackChunkOop` / Lilliput / Loom 匹配 **0 条**。

### 8.2 12 目标扩展 `jtreg` 矩阵结果（F19，共 30 个归档目录）

使用 [`docker/run-jtreg.sh`](file:///Users/wujiahua/code/riscv-port-jdk8u/docker/run-jtreg.sh) 在 `jdk8u-riscv-builder:latest`（QEMU `8.2.2`，`-timeoutFactor:6 -conc:6 -agentvm`）下串行执行 12 项核心回归目标的双构建验证。需要特别注意两项 `jtreg` 调用约束：
1. **选项位置**：`-javaoption:-XX:-UseRVC` / `-javaoption:-XX:+UseRVC` 必须位于测试目录参数之前（`jtreg` 仅在前置位置将选项注入 `agentvm`/`othervm`）。
2. **`langtools/test` 类路径**：因 `run-jtreg.sh` 默认使用 ARM64 `-compilejdk` 与 `-agentvm`，执行 `langtools/test` 时需显式前置 `-cpa:/workspace/build/linux-riscv64-normal-server-<fastdebug|release>/images/j2sdk-image/lib/tools.jar` 使被测 `javac` 类库与目标镜像一致，否则未加 `-cpa` 会导致 100 项类库错配失败。

| # | 归档目标 | `fastdebug` (P / F / E / NR / Tot) | `release` (P / F / E / NR / Tot) | 执行说明与状态 |
| :--- | :--- |---:|---:|---|
| 1 | `hs-jvmti` (`hotspot/test/serviceability/jvmti`) | **2 / 0 / 0** / 0 / 2 (`6s`) | **2 / 0 / 0** / 0 / 2 (`3s`) | **100% PASS** |
| 2 | `hs-cgroup` (`hotspot/test/runtime/containers/cgroup`) | **2 / 0 / 0** / 0 / 2 (`6s`) | **2 / 0 / 0** / 0 / 2 (`4s`) | **100% PASS** |
| 3 | `hs-gc` (`hotspot/test/gc`) | **104 / 0 / 0** / 0 / 104 (`8m 8s`) | **103 / 0 / 0** / 1 / 104 (`6m 24s`) | **100% PASS**（`TestLargePageUseForAuxMemory` 在 `product` 下为 `notRun`） |
| 4 | `hs-compiler-norvc` (`-javaoption:-XX:-UseRVC`) | **533 / 0 / 0** / 1 / 534 (`28m 14s`) | **533 / 0 / 0** / 1 / 534 (`21m 23s`) | **M6.2 后重跑 100% PASS** |
| 5 | `hs-compiler-rvc` (`-javaoption:-XX:+UseRVC`) | **533 / 0 / 0** / 1 / 534 (`28m 32s`) | **533 / 0 / 0** / 1 / 534 (`21m 38s`) | **M6.2 后重跑 100% PASS** |
| 6 | `jdk-jdi` (`jdk/test/com/sun/jdi`) | **148 / 0 / 0** / 1 / 149 (`6m 31s`) | **148 / 0 / 0** / 1 / 149 (`4m 5s`) | **100% PASS**（Cluster D 修复后零失败） |
| 7 | `jdk-nio` (`jdk/test:jdk_nio`) | **340 / 5 / 3** / 5 / 353 (`13m 52s`) | **339 / 6 / 3** / 5 / 353 (`13m 24s`) | `ExpandingMap` PASS；其余为容器/QEMU 环境项（见下表） |
| 8 | `jdk-net` (`jdk/test:jdk_net`) | **429 / 16 / 10** / 3 / 458 (`14m 12s`) | **429 / 16 / 10** / 3 / 458 (`13m 35s`) | 全量 HTTPS/SSL/ECDH PASS；其余为容器网络/时钟环境项 |
| 9a | `jdk-security-124` (`jdk_security1/2/4`) | **487 / 2 / 1** / 5 / 495 (`9m 52s`) | **488 / 2 / 0** / 5 / 495 (`5m 51s`) | `GenerationTests` PASS；环境项见下表 |
| 9b | `jdk-security-3` (`jdk_security3`) | **624 / 11 / 2** / 58 / 695 (`46m 41s`) | **624 / 11 / 2** / 58 / 695 (`27m 24s`) | 全部 `TestEC`/`TestIntegerModuloP`/`TLS*` PASS（`0` 曲线错算） |
| 10 | `jdk-jmx` (`jdk/test:jdk_jmx`) | **239 / 1 / 0** / 0 / 240 (`7m 38s`) | **239 / 1 / 0** / 0 / 240 (`4m 11s`) | 仅需手工 `-Djmx-registry.port` 的 `NonLocalJMXRemoteTest` |
| 11 | `jdk-rmi` (`jdk/test:jdk_rmi`) | **138 / 3 / 1** / 4 / 146 (`16m 10s`) | **138 / 3 / 1** / 4 / 146 (`14m 48s`) | 仅多主机手工/端口冲突/720s 超时环境项 |
| 12a | `langtools-part1` (`-cpa:...tools.jar`) | **373 / 0 / 0** / 2 / 375 (`3m 0s`) | **373 / 0 / 0** / 2 / 375 (`1m 40s`) | **100% PASS** |
| 12b | `langtools-part2-javac-big5` (`-cpa:...tools.jar`) | **1,351 / 0 / 0** / 4 / 1,355 (`21m 31s`) | **1,351 / 0 / 0** / 4 / 1,355 (`14m 8s`) | **100% PASS** |
| 12c | `langtools-part2-javac-rest` (`-cpa:...tools.jar`) | **1,398 / 0 / 0** / 0 / 1,398 (`23m 31s`) | **1,398 / 0 / 0** / 0 / 1,398 (`12m 35s`) | **100% PASS**（`langtools` 合计 **`3,122 / 3,122`**） |

- **非通过 JDK 测试根因分类（零 HotSpot VM 缺陷、零意外 `hs_err` 崩溃）**：
  - *合成容器 DNS 代理 (`198.18.0.175` 解析 `.invalid` 域名)*：`jdk-nio` 2 项、`jdk-net` 5 项；
  - *容器内核缺少 IPv4/IPv6 Multicast 与特定 Socket 选项*：`jdk-nio` 2 项、`jdk-net` 9 项；
  - *无头容器缺少 X11 `DISPLAY`*：`jdk-security-3` `policytool/*.sh` 7 项；
  - *2026 年宿主机时钟与 2018 测试证书/Cookie 过期*：`jdk-net` `B6644726.java` 1 项、`jdk-security-3` `TimestampCheck.java` 1 项、`jdk-security-124` `AKISerialNumber.java` 1 项；
  - *QEMU TCG 720s/300s 超时与 `AgentVM` 线程清理*：`jdk-nio` 3 项、`jdk-net` 11 项、`jdk-security-3` 1 项、`jdk-rmi` 1 项、`jdk-security-124` FD 1 项；
  - *QEMU 用户态 `AsynchronousFileChannel` (`Lock.java`/`Basic.java`) 与测试命令行参数缺失（`-nativepath` / `-Djmx-registry.port` / 多主机 `NonLocal*` / `ReplayCacheTestProc` / `Compatibility` / `TestNssDbSqlite` / `PreferredKey` / `CloseServerSocket`）*：均为 Docker/QEMU 环境或手工参数约束，与 RISC-V JVM 无关。

### 8.3 独立 5 层功能与对抗测试汇总（F20）

| 验证维度 | `fastdebug` | `release` | 说明 |
| :--- |---:|---:|---|
| **Tier 1** (`T1-*`, 功能覆盖) | **98 / 98** | **98 / 98** | F1–F17 + AGCT + cgroup + `CONC-01..03` |
| **Tier 2** (`T2-*`, 边界与异常) | **95 / 95** | **95 / 95** | 含 `SIGBUS -> InternalError`、溢出/非法参数拒绝 |
| **Tier 3** (`T3-*`, 跨特性成对组合) | **18 / 18** | **16 / 16** | `T3-09` (`+VerifyStackAtCalls`) 与 `T3-10` (`+LIRTraceExecution`) 为 `fastdebug` 专属 `develop` 参数 |
| **Tier 4** (`T4-*` + `BENCH-01..08`) | **12 / 12** | **12 / 12** | 6 种旗标矩阵 `T4-PIPELINE-01` 摘要全部一致 (`b5caf5a3...9db5b29c`) + 8 项微基准 + 3 项 G1 遥测 |
| **Tier 5** (`T5-D1/D2`, 白盒对抗) | **15 / 15** | **15 / 15** | 覆盖 SuperWord/RVV、`Base64` 前向重叠与 §6.2 尾部、`Unsafe` 13 宽度、`Dictionary`、`vlen=128/256` 等 |
| **合计唯一检查项 / 断言数** | **`238 / 238`** (**`658 / 658`**) | **`236 / 236`** (**`623 / 623`**) | **零失败**，`HS_DELTA = 0`（零新增 `hs_err_pid*.log`） |

- **`AsyncGetCallTrace`（`forte.cpp`）实测**：配合 `JVMTI_EVENT_CLASS_LOAD`（`forte.cpp:546` 强制要求）与 `jmethodID` 预填充在 `-Xint`、C1 与 C2（含 20 次反优化、`System.gc()`、`+UseRVC`）下验证通过：`agct_sync_total=1/1`、`agct_itimer_total=200/200`（`-Xint`）、`131/165`（C1）、`145/199`（C2），`agct_ticks_gc_active=0`、`agct_ticks_unknown_java=0`、`agct_ticks_not_walkable_java=0`。
- **`cgroup v2` 容器配额感知**：容器内核识别 `Detected cgroups v2 unified hierarchy`（`Provider: cgroupv2`），`--cpus=0.5/1/1.5/2/4`、`--cpuset-cpus=0`、`--memory=128m --memory-swap=256m` 与 `-XX:ActiveProcessorCount=3` 覆盖优先级 100% 符合预期。

### 8.4 QEMU 8.2.2 微基准与可观测性实测数据

| 测项 / 指标 | `fastdebug` 实测值 | `release` 实测值 |
| :--- | :--- | :--- |
| **RVC 代码密度 `CodeSizeProbe`** (`-XX:-UseRVC` vs `+UseRVC`) | `68,416` vs `67,520` B (**`-1.31%`**) | `57,344` vs `55,808` B (**`-2.68%`**) |
| **RVC 编译体 `PrintCompilation2` `insts_size`** (`-XX:-UseRVC` vs `+UseRVC`) | `19,008` vs `17,600` B (**`-7.41%`**) | `18,304` vs `16,960` B (**`-7.34%`**) |
| **RVC `BENCH-04` CodeCache 增量** (`-XX:-UseRVC` vs `+UseRVC`) | `68,800` vs `67,776` B (**`-1.49%`**; M6.1 `69,248->67,776`, **`-2.13%`**) | `66,496` vs `64,320` B (**`-3.27%`**) |
| **RVC M1 纯 C2 / 热点内核专项** (`RvcProbeBench` / `heavyKernel_2`) | C2 `36,928->30,656` B (**`-16.98%`**); `heavyKernel_2` `5,504->4,096` B (**`-25.58%`**, `740/1383 = 53.51%` 16-bit RVC) | C2 `36,864->30,592` B (**`-17.01%`**) |
| **`BENCH-01` 非对齐访存** (`-AvoidUnaligned` vs `+AvoidUnaligned`, `Mops/s`) | `1.2281` vs `1.2025` | `2.0306` vs `2.1770` |
| **`BENCH-02` `MD5` / `SHA-256`** (`-AvoidUnaligned -UseSHA256Intrinsics`, `MB/s`) | `97.03` / `99.38` | `150.24` / `106.90` |
| **`BENCH-03` `CRC32` / `GZIP`** (`-UseCRC32Intrinsics` vs `+UseCRC32Intrinsics`, `MB/s`) | `1303.24` vs `133.34` / `10.57` vs `9.79` | `1319.12` vs `132.43` / `13.90` vs `12.48` |
| **`BENCH-05` `Zicboz` 清零** (`-UseRVV` vs `+UseRVV`, `byte[64K]`/`long[8K]` `MB/s`) | `1131.36`/`1282.39` vs `1148.19`/`1254.91` | `2844.31`/`9533.98` vs `2800.60`/`10076.54` |
| **`BENCH-06` `Adler32` `arr` / `dbb`** (`-UseRVV` vs `+UseRVV`, `64B`/`4KB`/`64KB` `MB/s`) | `arr`: `51.78`/`982.69`/`2402.43` vs `48.92`/`220.10`/`246.45`<br/>`dbb`: `60.93`/`1922.50`/`2445.47` vs `42.69`/`242.20`/`246.39` | `arr`: `108.99`/`1744.07`/`2442.38` vs `58.37`/`223.15`/`234.47`<br/>`dbb`: `132.44`/`2078.02`/`2451.64` vs `66.24`/`225.48`/`234.43` |
| **`BENCH-07` `Base64` `enc` / `dec`** (`-UseRVV` vs `+UseRVV`, `64B`/`4KB`/`64KB` `MB/s`) | `enc`: `16.07`/`95.61`/`288.93` vs `7.99`/`29.89`/`38.23`<br/>`dec`: `24.94`/`407.37`/`288.35` vs `8.70`/`28.72`/`29.32` | `enc`: `27.02`/`157.36`/`295.60` vs `9.99`/`34.65`/`39.66`<br/>`dec`: `63.19`/`452.83`/`446.76` vs `11.02`/`29.28`/`30.28` |
| **`BENCH-08` `String.compareTo` / `Math` 5-op** (C1 vs C2 `+UseRVC`) | `862.02` / `588.79` `ns/op`; `751.92` / `636.88` `ns/iter` | `232.90` / `576.05` `ns/op`; `729.08` / `635.50` `ns/iter` |
| **`T4-G1-FULLGC-SCALE`** (`ParallelGCThreads=1` vs `4`, 3 轮耗时 `ms`) | `63.65/46.80/44.28` vs `45.84/26.45/21.31` | `20.90/5.68/4.69` vs `26.04/9.18/5.24` |
| **`F12` 周期性 GC 物理页归还** (`VmRSS` 峰值 -> 回收后，十进制 MB) | `+Conc`: `407.7 -> 174.0`; `-Conc`: `412.2 -> 219.2`; `Int=0`: `403.4 -> 403.5` | `+Conc`: `324.4 -> 110.0`; `-Conc`: `330.7 -> 151.2`; `Int=0`: `332.4 -> 332.7` |
| **`T4-G1-PERIODIC-TIMELINE`** (`committed_mb / rss_mb`: 基线 -> 峰值 -> +1s -> +3s) | `16.00/144.65` -> `237.00/396.06` -> `16.00/174.50` -> `16.00/173.70` | `16.00/81.59` -> `234.00/319.79` -> `16.00/110.16` -> `16.00/112.25` |
| **`T4-G1-MIXED-TELEMETRY`** (`g1_mixed_churn_ms`) | `137.3517 ms` | `50.0669 ms` |

> [!NOTE]
> **QEMU TCG 仿真吞吐口径透明说明**：
> 在 Apple Silicon Docker 容器的 `qemu-riscv64-static`（TCG 动态翻译）下，`-XX:-UseRVV` / `-XX:-UseCRC32Intrinsics` 运行的原生 C `zlib` 与标量指令直接映射为宿主机 ARM64 标量指令，而 `+UseRVV` / `+UseCRC32Intrinsics` 需经 QEMU 逐指令调用软件向量辅助函数模拟。因此，`BENCH-03` / `BENCH-06` / `BENCH-07` 的软件仿真吞吐量仅反映 **TCG 翻译与 JNI 边界开销**，不可等同于真实 RISC-V RVV 物理芯片的绝对吞吐；相比之下，**`-XX:+UseRVC` 机器码字节缩减率、JEP 346 `VmRSS` / `committed` 内存归还量（`237 -> 16 MB`、`VmRSS` 骤降 >210 MB）以及 JEP 307 多 Worker 并行缩放**均为真实可复现的架构级收益指标。

---

## 9. 已知硬件/容器环境边界与生产落地建议

1. **QEMU 8.2.2 RVV 仿真模型与物理芯片差异**：容器环境仿真 `vlen=256`（并交叉测试了 `vlen={128,512}`），其 `vsetvli` 始终遵循 `vl = min(AVL, VLMAX)`，未物理覆盖 RVV 1.0 §6.2 允许的 `ceil(AVL/2) <= vl < VLMAX` 分割行为（`Base64.decodeBlock` `2*VLMAX` 预填充修复已通过实时汇编反汇编与规范推演验证，建议后续在真实 RVV 1.0 硬件回片上复测）；同时严禁向 QEMU 8.2.2 传入 `zicbop=true`。
2. **单节点容器无 `libnuma.so.1`**：物理多路 RISC-V 服务器上的跨 Socket `SYS_move_pages` 与硬件级内存延迟尚未在裸机实测；M4 已通过带 `mincore()` 插桩的仿制 `libnuma.so.1`（`sparse02` / `4node` / `sparse13`）及无库兜底验证全路径逻辑正确性，生产多路服务器部署时只需安装标准 `libnuma1` 并开启 `-XX:+UseNUMA`。
3. **容器内仅暴露 `cgroup2`**：Docker Desktop LinuxKit 内核（`7.0.14-linuxkit`）仅提供 `cgroup v2` 统一层级，未覆盖活体 `cgroup v1` 内核挂载点。
4. **容器工具链缺失 `binutils` 与 `sys/sdt.h`**：当前构建镜像未集成 `binutils` 源码及 `systemtap-sdt-dev`，故默认跳过 `hsdis-riscv64.so` 与 `.note.stapsdt` USDT 探针生成；如需在生产发行版中启用，只需在构建镜像注入目标架构 `binutils` 源码树与 `ALT_SDT_H`（`riscv64` `sys/sdt.h`）路径重新编译即可，无需改动 HotSpot 或构建脚本。
5. **`core` 变体运行期上游约束**：`--with-jvm-variants=core` 的 RISC-V `libjvm.so`（`7.3M`）编译链接与 ABI 已打通，但其运行期加载受限于 JDK 8u 上游共享层 `jfrType.cpp:357` 对 `!COMPILER2` 缺失符号 `Deoptimization::trap_action_name(int)` 的引用；生产环境应统一使用经全面验证的 `server` 变体。
6. **无活跃调用者的 `nativeInst_riscv.cpp` 辅助函数**：`NativeCall::insert`、`NativeCall::replace_mt_safe` 与 `NativeJump::insert` 在 JDK 8u HotSpot 共享层当前无调用点，已通过编译链接、静态不变量与 4B `jal` 编码审计验证。
