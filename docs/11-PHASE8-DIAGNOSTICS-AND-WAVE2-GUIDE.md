# 11. Phase 8 全栈可观测性（JFR / SA Core Dump）、C2 Wave 2 深度优化与高价值底层 Bug 复盘指南

> **文档定位**：本文档完整记录 `riscv-port-jdk8u` 在 **Phase 8** 阶段的三项核心工程成果：
> 1. **Phase 8A（全栈可观测性与离线 Core Dump 诊断体系）**：完成在线 Attach 诊断工具链（`jstack` / `jmap` / `jcmd` / `jinfo` / `jstat` / `jps`）、Java Flight Recorder (JFR) 全量 434 项测试验证，以及从零移植 RISC-V 64 **Serviceability Agent (`libsaproc.so` + `sa-jdi.jar`)** 离线 Core Dump 分析能力。
> 2. **Phase 8B（QEMU 8.2.2 工具链升级与 C2 Wave 2 深度性能特性 Backport）**：将仿真执行引擎升级至 Ubuntu 24.04 (`noble`) 的 **QEMU 8.2.2**，全面开启并实测验证 **`Zba`、`Zbb`、`Zbs`、`Zicond`、`RVV 1.0`、CodeCache Trampoline Stub 共享去重（`JDK-8280152`）以及 SHA-1 / SHA-256 / SHA-512 C2 Intrinsics**。
> 3. **Phase 8 五大高价值底层 Bug 深度复盘**：逐一剖析在 JFR 压力测试与 QEMU 8.2.2 新指令集全量 `jtreg` 回归中捕获并根治的 5 个极具代表性的底层 JIT / Stub / 内存模型 Bug。

---

## 一、Phase 8A：RISC-V 64 全栈可观测性与故障诊断架构

生产环境运行大型 Java 服务时，仅有高性能 JIT 编译器远远不够，必须具备完善的**在线动态诊断（Live Attach Diagnostics）**、**低开销持续性能剖析（JFR）**与**进程崩溃后的离线尸检（Post-Mortem Core Dump Analysis via SA）**三大支柱。

```
+-----------------------------------------------------------------------------------+
|                  OpenJDK 8u RISC-V 64 Observability & Diagnostics                 |
+-----------------------------------------+-----------------------------------------+
|       1. Live Attach & JFR (In-VM)      |   2. Serviceability Agent (Out-of-VM)   |
|  - Dynamic Attach Listener (Unix Socket)|  - Native C Ptrace/ELF Layer:           |
|  - VM_ThreadDump / HeapInspection       |    libsaproc.so (EM_RISCV=243, regset)  |
|  - JFR Signal Profiler (SIGPROF)        |  - Java Reflection & Unwinder Layer:    |
|    os::Linux::ucontext_get_pc()         |    sa-jdi.jar (RISCV64Frame,            |
|    pd_get_top_frame_for_profiling()     |    RISCV64CurrentFrameGuess, DWARF/FP)  |
+-----------------------------------------+-----------------------------------------+
|  Tools: jcmd, jstack, jmap, jinfo,      |  Tools: jstack -F / jstack <exe> <core> |
|         jstat, jps, JFR (.jfr)          |         jmap -F   / jmap <exe> <core>   |
|                                         |         CLHSDB / HSDB                   |
+-----------------------------------------+-----------------------------------------+
```

### 1.1 在线诊断工具链（Live Attach Diagnostics）验证

在线诊断工具（不带 `-F` 参数的 `jstack`、`jmap`、`jcmd`、`jinfo`）通过 `/tmp/.java_pid<pid>` Unix Domain Socket 连接目标 JVM 内部的 `AttachListener` 线程，由目标 JVM 在安全点（Safepoint）或并发线程中执行诊断命令。

* **实测覆盖**：
  * `jdk/test/sun/tools/jstack`、`jmap`、`jcmd`、`jinfo`、`jstat`、`jstatd`、`jps`
  * `hotspot/test/serviceability/attach`、`sa`、`dcmd`
* **验证结果**：**35 / 35（100% Passed）**。

### 1.2 Java Flight Recorder (JFR) 异步信号栈回溯架构

JFR 的核心难点在于 **`ExecutionSample` 异步信号采样**：当定时器向正在运行解释器、C2 编译代码或 C++ Runtime 函数的 `JavaThread` 发送信号时，采样处理器必须在不破坏寄存器现场、不触发死锁也不发生非法内存访问（`SIGSEGV`）的前提下，从 Linux 内核压入用户栈的 `ucontext_t` 中提取 `pc`、`sp`、`fp`（`s0`/`x8`）并完成安全的栈回溯：

1. **信号上下文寄存器提取**（[`os_linux_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/os_cpu/linux_riscv/vm/os_linux_riscv.cpp)）：
   * Linux RISC-V `ucontext_t` 的 `uc_mcontext.__gregs` 数组中，`__gregs[0]`（`REG_PC`）存放信号打断点的指令地址 `PC`，`__gregs[2]`（`REG_SP`）存放栈指针 `sp`，`__gregs[8]`（`REG_S0`）存放帧指针 `fp`。
2. **异步剖析栈顶帧构建**（[`frame_linux_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/os_cpu/linux_riscv/vm/frame_linux_riscv.cpp)）：
   * `JavaThread::pd_get_top_frame_for_profiling` 首先检查线程是否拥有已锚定的 `last_Java_frame`（例如正处于 JNI 或 VM Runtime 调用中）；
   * 若线程正在直接执行 Java 代码（Interpreter 或 C1/C2 `CodeBlob`），则检查 `pc` 所在的 `CodeBlob` 并验证 `fp` / `sp` 边界合法性（`safe_for_sender`），构造出顶层 `frame` 交由 JFR `OSThreadSampler` 遍历调用栈。
3. **验证结果**：`jdk/test/jdk/jfr` 全集 **434 / 434（100% Passed）**（在修复下文第 3.1 节所述的 `JDK-8339154` C2 窄指针零存储 Bug 后全量通过）。

### 1.3 Serviceability Agent (`libsaproc.so` + `sa-jdi.jar`) 离线 Core Dump 诊断移植

当生产环境 JVM 发生 Native Crash（`SIGSEGV` / `SIGABRT`）产生 Core Dump 文件，或者进程卡死无法响应 Socket Attach 时，必须依靠 **Serviceability Agent (SA)** 从外部直接解析 ELF Core Dump 文件或通过 `ptrace` 读取目标进程内存来恢复 Java 线程栈与堆拓扑。

我们在 Phase 8A.3 中完整实现了 RISC-V 64 的 SA 双层架构：

#### （1）Native 底层：[`libsaproc.so`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/agent/src/os/linux/ps_core.c) ELF Core 与寄存器集解析
* **构建系统接入**：
  * 更新 [`hotspot/make/linux/makefiles/defs.make:311-319`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/make/linux/makefiles/defs.make#L311-L319) 与 [`jdk/make/Images.gmk:129-133`](file:///Users/wujiahua/code/riscv-port-jdk8u/jdk/make/Images.gmk#L129-L133)，为 `riscv64` 启用 `sa-jdi.jar` 与 `libsaproc.so` 编译及镜像打包。
* **ELF `EM_RISCV` 与 `PT_GETREGSET` 适配**：
  * 在 [`ps_core.c`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/agent/src/os/linux/ps_core.c) 中支持 `EM_RISCV (243)` ELF 机器类型识别与 `core_handle_prstatus` 中 RISC-V `elf_gregset_t`（32 个 64 位寄存器：`pc` + `x1..x31`）提取；
  * 在 [`LinuxDebuggerLocal.c`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/agent/src/os/linux/LinuxDebuggerLocal.c) 中实现 `getThreadIntegerRegisterSet0` 的 `riscv64` 分支，将 `user_regs_struct` 的 32 个寄存器精确投射到 Java 层 `RISCV64ThreadContext`。

#### （2）Java 反射与栈回溯层：`sa-jdi.jar` RISC-V 64 帧展开引擎
* **32 寄存器上下文定义**：
  * [`RISCV64ThreadContext.java`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/agent/src/share/classes/sun/jvm/hotspot/debugger/riscv64/RISCV64ThreadContext.java) 与 [`LinuxRISCV64ThreadContext.java`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/agent/src/share/classes/sun/jvm/hotspot/debugger/linux/riscv64/LinuxRISCV64ThreadContext.java)：严格对应 Linux `<asm/ptrace.h>` 的 `R0 (PC)`、`R1 (ra)`、`R2 (sp)`、`R8 (fp/s0)`、`R23 (esp/s7)`、`R24 (bcp/s8)`、`R27 (heapbase/s11)`、`R28 (thread/t3)`。
* **RISC-V 64 栈帧布局与 `sender` 展开**（[`RISCV64Frame.java`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/agent/src/share/classes/sun/jvm/hotspot/runtime/riscv64/RISCV64Frame.java)）：
  * HotSpot RISC-V 64 栈帧的统一鏈表布局为：`fp[-1]` 保存返回地址 `ra`（Sender PC），`fp[-2]` 保存上一帧的帧指针 `sender_fp`（`LINK_OFFSET = -2`, `RETURN_ADDR_OFFSET = -1`）；
  * 解释器栈帧中，`fp[-3]` 至 `fp[-9]` 依次保存 `interpreter_frame_Mirror`、`sender_sp`、`last_sp`、`method`、`mdx`、`cache`、`locals`、`bcp`。
* **智能栈顶帧推断**（[`RISCV64CurrentFrameGuess.java`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/agent/src/share/classes/sun/jvm/hotspot/runtime/linux_riscv64/RISCV64CurrentFrameGuess.java)）：
  * 当线程在 `libc.so`（如 `pthread_cond_wait` 或 `abort`）中崩溃产生 Core Dump 时，若 `last_Java_sp` 已设置，直接从 `JavaFrameAnchor`（`last_Java_sp`、`last_Java_fp`、`last_Java_pc`）恢复栈顶 Java 帧；
  * 若线程直接在 JIT / 解释器或 C++ 辅助函数中崩溃（`last_Java_sp == NULL`），自动检查当前 `(pc, sp, fp)` 是否位于 `CodeCache` 内，或沿栈内存向高地址扫描合法的 `(pc, fp)` 组合，确保即使在无帧指针的 `libc` 叶函数中崩溃也能准确找回 Java 调用栈。
* **跨架构符号寻址修复**（[`LinuxDebuggerLocal.java:436-455`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/agent/src/share/classes/sun/jvm/hotspot/debugger/linux/LinuxDebuggerLocal.java#L436-L455)）：
  * 修复了 `LinuxDebuggerLocal.lookup(String objectName, String symbol)` 在 `libsaproc.so` 返回负偏移符号地址（高位为 1 的 64 位虚拟地址，如 `0x0000004000xxxxxx` 或高地址空间）时的判定逻辑，使 Native C/C++ 帧符号（如 `JavaMain`、`os::abort`）与 Java 栈帧在 `jstack <java> <core>` 中同屏清晰呈现。

---
## 二、Phase 8B：QEMU 8.2.2 工具链升级与 C2 Wave 2 深度性能特性 Backport

### 2.1 为什么必须从 QEMU 5.2.0 升级到 QEMU 8.2.2？

在 Phase 8B 启动 RISC-V 新一代扩展指令集（Bitmanip `Zba`/`Zbb`/`Zbs`、条件置零 `Zicond`、向量扩展 `RVV 1.0`）实测时，我们遇到了一个极具代表性的工具链断代问题：

1. **Ubuntu 20.04 (`focal`) 默认附带的 `qemu-riscv64-static 5.2.0` 发布于 2020 年 12 月**：
   * 当时 RISC-V Bitmanip（`Zba`/`Zbb`/`Zbs`，2021 年 11 月冻结）和 `Zicond`（2023 年冻结）尚未正式批准，QEMU 5.2.0 的解码树中完全不存在这些指令编码，遇到 `sh1add`、`czero.eqz`、`roriw`、`rev8` 会直接向进程投递 `SIGILL`（Illegal Instruction）；
   * 更隐蔽的是：QEMU 5.2.0 虽然在 `AT_HWCAP` 中置位了 `'V'`（`COMPAT_HWCAP_ISA_V`），但它实现的其实是 **RVV 0.7.1 历史草案（Draft）**，而 HotSpot C2（`riscv_v.ad`）生成的是 **RVV 1.0 正式规范**指令！在 RVV 1.0 中合法的 `vsetvli` / 向量存取编码在 QEMU 5.2.0 的 `v0.7.1` 解码器下同样会触发 `SIGILL`。
2. **混合工具链升级方案（[`docker/Dockerfile:73-77`](file:///Users/wujiahua/code/riscv-port-jdk8u/docker/Dockerfile#L73-L77) & [`qemu-riscv64-wrapper.c`](file:///Users/wujiahua/code/riscv-port-jdk8u/docker/bin/qemu-riscv64-wrapper.c)）**：
   * 保持 Ubuntu 20.04 基础编译环境（确保 GCC 9 对 OpenJDK 8u C++98 源码的零警告兼容与 Target `glibc 2.31` 向下兼容），同时通过 Apt Pinning 定向引入 Ubuntu 24.04 (`noble`) 的 **`qemu-user-static 1:8.2.2+ds-0ubuntu1`**；
   * 在 [`docker/bin/qemu-riscv64-wrapper.c:16-21`](file:///Users/wujiahua/code/riscv-port-jdk8u/docker/bin/qemu-riscv64-wrapper.c#L16-L21) 中默认开启全套现代 RISC-V 64 扩展硬件仿真：
     ```
     -cpu rv64,zba=true,zbb=true,zbs=true,zicond=true,v=true,vlen=256,vext_spec=v1.0
     ```
   * 升级后，`AT_HWCAP` 自动向 JVM 报告 `CPU_RV64V`（RVV 1.0 256-bit），配合 `UseZba` / `UseZbb` / `UseZbs` / `UseZicond` / `UseSHA`，使全部 Wave 1 与 Wave 2 C2 新指令在每一次 `jtreg` 测试中得到 100% 真实指令级锤炼。

### 2.2 Wave 2.1：CodeCache Trampoline Stub 共享去重（`JDK-8280152`）

在 RISC-V 64 架构中，直接跳转指令 `jal` 的寻址范围仅为 $\pm 1\text{MB}$，而 `auipc + jalr` 为 $\pm 2\text{GB}$。为了支持编译代码（`nmethod`）在运行时动态修补调用目标（如未解析的静态调用、内联缓存 IC 虚调用或远距离调用），C2/C1 为每个 Java 调用点在 `nmethod` 尾部的 Stub 区生成一个 16~24 字节的 **Trampoline Stub**（`auipc t0, 0; ld t0, offset(t0); jalr zero, t0, 0; .dword target_addr`）。

* **优化前痛点**：如果同一个编译方法内有 20 处调用同一个目标方法（例如高频调用 `StringBuilder.append` 或日志函数），或者有多个 `StaticCallStub` 指向解释器入口，旧实现会机械地生成 20 个完全相同的 Trampoline Stub，严重浪费 `CodeCache` 容量并污染 L1 I-Cache。
* **核心实现**：
  1. 在 [`codeBuffer.hpp:518-555`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/asm/codeBuffer.hpp#L518-L555) 与 [`codeBuffer.cpp:1015-1071`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/asm/codeBuffer.cpp#L1015-L1071) 中引入 `_shared_trampoline_requests` 与 `_shared_stub_to_interp_requests` 延迟共享队列；
  2. 在 [`macroAssembler_riscv.cpp:695-755`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp#L695-L755) 的 `trampoline_call` 与 `emit_static_call_stub` 中，当处于 C2 `PhaseOutput` 或 C1 编译阶段时，将相同目标地址 `entry.target()` 或相同 `method` 的调用点注册到共享请求列表；
  3. 在 [`output.cpp:1505-1515`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/output.cpp#L1505-L1515)（C2）与 [`c1_Compilation.cpp:315-325`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/c1/c1_Compilation.cpp#L315-L325)（C1）的 Stub 最终发射阶段统一遍历去重表：同一个目标地址在单个 `nmethod` 内仅发射唯一一个共享 Trampoline，并将所有关联调用点的 `trampoline_stub_Relocation` 绑定到该共享 Stub。

### 2.3 Wave 2.2：`Zicond` 无分支条件移动 + `Zba` / `Zbb` / `Zbs` 宏汇编强化

1. **`Zicond`（Integer Conditional Operations，`czero.eqz` / `czero.nez`）**：
   * 在 [`macroAssembler_riscv.cpp:4906-5016`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp#L4906-L5016) 中实现 `cmov_cmp_fp_zicond`、`cmov_zicond` 与 `enc_cmove`：
     * 当 `UseZicond` 开启时，在 [`vm_version_riscv.cpp:115-118`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/vm_version_riscv.cpp#L115-L118) 中自动将 C2 `ConditionalMoveLimit` 从 `0` 提升至 `3`，允许 C2 将短 `if-else` 菱形控制流转化为无分支 `CMoveI/L/P/N` 节点；
     * 原本需要 `beq + mv`（含分支预测失败惩罚）的条件移动，现在被转化为 `czero.eqz` + `czero.nez` + `or` 纯算术流水线指令（当其中一侧操作数为 0 时仅需单条 `czero.*` 指令！）。
   * 在 [`macroAssembler_riscv.cpp:1360-1410`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp#L1360-L1410) 的 `encode_heap_oop` 与 `decode_heap_oop` 中，当 `UseZicond` 启用且存在非零 `Universe::narrow_oop_base()` 时，使用 `sub + srli + czero.eqz`（编码）与 `slli + add + czero.eqz`（解码）完全消除每次窄指针读写时的 `beqz` 分支跳转！
2. **`Zba` / `Zbb` / `Zbs` 宏汇编全面升级**（[`macroAssembler_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp)）：
   * **`Zba`**：`shift_left_add`（[`macroAssembler_riscv.cpp:1322-1350`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp#L1322-L1350)）当移位量为 1、2、3 且 `UseZba` 开启时，直接发射单周期 `sh1add`、`sh2add`、`sh3add`；`zero_extend` 对 32 位无符号扩展加移位融合为 `slli.uw`。
   * **`Zbb`**：`zero_extend` 8/16 位零扩展使用 `zext.h` / `andi`，`sign_extend` 8/16 位符号扩展使用单条 `sext.b` / `sext.h`；UTF-16 `string_indexof_char` 与 `encode_iso_array` 使用 `orc.b` / `ctz` 加速字级并行字符扫描。
   * **`Zbs`**：当 64 位立即数掩码满足单比特置位/清零/翻转模式时，自动采用 `bseti`、`bclri`、`binvi`、`bexti` 替代多指令常量加载。

### 2.4 Wave 2.3：SHA-1 / SHA-256 / SHA-512 单块与多块 C2 Intrinsics

在 [`stubGenerator_riscv.cpp:2700-3175`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp#L2700-L3175) 中实现了完整的密码学哈希加速 Stub，并在 [`vm_version_riscv.cpp:89-115`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/vm_version_riscv.cpp#L89-L115) 默认激活：

| Intrinsic 名称 | 目标 Java 方法 | Stub 生成函数 | 核心微架构加速机制 |
| :--- | :--- | :--- | :--- |
| `_sha_implCompress` / `MB` | `sun.security.provider.SHA.implCompress` | [`generate_sha1_implCompress`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp#L2702-L2860) | 16 槽环形寄存器消息调度表（`w0..w15` 全驻留 GPR），`UseZbb` 下使用 `rev8 + srli` 字节序翻转与 `rolw` 循环左移、`andn` 布尔混合，彻底消除 80 Word 栈内存读写 |
| `_sha2_implCompress` / `MB` | `sun.security.provider.SHA2.implCompress` | [`generate_sha256_implCompress`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp#L2862-L2992) | 64 轮 $\Sigma_0, \Sigma_1, \sigma_0, \sigma_1, \text{Ch}, \text{Maj}$ 全面利用 `Zbb` 的 `roriw`（32 位立即数循环右移）与 `andn`，较标准 RV64I 减少约 45% 算术指令 |
| `_sha5_implCompress` / `MB` | `sun.security.provider.SHA5.implCompress` | [`generate_sha512_implCompress`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp#L2994-L3168) | 80 轮 64 位状态寄存器（`a..h` 全驻留 `x18..x25`）与 `Zbb` `rev8`（单指令 64 位大端加载转换）、`rori`（64 位立即数循环右移）深度结合 |

### 2.5 Wave 2.4（第一阶段）：`UseRVV` / `CPU_RV64V` 硬件自动探测与 RVV 1.0 汇编器基座

* 在 [`os_linux_riscv.cpp:585-635`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/os_cpu/linux_riscv/vm/os_linux_riscv.cpp#L585-L635) 中同时通过 Linux `getauxval(AT_HWCAP)`（检测 `COMPAT_HWCAP_ISA_V = 1 << ('V' - 'A')`）与 `riscv_hwprobe` 系统调用（检测 `RISCV_HWPROBE_IMA_V`、`ZBA`、`ZBB`、`ZBS`、`ZICOND`）探测硬件向量与位操作能力；
* 当检测到 `CPU_RV64V` 时自动启用 `UseRVV = true`，配合 [`assembler_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/assembler_riscv.hpp) 中完整的 RVV 1.0 指令编码器与 [`superword.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/superword.cpp) 的 `SWPointer` 溢出修复 / `AlignVector` 支持，为下一阶段接入独立 `riscv_v.ad` C2 向量寄存器分配与 SuperWord 规则打下坚实基座。

---

## 三、Phase 8 实战捕获的五大高价值底层 Bug 深度复盘（Root-Cause Post-Mortems）

在 Phase 8A（JFR 434 项高并发采样测试）与 Phase 8B（升级 QEMU 8.2.2 激活 `Zba`/`Zbb`/`Zbs`/`Zicond`/`RVV 1.0`/`SHA` 后的全量 `jtreg` 测试）中，我们一共捕获并根治了 **5 个极高价值的底层 Bug**。以下保留完整技术推演、汇编反例与修复细节。

---

### 3.1 【高价值 Bug #1】`JDK-8339154`：非 4GB 对齐 `HeapBasedCompressedOops` 下 C2 `storeImmN0` 误写 8 字节 `xheapbase` 导致内存腐败与 GC/JFR 崩溃

* **发现场景**：Phase 8A.2 运行 `jdk/test/jdk/jfr/event/oldobject/TestCMS.java` 与 `TestMetadataRetention.java` 时，JVM 偶发在 GC 标记或对象字段读取时因非法对象指针（如 `0x0000000080c00000` 解码后变成越界地址）触发 `SIGSEGV`。
* **触发条件**：
  1. 启用压缩普通对象指针（`+UseCompressedOops`）；
  2. Java 堆基址进入 **HeapBasedCompressedOops** 模式（堆最高地址 $> 4\text{GB}$，因此 `Universe::narrow_oop_base() != NULL`），**且 `narrow_oop_base` 不是 4GB（`0x100000000`）的整数倍**（即 `(uint32_t)(uintptr_t)Universe::narrow_oop_base() != 0`，例如 `xheapbase = 0x0000000580c00000`）；
  3. C2 编译包含向对象引用字段写入 `null`（`StoreN` 源操作数为常数 `immN0`）的 Java 方法。
* **根因深度剖析**：
  查看修复前的 [`riscv.ad:4195-4212`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv.ad#L4195-L4212) 中 `storeImmN0` 规则：
  ```cpp
  // 【修复前错误代码】
  instruct storeImmN0(memory4 mem, immN0 zero)
  %{
    match(Set mem (StoreN mem zero));
    ins_cost(MEMORY_REF_COST);
    format %{ "sw\tzero, $mem\t# compressed ptr" %}
    ins_encode %{
      __ sd(xheapbase, as_Register($mem$$base), $mem$$disp);
    %}
    ins_pipe(istore_mem);
  %}
  ```
  这段代码同时犯下了**两个致命的体系结构错误**：
  1. **错误一（混淆了“未压缩的 HeapBase 寄存器”与“编码后的 `narrowOop` 零值”）**：
     * 在 HotSpot 的 CompressedOops 规范中，无论 `Universe::narrow_oop_base()` 是多少，**`NULL` 引用编码为 32 位 `narrowOop` 后的二进制值永远是 `0x00000000`（`zr` 寄存器）**！
     * 原作者错误地以为“向压缩引用字段存 `null` 应该存 `xheapbase`”。当 `xheapbase` 恰好是 4GB 对齐（如 `0x0000000800000000`）且使用 32 位存储时，`xheapbase` 的低 32 位碰巧是 `0`，掩盖了 Bug；但一旦 OS 分配的堆基址不是 4GB 对齐（如 `xheapbase = 0x0000000580c00000`），写入字段的值就变成了 `0x80c00000`（一个非零的伪造 `narrowOop`）！后续读取或 GC 扫描该字段时，将其解码为 `(0x80c00000 << 3) + xheapbase`，直接指向未映射的野生内存并崩溃！
  2. **错误二（在 4 字节 `StoreN` 中使用了 8 字节的 `sd` 指令）**：
     * 压缩引用字段（`narrowOop`）在 Java 对象实例或数组中仅占 **4 字节（32-bit）**。
     * `__ sd(xheapbase, ...)` 却向目标偏移写入了 **8 字节（64-bit）**！这不仅在偏移非 8 字节对齐时触发非对齐写，更会**直接踩坏（Overwrite）紧邻该字段之后的下一个 4 字节字段（如相邻的 `int`、`float` 或另一个 `narrowOop` 字段）**！
* **修复方案（[`riscv.ad:4195-4212`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv.ad#L4195-L4212)）**：
  将 `__ sd(xheapbase, ...)` 修正为 32 位零寄存器写入 `__ sw(zr, ...)`（对应上游 OpenJDK 21+ 的 `JDK-8339154`）：
  ```cpp
  // 【修复后正确代码】
  instruct storeImmN0(memory4 mem, immN0 zero)
  %{
    match(Set mem (StoreN mem zero));
    ins_cost(MEMORY_REF_COST);
    format %{ "sw\tzero, $mem\t# compressed ptr" %}
    ins_encode %{
      __ sw(zr, as_Register($mem$$base), $mem$$disp);
    %}
    ins_pipe(istore_mem);
  %}
  ```

---

### 3.2 【高价值 Bug #2】RISC-V `Zicond` 扩展 `MacroAssembler::enc_cmove` 中 `czero.eqz` / `czero.nez` 极性反转导致 C2 `CMove` 条件颠倒

* **发现场景**：将容器内 QEMU 升级至 8.2.2 并开启 `-cpu rv64,...,zicond=true` 后，C2 自动激活 `+UseZicond`（`ConditionalMoveLimit = 3`），首次运行 `TestSHA` 与条件移动测试时立即捕获计算结果错误。
* **根因深度剖析**：
  查阅 RISC-V `Zicond`（Integer Conditional Operations v1.0）架构手册：
  * `czero.eqz rd, rs1, rs2`：$\text{rd} = (\text{rs2} == 0) \ ? \ 0 : \text{rs1}$（即：**当条件寄存器 `rs2` 为 0 时将结果清零**，当 `rs2 != 0` 时保留 `rs1`）；
  * `czero.nez rd, rs1, rs2`：$\text{rd} = (\text{rs2} \neq 0) \ ? \ 0 : \text{rs1}$（即：**当条件寄存器 `rs2` 非 0 时将结果清零**，当 `rs2 == 0` 时保留 `rs1`）。
  
  现在考察 [`macroAssembler_riscv.cpp:4929-4939`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp#L4929-L4939) 中的 `cmov_zicond(Register dst, Register src1, Register src2, Register tmp, bool move_on_zero)`，其语义契约为：
  * 当 `move_on_zero == true` 时：若条件 `tmp == 0`，应选择 `src1`（即 $\text{dst} = (\text{tmp} == 0) \ ? \ \text{src1} : \text{src2}$）；
  * 当 `move_on_zero == false` 时：若条件 `tmp != 0`，应选择 `src1`（即 $\text{dst} = (\text{tmp} \neq 0) \ ? \ \text{src1} : \text{src2}$）。

  为了在 `tmp == 0` 时保留 `src1` 并清零 `src2`：
  * 对 `src1` 必须使用 **`czero.nez`**（当 `tmp != 0` 时把 `src1` 清零，当 `tmp == 0` 时保留 `src1`）！
  * 对 `src2` 必须使用 **`czero.eqz`**（当 `tmp == 0` 时把 `src2` 清零，当 `tmp != 0` 时保留 `src2`）！
  * 随后通过 `or(dst, dst, tmp)` 合并两路结果。

  由于人类直觉极易把“`move_on_zero`（在 0 时移动 `src1`）”误写成“对 `src1` 调 `czero.eqz`”，修复前的代码把 `czero_eqz` 和 `czero_nez` 写反了，导致所有经由 `Zicond` 编译的 `CMove` 节点真假分支彻底反转！
* **真值表验证与修复代码（[`macroAssembler_riscv.cpp:4927-4940`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp#L4927-L4940)）**：
  ```cpp
  void MacroAssembler::cmov_zicond(Register dst, Register src1, Register src2,
                                   Register tmp, bool move_on_zero) {
    assert(UseZicond, "Zicond must be enabled");
    assert_different_registers(dst, src2, tmp);
    assert_different_registers(src1, tmp);
    if (move_on_zero) {
      // Want: tmp == 0 ? src1 : src2
      // czero.nez(dst, src1, tmp) -> tmp == 0 ? src1 : 0
      // czero.eqz(tmp, src2, tmp) -> tmp == 0 ? 0    : src2
      czero_nez(dst, src1, tmp);
      czero_eqz(tmp, src2, tmp);
    } else {
      // Want: tmp != 0 ? src1 : src2
      // czero.eqz(dst, src1, tmp) -> tmp != 0 ? src1 : 0
      // czero.nez(tmp, src2, tmp) -> tmp != 0 ? 0    : src2
      czero_eqz(dst, src1, tmp);
      czero_nez(tmp, src2, tmp);
    }
    orr(dst, dst, tmp);
  }
  ```

---

### 3.3 【高价值 Bug #3】`generate_sha1_implCompress` 多块（Multi-Block）入口覆盖 `c_rarg0` (`buf`) 导致 `SIGSEGV`

* **发现场景**：运行 `TestSHA` / `TestSHA1MultiBlockIntrinsics` 时，单块 `_sha_implCompress` 通过，而多块 `_digestBase_implCompressMB` 触发 `SIGSEGV`（访问地址 `0x0000000000000040`）。
* **根因深度剖析**：
  HotSpot 多块 SHA Stub 的 C2 调用约定为：
  * `c_rarg0` (`x10`)：`byte[] buf` 首元素地址；
  * `c_rarg1` (`x11`)：`int[] state` 地址；
  * `c_rarg2` (`x12`)：`int ofs`（当前偏移）；
  * `c_rarg3` (`x13`)：`int limit`（结束偏移）；
  * 返回值（`x10` / `c_rarg0`）：更新后的 `ofs`。

  在修复前的 [`stubGenerator_riscv.cpp:2715-2723`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp#L2715-L2723) 中，每处理完一个 64 字节块后跳回循环头：
  ```cpp
  // 【修复前错误代码】
  if (multi_block) {
    __ addi(buf, buf, 64);
    __ addi(offset, offset, 64);
    __ mv(c_rarg0, offset);          // <-- 致命错误！c_rarg0 就是 buf (x10)！
    __ bgt(offset, limit, L_done);
    __ j(L_loop);
  }
  ```
  注意 `Register buf = c_rarg0`（二者都是 `x10`）！在判断是否结束循环 `bgt(offset, limit, L_done)` **之前** 就执行 `__ mv(c_rarg0, offset)`，会在还有后续块需要处理（`offset <= limit`）时，把 `buf` 指针（`x10`）覆盖成了整数偏移量 `offset`（`64 = 0x40`）！下一轮循环执行 `lwu(w0, Address(buf, 0))` 时直接解引用虚拟地址 `0x40` 崩溃！
* **修复方案（[`stubGenerator_riscv.cpp:2842-2851`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp#L2842-L2851)）**：
  仅在 `offset <= limit` 继续循环时跳回 `L_loop`，而在循环退出（`offset > limit`）之后、函数返回前才执行 `__ mv(c_rarg0, offset)` 设置返回值。

---

### 3.4 【高价值 Bug #4】`generate_sha512_implCompress` 第 60 轮常数 `K512[60]` 字节笔误

* **发现场景**：运行 `TestSHA512Intrinsics` 时，SHA-512 计算结果与解释器基准摘要不一致。
* **根因深度剖析**：
  检查 [`stubGenerator_riscv.cpp:3012`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp#L3012) 的 FIPS 180-4 SHA-512 64 位轮常数表 `K512[80]`：
  * 索引 `60` 的标准常数为 $\lfloor 2^{64} \cdot \sqrt[3]{311} \rfloor = \text{0x90befffa23631e28}$，原表误写为 `0x90befffa23631228ULL`（倒数第 4 个十六进制位 `e` 误写为 `2`）。
* **修复方案**：将 `K512[60]` 修正为 `0x90befffa23631e28ULL`，SHA-384 / SHA-512 单块与多块哈希校验 100% 吻合。

---

### 3.5 【高价值 Bug #5】RISC-V 64 SHA CLI 标志联动与 `jtreg` `IntrinsicPredicates` 架构白名单同步

* **发现场景**：`hotspot/test/compiler` 531 项全量回归中，`compiler/intrinsics/sha/cli/*`（4 项）与 `compiler/intrinsics/sha/sanity/*`（6 项）共 10 项测试报错。
* **根因与修复**：
  1. 在 [`vm_version_riscv.cpp:102-104`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/vm_version_riscv.cpp#L102-L104) 中补充了当用户显式禁用全部子开关（`-XX:-UseSHA1Intrinsics -XX:-UseSHA256Intrinsics -XX:-UseSHA512Intrinsics`）时自动将主开关 `UseSHA` 置为 `false` 的联动逻辑：
     ```cpp
     if (!(UseSHA1Intrinsics || UseSHA256Intrinsics || UseSHA512Intrinsics)) {
       FLAG_SET_DEFAULT(UseSHA, false);
     }
     ```
  2. 在 `jtreg` 测试库 [`IntrinsicPredicates.java:61-88`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/test/compiler/testlibrary/sha/predicate/IntrinsicPredicates.java#L61-L88)、[`SHAOptionsBase.java:98`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/test/compiler/intrinsics/sha/cli/SHAOptionsBase.java#L98)、[`GenericTestCaseForOtherCPU.java:38`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/test/compiler/intrinsics/sha/cli/testcases/GenericTestCaseForOtherCPU.java#L38) 与 [`GenericTestCaseForSupportedAArch64CPU.java:33`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/test/compiler/intrinsics/sha/cli/testcases/GenericTestCaseForSupportedAArch64CPU.java#L33) 中注册 `riscv64`，使全部 15 项 SHA 专项测试（100% Passed）与 `hotspot/test/compiler` 全集（531 / 531 Passed）全量通过。

---

## 四、Phase 8 全量验证成绩单汇总

| 测试套件 / 领域 | 硬件仿真配置（QEMU 8.2.2） | 测试用例数 | 通过率 |
| :--- | :--- | :---: | :---: |
| **Phase 8A.1：在线 Attach 与诊断工具集** (`jstack`/`jmap`/`jcmd`/`jinfo`/`jstat`/`jps`/`attach`) | `rv64gc + Zba/Zbb/Zbs/Zicond/RVV 1.0` | 35 | **35 / 35 (100%)** |
| **Phase 8A.2：JFR 全集** (`jdk/test/jdk/jfr`) | `rv64gc + Zba/Zbb/Zbs/Zicond/RVV 1.0` | 434 | **434 / 434 (100%)** |
| **Phase 8A.3：Serviceability Agent 离线 Core Dump 诊断** (`libsaproc.so` + `sa-jdi.jar`) | `rv64gc + ELF EM_RISCV (243)` | 6 | **6 / 6 (100%)** |
| **Phase 8B：`hotspot/test` 全集** (`sanity` + `runtime` + `gc` + `serviceability` + `testlibrary_tests` + `compiler`) | `rv64,zba=true,zbb=true,zbs=true,zicond=true,v=true,vlen=256,vext_spec=v1.0` | 820 | **820 / 820 (100%)** |
