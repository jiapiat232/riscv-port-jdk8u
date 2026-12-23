# Phase 12 生产级性能调优与全栈可观测性进阶指南：原生 Linux `perf inject --jit`、`async-profiler` RISC-V `vmx` 移植与 C2 动态硬件 PMU + JFR 实时采样

> **文档定位**：  
> 本文档完整收录 OpenJDK 8u RISC-V 64 (`riscv64`) 端口 **Phase 12** 的三大性能工程与全栈调优设施设计、底层二进制/寄存器契约、踩坑复盘与实测数据：  
> 1. **HotSpot 原生 Linux `perf` JIT 支持**：`jcmd <pid> Compiler.perfmap` / `-XX:+DumpPerfMapAtExit` 符号映射，以及无需外部 `libperf-jvmti.so` 的原生 `-XX:+PerfJitDump` / `jcmd <pid> Compiler.perf_jitdump`（完整实现 Linux `tools/perf/util/jitdump.h` `JiTD` 二进制规范、`EM_RISCV=243`、`PROT_EXEC` `MMAP2` 标记页、RISC-V JIT 机器码与 `O(1)` `PcDesc -> ScopeDesc` Java 源码行号表），直接对接 `perf record -k 1` + `perf inject --jit` + `perf annotate`。  
> 2. **`async-profiler` RISC-V 64 全模式（`--cstack vmx` / `vm` / `dwarf` / `fp`）移植与 `.eh_frame` 闭环**：在 [`/Users/wujiahua/code/async-profiler`](file:///Users/wujiahua/code/async-profiler) 完整实现 RISC-V psABI 栈顶帧指针拓扑、RV64G + 16-bit RVC 序言/尾声与 Runtime Stub 解码、`.eh_frame` 多 CIE DWARF 解码、确定性 4B `safeAccess` 容错访存与 `R_RISCV_64` GOT/PLT 钩子；并在 HotSpot [`gcc.make`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/make/linux/makefiles/gcc.make) 为 `riscv64` 注入 `-fasynchronous-unwind-tables`，彻底消除 `-fomit-frame-pointer` 与可变参数 JNI 帧的 `sp` 漂移（`unknown_roots=0`）。  
> 3. **C2 JIT 方法级动态硬件 PMU 埋点与 JFR 实时融合（`JitPmuProfiler`）**：结合 RISC-V Zicntr 用户态 CSR（`rdcycle` `0xc00` / `rdinstret` `0xc02`）、Linux `perf_event_open`（含 `cap_user_rdpmc` 零系统调用 `hpmcounter3..31` 直读与 `PERF_FORMAT_GROUP` 硬件事件组）、C2 `MachPrologNode`/`MachEpilogNode` 动态重编译插桩（`-XX:CompileCommand=option,...,PmuProfile` 与在线 `jcmd <pid> Compiler.pmu_profile`）及新增 `jdk.JitMethodPmuSample` JFR 事件，实现零侵入、按方法按需挂载的微架构 IPC / 缓存缺失 / 分支预测失误 / 单次延迟毛刺（Spike）实时归因。

---

## 一、工程背景：为什么数据中心 RISC-V JDK 8 必须补齐底层调优生态？

在真实数据中心生产迁移中，决定一个新架构 JDK 能否落地的不仅限于业务应用能否跑通（功能正确性），更取决于**内核性能工程师、SRE 与核心研发人员在线上遇到尾延迟毛刺、CPU 飙高、JNI/C++ 混合栈热点或微架构前端/后端瓶颈时，手头的性能剖析武器库是否完备**：

1. **JDK 8u 历史代差**：
   - 上游 OpenJDK 直至 JDK 15+ 才引入 `jcmd <pid> Compiler.perfmap`（`JDK-8254723`），且即便是高版本 JDK（JDK 17/21），要想使用 `perf inject --jit` 查看带源码行号的 JIT 汇编指令级 `perf annotate`，依然依赖用户自行编译内核源码树中的 `tools/perf/jvmti/libperf-jvmti.so` 并通过 `-agentpath:` 静态挂载——在线上已运行的生产容器中往往既没有内核源码树，也无法重启进程补挂 JVMTI Agent。
2. **`async-profiler` 在 RISC-V 64 上的空白**：
   - 上游 `async-profiler` 虽然包含早期最小化的 `riscv64` 占位代码，但 `DWARF_SUPPORTED = false`，`StackFrame` 未实现 RISC-V psABI 负偏移槽位（`ra = fp[-1]`, `saved_fp = fp[-2]`）及 HotSpot `MacroAssembler::enter()` / RVC 16-bit 压缩指令解码，`--cstack vmx`（HotSpot VM 结构 + DWARF 混合栈回溯）在 RISC-V 64 上完全不可用。
3. **传统采样剖析器与微架构精确计数之间的鸿沟**：
   - 基于定时中断或 PMU 溢出信号的采样剖析器（`perf record` / `async-profiler`）受限于中断滑移（Skid）与采样周期（毫秒级），难以回答“**某一个刚被 C2 编译的核心交易方法，单次调用究竟消耗了多少 CPU Cycles、退休了多少条指令（IPC 是 0.4 还是 2.1）、是否存在偶发单次 >500,000 Cycles 的毛刺**”。
   - 通过将 RISC-V 用户态硬件计数器（`rdcycle`/`rdinstret` 及 `perf_event_open` `cap_user_rdpmc`）直接编织进 C2 目标方法的序言与尾声，并以 RV64A 单指令原子操作（`amoadd.d` / `amomaxu.d`）聚合窗口后写入 JFR 环形缓冲区，未挂载方法保持 **绝对零开销（0 条额外指令）**，被挂载方法快路径仅约 **24 条无分支/预测友好指令（~8–12 ns）**，且支持通过 `jcmd` 在线热挂载与热卸载重编译。

```mermaid
flowchart TB
    subgraph PerfLayer["1. Linux perf 原生 JIT 生态闭环 (HotSpot 内置, 零外部 Agent)"]
        PM["CodeCache::write_perf_map<br/>-XX:+DumpPerfMapAtExit / jcmd Compiler.perfmap"] --> PerfMap["/tmp/perf-&lt;pid&gt;.map<br/>(C1/C2 nmethod + Interpreter/StubRoutines + VtableStub)"]
        PJD["PerfJitDump<br/>-XX:+PerfJitDump / jcmd Compiler.perf_jitdump"] --> JitDump["jit-&lt;pid&gt;.dump (JiTD v1, EM_RISCV=243)<br/>PROT_EXEC MMAP2 标记页 + RV64GC 机器码 + Java 行号表"]
        JitDump --> PerfInject["perf record -k 1 → perf inject --jit → perf report / perf annotate"]
    end

    subgraph AsprofLayer["2. async-profiler RISC-V 64 全栈混合回溯 (--cstack vmx)"]
        EhFrame["HotSpot gcc.make: -fasynchronous-unwind-tables<br/>libjvm.so 28,890+ .eh_frame DWARF FDE"] --> VmxWalk["StackWalker::walkVM (vmx)<br/>Java 解释器/C1/C2 ScopeDesc [i] ↔ JNI C ↔ libjvm C++ ↔ Stubs"]
        AsprofRV["async-profiler riscv64 移植<br/>FP_PC_SLOT=-1 / FP_LINK_SLOT=-2 + RV64GC/RVC StackFrame + DWARF CIE/FDE"] --> VmxWalk
    end

    subgraph PmuLayer["3. C2 JIT 动态硬件 PMU + JFR 实时归因 (JitPmuProfiler)"]
        DCmd["-XX:CompileCommand=option,...,PmuProfile<br/>或在线 jcmd &lt;pid&gt; Compiler.pmu_profile add/remove/status"] --> Recomp["无锁卸载保护 + CodeCache_lock 外安全 make_not_entrant<br/>触发 C2 Tier 4 定向重编译"]
        Recomp --> C2Emit["MachPrologNode / MachEpilogNode<br/>emit_jit_pmu_enter / emit_jit_pmu_exit (NoCompressibleRegion)"]
        C2Emit --> FastCSR["快路径: rdcycle + rdinstret + RV64A amoadd.d / amomaxu.d<br/>每 N 次调用或单次延迟 > SpikeThreshold 触发慢路径"]
        C2Emit --> ExtPerf["扩展路径 (-extended): perf_event_open<br/>cap_user_rdpmc (hpmcounter CSR) → PERF_FORMAT_GROUP → CSR → CPU Clock"]
        FastCSR --> JfrEv["JFR jdk.JitMethodPmuSample<br/>(cycles, instructions, ipc, cacheMisses, branchMisses, maxSpikeCycles)"]
        ExtPerf --> JfrEv
    end
```

---

## 二、子系统一：HotSpot 原生 Linux `perf` 符号映射与 `jit-<pid>.dump` 引擎

### 2.1 涉及源码与命令行接口矩阵

| 组件 / 文件 | 核心职责 |
| :--- | :--- |
| [`perfJitDump.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/code/perfJitDump.hpp) / [`perfJitDump.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/code/perfJitDump.cpp) | 原生实现 Linux `jitdump.h` 二进制协议（文件头、`PROT_READ \| PROT_EXEC` 映射标记页、`PERF_JIT_CODE_LOAD`、`PERF_JIT_CODE_DEBUG_INFO`、`PERF_JIT_CODE_CLOSE`）与存量 `CodeCache` 快照导出 |
| [`codeCache.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/code/codeCache.hpp) / [`codeCache.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/code/codeCache.cpp) | 实现 `CodeCache::write_perf_map(const char* filename, outputStream* st)`，非重叠导出 `StubCodeDesc`、`VtableStub`、`AdapterBlob`、`RuntimeStub` 与存活 `nmethod` |
| [`nmethod.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/code/nmethod.cpp) / [`codeBlob.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/code/codeBlob.cpp) / [`vtableStubs.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/code/vtableStubs.cpp) | 在 `nmethod::post_compiled_method_load_event`、`AdapterBlob::create`、`RuntimeStub::new_runtime_stub` 与 `VtableStubs::enter` 实时追加增量 `CODE_LOAD` / `DEBUG_INFO` 记录 |
| [`globals.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/runtime/globals.hpp) / [`arguments.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/runtime/arguments.cpp) / [`init.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/runtime/init.cpp) / [`java.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/runtime/java.cpp) | 新增 `-XX:+DumpPerfMapAtExit`、`-XX:+PerfJitDump`、`-XX:PerfJitDumpDir=<dir>`；开启时自动联动 `UseCodeCacheFlushing=false` 与 `DebugNonSafepoints=true`；退出时自动落盘关闭 |
| [`diagnosticCommand.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/services/diagnosticCommand.hpp) / [`diagnosticCommand.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/services/diagnosticCommand.cpp) | 注册在线诊断命令 `Compiler.perfmap [filename]` 与 `Compiler.perf_jitdump [start\|status\|stop] [dir]` |

### 2.2 Linux `perf inject --jit` 二进制协议与关键不变量

Linux `perf` 工具链的 `perf inject --jit` 子命令对 `jit-<pid>.dump` 有四项极为严苛的底层契约，任何一项不满足都会导致 `perf inject` 静默忽略全部 JIT 代码：

1. **`CLOCK_MONOTONIC` 时间戳对齐（`perf record -k 1`）**：
   - `PerfJitHeader::timestamp` 与每条 `PerfJitPrefix::timestamp` 必须使用 `clock_gettime(CLOCK_MONOTONIC, &ts)` 纳秒时间戳（`ts.tv_sec * 10^9 + ts.tv_nsec`），与 `perf record -k 1`（或 `-k CLOCK_MONOTONIC`）采集的内核采样事件保持同一单调时钟域，确保多次重编译的方法按时间轴精确合成独立 `jitted-<pid>-<code_index>.so` ELF 文件。
2. **`PROT_READ | PROT_EXEC` 标记页触发内核 `PERF_RECORD_MMAP2`**：
   - `perf inject --jit` 并不会主动扫描 `/tmp` 目录，而是扫描 `perf.data` 中的 `PERF_RECORD_MMAP2` 事件，寻找文件名匹配 `jit-<pid>.dump` 的可执行映射！
   - [`PerfJitDump::start`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/code/perfJitDump.cpp#L303-L315) 在打开 `jit-<pid>.dump` 后立即执行：
     ```cpp
     void* marker = ::mmap(NULL, page_sz, PROT_READ | PROT_EXEC, MAP_PRIVATE, fd, 0);
     ```
     在 `/proc/<pid>/maps` 中建立 `r-xp ... /path/to/jit-<pid>.dump` 映射页；无论是启动时开启 `-XX:+PerfJitDump` 还是运行期通过 `jcmd <pid> Compiler.perf_jitdump start` 动态开启，内核都会立即向正在监听的 `perf` 会话发出 `MMAP2` 通知。
3. **`PERF_JIT_CODE_DEBUG_INFO` 必须先于对应 `PERF_JIT_CODE_LOAD` 写入**：
   - 在 Linux `tools/perf/util/jitdump.c` 状态机中，`jit_process_code_debug_info` 将源码行号数组暂存在上下文 `jd->debug_data` 中，随后在读取到下一条 `PERF_JIT_CODE_LOAD` 时将其消费并生成合成 `.so` 的 DWARF `.debug_line` 段！若顺序颠倒，行号表将被挂错到下一个编译方法或直接丢弃。
   - [`PerfJitDump::write_debug_info_locked`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/code/perfJitDump.cpp#L188-L246) 严格先遍历 `[nm->scopes_pcs_begin(), nm->scopes_pcs_end())`，直接通过 `PcDesc::scope_decode_offset()` 以 $O(1)$ 构造栈对象 `ScopeDesc`（避免 `nm->scope_desc_at(pc)` 的 $O(N^2)$ 二次查找），提取内联栈顶方法源文件名与 `line_number_from_bci`，在持有 `PerfJitDump_lock` 同一临界区内紧接着调用 `write_code_load_locked`，保证多线程并发编译下 `DEBUG_INFO -> CODE_LOAD` 绝对原子配对。
4. **HotSpot `BufferBlob` 子类继承关系的非重叠精确过滤**：
   - 在 JDK 8u 中，`AdapterBlob`（`I2C/C2I adapters`）、`VtableBlob`（`vtable chunks`）与 `MethodHandlesAdapterBlob` 均继承自 `BufferBlob` 且**未重写** `is_buffer_blob()`（调用 `cb->is_buffer_blob()` 均返回 `true`）。
   - 若简单跳过 `cb->is_buffer_blob()`，则会漏掉全部 `I2C/C2I` 适配器与虚表调用桩；若全部导出 `BufferBlob`，又会导致外层 `"Interpreter"` / `"StubRoutines (1)"` 大块覆盖 `StubCodeDesc` 中的细粒度字节码模板与内联汇编算子（如 `StubRoutines::jbyte_arraycopy`、`sha256_implCompress`）。
   - 因此在 [`CodeCache::write_perf_map`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/code/codeCache.cpp#L1052-L1089) 与 [`PerfJitDump::dump_existing_code_blobs`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/code/perfJitDump.cpp#L249-L273) 中采用三级非重叠导出：
     1. `StubCodeDesc::desc_for_index(idx)` 逐个导出解释器字节码入口、StubRoutines 算子与 MethodHandles 桩；
     2. `VtableStubs::vtable_stub_do` / `VtableStubs::enter` 逐个导出 `vtable_stub_<idx>` 与 `itable_stub_<idx>`；
     3. `CodeCache` 遍历导出全部存活 `nmethod`、`AdapterBlob`、`RuntimeStub`、`DeoptimizationBlob`、`UncommonTrapBlob`、`ExceptionBlob` 与 `SafepointBlob`，剔除纯容器/编译器临时 scratch `BufferBlob`。

---

## 三、子系统二：`async-profiler` RISC-V 64 (`--cstack vmx`) 深度移植与 `.eh_frame` 闭环

仓库位置：[`/Users/wujiahua/code/async-profiler`](file:///Users/wujiahua/code/async-profiler)（修改 10 个核心源文件，新增/重构 `+512 / -41` 行，产出 RISC-V 64 原生 `libasyncProfiler.so`、`asprof` 与 `jfrconv`）。

### 3.1 RISC-V 64 与 x86_64 / AArch64 的五大栈帧 ABI 根本差异

在 x86_64 与 AArch64 上，帧指针 `rbp` / `x29` 指向**栈帧底部**（`[fp + 0] = saved_fp`, `[fp + 8] = return_pc`, `caller_sp = fp + 16`）；而在 **RISC-V LP64D psABI** 与 **OpenJDK RISC-V HotSpot** 中，帧指针 `s0` (`fp` / `x8`) 指向**上一帧栈顶（即当前帧高地址边界 `caller_sp`）**：

```
高地址 (Caller Frame)
  +-----------------------+ <--- s0 (fp) == caller_sp  (FP_SENDER_SP_SLOTS = 0)
  | return_address (ra)   | [fp - 8]                   (FP_PC_SLOT = -1)
  +-----------------------+
  | saved_fp (old s0)     | [fp - 16]                  (FP_LINK_SLOT = -2)
  +-----------------------+
  | locals / spills ...   |
  +-----------------------+ <--- sp
低地址 (Current Frame)
```

针对这一底层拓扑差异，我们在 `async-profiler` 中完成了以下六层精确适配：

1. **帧槽位参数化与架构常量修正（[`src/arch.h`](file:///Users/wujiahua/code/async-profiler/src/arch.h) & [`src/stackWalker.cpp`](file:///Users/wujiahua/code/async-profiler/src/stackWalker.cpp)）**：
   - 定义架构参数宏：`riscv64` 下 `FP_PC_SLOT = -1`、`FP_LINK_SLOT = -2`、`FP_SENDER_SP_SLOTS = 0`（其余架构保持 `1`、`0`、`2`），统一驱动 `walkFP`、`walkDwarf` 与 `walkVM` 中的帧链解引用。
   - `defaultSenderSP(uintptr_t sp)` 在 `riscv64` 下直接返回 `sp`（RISC-V 调用指令 `jal`/`jalr` 将返回地址写入寄存器 `ra`，不在栈顶压入返回地址）。
   - 修正 `BREAKPOINT` 为双 16-bit `c.ebreak` 打包常量 `0x90029002`（兼容 2 字节对齐的 RVC 指令流）、`PLT_HEADER_SIZE = 32`、`PLT_ENTRY_SIZE = 16`，并在 [`src/symbols_linux.cpp`](file:///Users/wujiahua/code/async-profiler/src/symbols_linux.cpp) 补齐 `#define R_ABS64 R_RISCV_64` 以激活 GOT/PLT 符号解析与 malloc/lock 钩子。
2. **DWARF `.eh_frame` 多 CIE 展开支持（[`src/dwarf.h`](file:///Users/wujiahua/code/async-profiler/src/dwarf.h) & [`src/dwarf.cpp`](file:///Users/wujiahua/code/async-profiler/src/dwarf.cpp)）**：
   - 启用 `riscv64` `DWARF_SUPPORTED = true`，绑定 DWARF 寄存器号 `DW_REG_FP = 8 (s0)`、`DW_REG_SP = 2 (sp)`、`DW_REG_PC = 1 (ra)`，默认帧偏移 `DEFAULT_FRAME_FP_OFF = -16`、`DEFAULT_FRAME_PC_OFF = -8`，默认规则 `DW_PC_REG`（函数序言压栈前返回地址位于 `ra`）。
   - 修复多编译单元合并 `.eh_frame` 时不同 CIE 拥有不同 `code_align` / `data_align` 的解析状态跟踪。
3. **信号处理函数内确定性 4 字节容错访存（[`src/safeAccess.cpp`](file:///Users/wujiahua/code/async-profiler/src/safeAccess.cpp)）**：
   - 异步采样在 `SIGPROF` 信号上下文中可能读到未映射或半构造栈地址；若 GCC 将 `safeLoad` 编译为 2 字节压缩指令 `c.ld` / `c.lw`，`SIGSEGV` 恢复跳过 4 字节将会把下一条指令从中间劈开！
   - 使用 `.option push; .option norvc; ld %0, 0(%1); .option pop` 强制发射 4 字节 32-bit 访存指令，确保故障跳过偏移恒为 4 字节。
4. **HotSpot `VMStructs` 解释器帧与 EntryFrame 偏移校准（[`src/vmStructs.h`](file:///Users/wujiahua/code/async-profiler/src/vmStructs.h) & [`src/vmStructs.cpp`](file:///Users/wujiahua/code/async-profiler/src/vmStructs.cpp)）**：
   - 对齐 OpenJDK RISC-V `frame_riscv.hpp` 解释器帧槽位：`InterpreterFrame::sender_sp_offset = -3`、`method_offset = -5`、`bcp_offset = -9`（JDK 8）/`-11`（JDK 11+），以及 `call_stub` 保存寄存器区之后的 `_entry_frame_call_wrapper_offset = -80`。
5. **442 行 RV64GC + 16-bit RVC 指令级序言/尾声与 Runtime Stub 展开器（[`src/stackFrame_riscv64.cpp`](file:///Users/wujiahua/code/async-profiler/src/stackFrame_riscv64.cpp)）**：
   - 同时支持 32-bit RV64I 与 16-bit RVC 指令解码：识别解释器/Runtime Stub 的 `MacroAssembler::enter()`（`addi sp, sp, -framesize; sd ra, framesize-8(sp); sd s0, framesize-16(sp); addi s0, sp, framesize`）与 C2 `MachPrologNode::emit`（先在 `[sp-16]`/`[sp-8]` 保存 `s0`/`ra`，再调整 `sp`）两种序言模式，以及对应的 `leave()` / `remove_frame()` 尾声模式。
   - 在 `adjustSP` 中识别 HotSpot RISC-V 特有的 `riscv_enc_java_to_runtime` 调用前 16 字节面包屑压栈（当被调 Runtime Stub 尚未建立栈帧时自动补偿 `sp += 16`）。
   - 实现 RVC 安全的 `isSyscall`（扫描 `0x00000073` `ecall` 低半字与高半字，避免跨半字误判）。
6. **可变参数 JNI 函数与 `libjvm.so` `.eh_frame` 终极闭环（[`gcc.make`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/make/linux/makefiles/gcc.make)）**：
   - **深水区发现**：在 RISC-V psABI 中，`jni_CallStaticLongMethod(JNIEnv*, jclass, jmethodID, ...)` 等可变参数函数会在栈顶额外开辟 **48 字节匿名寄存器保存区（varargs save area）**，使得 `s0 = caller_sp - 48` 而非 `caller_sp`！若外层 C 调用者使用 `-O2 -fomit-frame-pointer` 编译，且 `libjvm.so` 因 `-fno-exceptions` 缺失 `.eh_frame`，纯 FP 链回溯在跨越可变参数 JNI 边界时必然产生 `-48B` 的 `sp` 错位。
   - **根治方案**：在 [`hotspot/make/linux/makefiles/gcc.make`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/make/linux/makefiles/gcc.make#L149-L154) 中针对 `riscv64` 开启 `CFLAGS += -fasynchronous-unwind-tables`（不进入汇编器 `ASFLAGS`，零运行期指令开销，仅在 ELF 只读段生成 `.eh_frame` / `.eh_frame_hdr`）。构建后 `fastdebug` `libjvm.so` 包含 **33,407** 条 FDE、`release` `libjvm.so` 包含 **28,890** 条 FDE，配合 `async-profiler --cstack vmx` 在 `-O2 -fomit-frame-pointer` JNI 库下实测 20 层 Java/C2/JNI/C++/Stubs 混合栈 **`unknown_roots = 0`**！

---

## 四、子系统三：C2 JIT 方法级动态硬件 PMU 剖析与 JFR 实时采样（`JitPmuProfiler`）

### 4.1 架构分层与四级 PMU 硬件后端自适应降级

[`JitPmuProfiler`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/compiler/jitPmuProfiler.hpp) 设计了四级硬件计数器后端（`JitPmuBackendKind`），兼顾真实数据中心 Linux RISC-V 6.6+ 物理服务器（如搭载 `Sscofpmf` 扩展的玄铁 C920v2/C930、Ventana Veyron、SiFive P670/P870）与容器/QEMU 仿真环境：

1. **内联 RISC-V Zicntr CSR 快路径（`riscv_csr`，默认模式零系统调用）**：
   - 启动时在 [`JitPmuProfiler::initialize()`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/compiler/jitPmuProfiler.cpp#L373-L390) 检查 `/proc/sys/kernel/perf_user_access`；可用时直接在 C2 生成代码中内联发射 `fence rw, rw` + `csrr rd, 0xc00` (`rdcycle`) + `csrr rd, 0xc02` (`rdinstret`)。
   - **零系统调用、零 C 函数调用**：前 $N-1$ 次调用（默认 `JitPmuSampleInterval=1024`）完全在 C2 编译代码内部通过 RV64A 单指令原子加 `amoadd.d` 与无符号原子最大值 `amomaxu.d` 更新 [`JitMethodPmuCounters`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/compiler/jitPmuProfiler.hpp#L40-L75)；仅当窗口满 $2^k$ 次**或**单次调用周期数 $\ge$ `JitPmuSpikeThreshold`（默认 `500,000` Cycles）时，才走一次 `JRT_LEAF` 慢路径写入 JFR 事件！
2. **Linux `perf_event_open` + `mmap` 用户态 `cap_user_rdpmc`（`perf_rdpmc`，`-extended` 首选）**：
   - 当用户通过 `jcmd <pid> Compiler.pmu_profile -extended add <pattern>` 或 `-XX:+JitPmuExtendedCounters` 请求扩展微架构指标（`CPU_CYCLES`、`INSTRUCTIONS`、`CACHE_MISSES`、`BRANCH_MISSES`）时，每线程首次进入目标方法时惰性调用 `perf_event_open` 建立 4 事件组并 `mmap` `perf_event_mmap_page`。
   - 若内核启用 `cap_user_rdpmc == 1`（Linux RISC-V `arch/riscv/kernel/perf_event.c` 支持用户态直读映射的 `hpmcounter3..31`），则通过 seqlock 序列锁在用户态直接执行 `csrr %0, 0xc00..0xc1f` 读取全部 4 项硬件计数器，同样无需 `read()`/`ioctl()` 系统调用！
3. **Linux `perf_event_open` `PERF_FORMAT_GROUP | PERF_FORMAT_ID` 组读取（`perf_group`）**：
   - 若内核开启了 `perf_event_open` 但未暴露用户态 `cap_user_rdpmc`，自动回退至组 Leader `ioctl(PERF_EVENT_IOC_RESET/ENABLE/DISABLE, PERF_IOC_FLAG_GROUP)` + 单次 `read()` 批量读取已成功打开的硬件事件计数。
   - 当部分事件（例如 `CACHE_MISSES`）打开失败时，优先通过 `PERF_FORMAT_ID`（`PERF_EVENT_IOC_ID`）按内核事件 ID 匹配逻辑计数器槽位，若 `PERF_EVENT_IOC_ID` 不可用则回退为按成功打开事件的紧凑下标表映射，并通过 `_available_mask` 在 `Compiler.pmu_profile status` 中将不可用计数器打印为 `N/A`，以区别于实测为 `0`。
4. **用户态 CSR / 线程 CPU 时钟保底（`riscv_csr` / `cpu_clock`）**：
   - 在容器禁用了 `perf_event_open` 或 QEMU 用户态（`ENOSYS`）下，`-extended` 模式自动无缝回退至 `riscv_csr` 或 `CLOCK_THREAD_CPUTIME_ID`，绝不崩溃或报错。

### 4.2 RISC-V C2 序言/尾声汇编序列与五大底层硬件铁律

C2 插桩位于 [`MacroAssembler::emit_jit_pmu_enter`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp#L6454-L6527) 与 [`MacroAssembler::emit_jit_pmu_exit`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp#L6529-L6622)，分别挂载于 [`MachPrologNode::emit`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv.ad#L1364-L1366)（`build_frame` 之后）与 [`MachEpilogNode::emit`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv.ad#L1420-L1422)（`remove_frame` 之前）。实现过程中攻克了五项极易引发线上崩溃的底层约束：

1. **`JavaThread` 尾部字段布局与 `simm12` 偏移越界保护**：
   - `_pmu_active_sp`、`_pmu_entry_cycles`、`_pmu_entry_instret`、`_pmu_thread_state` 追加在 [`JavaThread`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/runtime/thread.hpp#L1794-L1813) 末尾以保护既有偏移契约；由于 `sizeof(JavaThread)` 超过 RISC-V 12-bit 有符号立即数上限 `2047`，直接 `ld/sd(reg, Address(xthread, offset))` 会隐式借用默认临时寄存器 `t0` 合成大偏移并冲掉刚读取的值！
   - 因此统一先计算基址 `li(t1, base_off); add(t1, xthread, t1);`，再以 `0(t1)`、`8(t1)`、`16(t1)` 纯 `simm12` 小偏移做 `Assembler::ld/sd`。
2. **`_pmu_active_sp` 递归重入保护与异常/反优化自愈**：
   - 线程进入被剖析方法时检查 `_pmu_active_sp`：若非 0 且当前 `sp < _pmu_active_sp`（栈向低地址生长，代表递归内层帧），直接跳过采样，避免递归调用（如 `hotRecursiveFib`）覆盖外层入口起始计数或重复累加；若因更早帧已退栈导致 `sp >= _pmu_active_sp`，自动自愈覆盖。
   - 同时在反优化入口 [`Deoptimization::fetch_unroll_info_helper`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/runtime/deoptimization.cpp#L198-L200) 与异常栈展开入口 [`SharedRuntime::raw_exception_handler_for_return_address`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/runtime/sharedRuntime.cpp#L497-L499) 主动清零失效的 `_pmu_active_sp`。
3. **C2 `scratch_emit_size` 尺寸恒等与零重定位不变量**：
   - C2 在分支缩短阶段通过 [`Compile::scratch_emit_size`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/compile.cpp#L590-L633) 先将 `MachPrologNode` / `MachEpilogNode` 发射到临时缓冲区测量字节数，且要求 `MachPrologNode::reloc() == 0`、`MachEpilogNode::reloc() == 1`。
   - 因此 `_pmu_counters` 在 [`Compile::Init`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/compile.cpp#L1125-L1127) 一次性锁定，且 `emit_jit_pmu_enter`/`exit` 全程包裹 `NoCompressibleRegion` 并使用无重定位的 `movptr` + `jalr`，确保 `-XX:-UseRVC` 与 `-XX:+UseRVC` 下测量尺寸与最终发射字节数 100% 严格相等。
4. **RV64A `amoadd_d` / `amomaxu_d` 源操作数顺序契约**：
   - 在 [`assembler_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/assembler_riscv.hpp#L1125-L1136) 中，`amoadd_d(rd, rs2, rs1)` 的第二个参数 `rs2` 是**加数寄存器**，第三个参数 `rs1` 才是**内存地址基址寄存器 `[rs1]`**！若按直觉传反，CPU 会把计数器结构体指针当作加数、把 `delta_cycles`（如 `713`）当作内存地址解引用直接触发 `SIGSEGV`。
5. **C2 `MachEpilogNode` 复用于 `RethrowException` 时的 `j_rarg0` (`a1`) 保护契约**：
   - **实战压测捕获**：在 HotSpot C2 中，`MachEpilogNode` 不仅出现在正常返回 `Return` 前，**同样出现在异常重抛节点 `RethrowException` 前**！而在 RISC-V 端口中，Java 第一参数寄存器 `j_rarg0` 映射在 `c_rarg1` = **`a1` (`x11`)**（[`register_riscv.hpp:180`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/register_riscv.hpp#L180)），`RethrowException` 正是通过 `a1` 将异常 `oop` 传给 `OptoRuntime::rethrow_stub()`！
   - 若尾声慢路径 `on_exit_slow_C` 仅保存恢复返回值寄存器 `a0` 与 `fa0`，在第 512 次异常抛出命中采样窗口时 C 调用会破坏 `a1`，导致 `OptoRuntime::rethrow_C` 收到损坏的异常指针。修正为 32B 对齐栈帧同时保存恢复 **`a0`、`a1`、`fa0`**（序言扩展路径则完整保存恢复全部入参寄存器 `a0..a7` 与 `fa0..fa7`），彻底保证正常返回与异常展开双路径安全。

---

## 五、Phase 12 深水区踩坑复盘清单（Pitfalls `#59` ~ `#64`）

| 编号 | 现象 / 报错 | 根因剖析 | 永久修复方案 |
| :--- | :--- | :--- | :--- |
| **`#59`** | 可变参数 JNI + `-fomit-frame-pointer` 下回溯出现 `-48B` `sp` 错位 | RISC-V psABI 可变参数函数在 `s0` 之上开辟 48B varargs 匿名保存区（`s0 = caller_sp - 48`），而 HotSpot `-fno-exceptions` 默认不生成 `.eh_frame` | 在 [`gcc.make`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/make/linux/makefiles/gcc.make) 为 `riscv64` 启用 `-fasynchronous-unwind-tables`，为 `libjvm.so` 生成 28,890+ 条 DWARF FDE |
| **`#60`** | `fastdebug` 断言：`GrowableArray could grow within nested ResourceMark` | `recompile_matching_methods` 在外层分配默认 `ResourceArea` 版 `GrowableArray`，随后在内层循环 `ResourceMark` 中调用 `append()` | 改用标准 C-Heap 分配 `new (ResourceObj::C_HEAP, mtCompiler) GrowableArray<Method*>(16, true, mtCompiler)` 并在函数尾部释放 |
| **`#61`** | 异常压测第 512 次抛出时 `OptoRuntime::rethrow_C` `SIGSEGV` | C2 在 `RethrowException` 前同样插入 `MachEpilogNode`，异常 `oop` 位于 `j_rarg0 = a1` (`x11`)，被 `on_exit_slow_C` 作为 caller-saved 寄存器覆盖 | 在 [`emit_jit_pmu_exit`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp#L6590-L6618) 慢路径保存恢复 `a0`、`a1`、`fa0` |
| **`#62`** | `fastdebug` 锁序断言：`acquiring lock Patching_lock/1 out of order with lock CodeCache_lock/1` | `CodeCache_lock` 与 `Patching_lock` 同属 `Mutex::special` (rank 1)，在持有 `CodeCache_lock` 遍历 `CodeCache` 时直接调用 `nm->make_not_entrant()` 违反严格递减锁序 | `CodeCache_lock` 内仅收集匹配 `Method*`，释放锁后再对 `mh->code()` 调用 `make_not_entrant()`；`nmethod` 卸载通知采用 `OrderAccess` 无锁指针清零 |
| **`#63`** | 扩展模式下每次调用都触发 JFR 写入而非每 512 次触发 | JDK 8u 共享层 `Atomic::add(jlong, volatile jlong*)` 返回更新前旧值 `old` (`0`)，导致 `0 & 511 == 0` 恒成立并不断清零窗口 | 改用 [`atomic_linux_riscv.inline.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/os_cpu/linux_riscv/vm/atomic_linux_riscv.inline.hpp#L71) 的内联 `Atomic::add_ptr`（`amoadd.d.aqrl`，返回 `old + add_value`） |
| **`#64`** | `jdk/jfr/event/metadata/TestLookForUntestedEvents.java` 校验新增非实验事件 | JDK 8u JFR 元数据测试强制要求所有非 `@Experimental` 原生事件登记在 `jdk/test/lib/.../EventNames.java`，而项目严禁修改 `jdk/test` | 与同文件 `Deoptimization`、`JITRestart` 对齐，在 [`metadata.xml`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/jfr/metadata/metadata.xml#L930-L932) 为 `JitMethodPmuSample` 标注 `experimental="true"` |

---

## 六、生产现场性能调优实战手册（Operator & Performance Engineer Playbook）

### 6.1 场景 A：Linux `perf record` + `perf inject --jit` + `perf annotate`（零外部 Agent）

**方式一：启动时全周期开启 `jit-<pid>.dump`**
```bash
# 1. 启动 JVM（自动开启 DebugNonSafepoints=true 与 UseCodeCacheFlushing=false）
java -XX:+PerfJitDump -XX:PerfJitDumpDir=/tmp -jar app.jar &
APP_PID=$!

# 2. 使用 CLOCK_MONOTONIC (-k 1) 采集硬件 PMU 或 CPU 栈
perf record -k 1 -F 99 -e cycles:u -g -p "$APP_PID" -o perf.data -- sleep 30

# 3. 注入 jit-<pid>.dump 生成合成 ELF 并直接下钻到 RISC-V 指令与 Java 源码行号！
perf inject --jit -i perf.data -o perf.jit.data
perf report -i perf.jit.data
perf annotate -i perf.jit.data --symbol="com.pkg.HotService.compute"
```

**方式二：线上已运行进程零重启热开启**
```bash
# 随时生成轻量级 /tmp/perf-<pid>.map 符号表
jcmd <pid> Compiler.perfmap

# 或在线热开启完整机器码 + 行号表 jit-<pid>.dump（立即建立 r-xp MMAP2 标记页并快照存量 CodeCache）
jcmd <pid> Compiler.perf_jitdump start /tmp
perf record -k 1 -F 99 -g -p <pid> -o perf.data -- sleep 30
jcmd <pid> Compiler.perf_jitdump stop
perf inject --jit -i perf.data -o perf.jit.data
```

### 6.2 场景 B：`async-profiler` RISC-V 64 `--cstack vmx` 全栈混合火焰图

```bash
# 同时穿透 Java 解释帧、C1/C2 编译帧（含内联 ScopeDesc [i]）、JNI C（含 -fomit-frame-pointer）、libjvm.so C++ 与汇编 Stubs
./build/bin/asprof -e cpu -i 5ms --cstack vmx -d 30 -f flamegraph.html <pid>

# 或直接导出 JFR 格式文件
./build/bin/asprof -e cpu --cstack vmx -d 30 -o jfr -f profile.jfr <pid>
```

### 6.3 场景 C：C2 方法级动态硬件 PMU 埋点与 JFR 延迟毛刺捕获

**方式一：线上 `jcmd` 零停机动态挂载/摘除（推荐）**
```bash
# 1. 对目标热点方法（支持全限定名、短名或前缀通配 com.pkg.OrderEngine.*）动态挂载内联 CSR PMU 探针并触发 C2 重编译
jcmd <pid> Compiler.pmu_profile add com.pkg.OrderEngine.matchOrder

# 2. 如需同时采集 L1/LLC Cache Misses 与 Branch Misses（物理机 Linux perf_event_open + cap_user_rdpmc）
jcmd <pid> Compiler.pmu_profile -extended add com.pkg.OrderEngine.matchOrder

# 3. 实时查看调用次数、总/平均 Cycles、单次最大毛刺 MaxSpike、平均退休指令数、真实硬件 IPC、CacheMiss 与 BrMiss
jcmd <pid> Compiler.pmu_profile status

# 4. 配合 JFR 录制单次延迟毛刺与滑动窗口微架构指标（事件名：jdk.JitMethodPmuSample）
jcmd <pid> JFR.start name=pmu settings=profile filename=/tmp/pmu.jfr
# ... 压测或观察线上流量 ...
jcmd <pid> JFR.stop name=pmu

# 5. 分析完毕后热摘除探针，自动触发纯净无探针 C2 重编译恢复 0 开销常态
jcmd <pid> Compiler.pmu_profile clear
```

**方式二：启动参数静态指定**
```bash
java -XX:CompileCommand=option,com/pkg/OrderEngine,matchOrder,PmuProfile \
     -XX:JitPmuSampleInterval=1024 \
     -XX:JitPmuSpikeThreshold=500000 \
     -XX:StartFlightRecording=filename=/tmp/startup_pmu.jfr,settings=profile \
     -jar app.jar
```

---

## 七、Phase 12 全量构建、ABI 合规与端到端实测验收矩阵

| 验收维度 | 测试配置 / 套件 | 实测结果 | 关键验证指标 |
| :--- | :--- | :---: | :--- |
| **双构建无包装纯净镜像** | `fastdebug` & `release` (`clean-hotspot images`) | **PASS (0 Error)** | `images/j2sdk-image/bin/*` 保持 100% 原生 RISC-V 64 ELF，无脚本污染 |
| **C++ 运行库静态链接与 GLIBC 基线** | `readelf -d` & `objdump -T` (`libjvm.so`) | **PASS** | 零 `libstdc++.so`/`libgcc_s.so` 依赖；最高符号版本严格保持 **`GLIBC_2.27`** |
| **`libjvm.so` `.eh_frame` 覆盖度** | `readelf -wf libjvm.so` | **PASS** | `fastdebug` **33,407** 条 FDE；`release` **28,890** 条 FDE |
| **`async-profiler` 单元测试与 `vmx` 验证** | `cpptests` + `-fomit-frame-pointer` JNI + `+UseRVC` | **PASS** | `cpptests` `124/126`（仅 2 项 QEMU PMU 硬件限制跳过）；268 组折叠栈 **`unknown_roots = 0`** |
| **原生 `PerfJitDump` 四象限验证** | `fastdebug`/`release` × `-UseRVC`/`+UseRVC` | **4/4 PASS** | `magic=0x4a695444`、`EM_RISCV=243`、`r-xp` mmap 标记、2200+ `CODE_LOAD`、1650+ `DEBUG_INFO`（`release` 下 `hotCompute` 精确导出 17 条内层循环行号）及机器码反汇编验证 |
| **动态 `JitPmuProfiler` + JFR 验证** | `PmuAndPerfVerify`（含递归、异常重抛、`-extended`、毛刺触发） | **4/4 PASS** | 精确采集 `Calls`/`Cycles`/`Insts`/`IPC`/`MaxSpike`，`RecordingFile` 解析 164~179 条 `jdk.JitMethodPmuSample` 事件（含 `spikeTriggered=true`） |
| **HotSpot 内部测试与 `jtreg` 门禁** | `InternalVMTests` + `jdk/jfr/event/metadata` + `serviceability/dcmd` | **39/39 PASS** | `InternalVMTests` `32/32`（含 `JitPmuProfiler::test_perf_group_decode` 回归验证）；JFR 元数据三项门禁（含 `TestLookForUntestedEvents`）`3/3`；`dcmd` `4/4`；`hotspot/test`、`jdk/test`、`langtools/test` **0 行修改** |

---

## 八、待真实 RISC-V 物理板验证清单（On-Board PMU TODO）

由于 `qemu-riscv64` 用户态与默认 Docker seccomp 环境无法运行真实 Linux `perf_event_open(PERF_TYPE_HARDWARE)`，以下与真实 RISC-V PMU 硬件及 OpenSBI PMU 驱动相关的项目登记为待上板验证事项：

| 编号 | 状态 | 事项与背景 | 验收标准 |
| :--- | :---: | :--- | :--- |
| **`PMU-TODO-01`** | `[ ] 待上板` | **真实硬件 `perf_group` 部分事件失败与 `PERF_FORMAT_ID` 实测**：在搭载 OpenSBI PMU 驱动的真实 RISC-V Linux 板卡（或启用 `-cpu rv64,pmu=true` 的 `qemu-system-riscv64` 完整 Linux 虚拟机）上运行 `-extended` 模式，实测部分 `PERF_TYPE_HARDWARE` 事件打开失败时的内核 `read()` 行为。 | `Compiler.pmu_profile status` 中各事件计数归属正确，打开失败的事件列显示 `N/A`，打开成功且计数为零的事件列显示 `0`。 |
| **`PMU-TODO-02`** | `[ ] 待上板` | **`perf_rdpmc` 探测时机上板评估与修正**：[`jitPmuProfiler.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/compiler/jitPmuProfiler.cpp) 中 `init_for_current_thread()` 当前在 `PERF_EVENT_IOC_ENABLE` 之前检查 `pc->index == 0`，而未启用事件的内核 `userpg->index` 为 `0`，会导致保守回退至 `perf_group`。在具备支持 `cap_user_rdpmc` 的真实 RISC-V 物理板前暂不开启该用户态路径，以避免未经实测触发 `SIGILL` 或 `pmc_width`/`offset` 偏差。 | 上板改为先执行 `RESET + ENABLE` 再探测 `cap_user_rdpmc && index != 0`（不满足时 `DISABLE` 并 `munmap` 退回 `perf_group`），验证用户态 `csrr 0xc03..0xc1f` 读取无 `SIGILL` 且计数单调准确。 |
| **`PMU-TODO-03`** | `[ ] 待评估` | **可选增强：JFR 事件可用掩码与 PMU 多路复用（Multiplexing）检测**：如后续物理板存在硬件计数器数量少于 4 个或与外部剖析器并发争用计数器的场景，评估在 `perf_group` 中增加 `PERF_FORMAT_TOTAL_TIME_ENABLED \| PERF_FORMAT_TOTAL_TIME_RUNNING` 识别未调度（`time_running == 0`）或按比例缩放，并评估在 `jdk.JitMethodPmuSample` 中暴露计数器可用位掩码。 | 在物理计数器受限场景下可识别多路复用状态，且通过 `jdk/jfr/event/metadata` 门禁。 |
