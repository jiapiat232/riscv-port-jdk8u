# OpenJDK 8u RISC-V Port 全周期任务总看板（Master Task Board）

> **看板说明**：  
> 本看板收录从 Phase 0 到 Phase 6 全周期所有大阶段的细粒度冲刺任务卡片（Sprint Cards）、责任模块、源文件归属与验收 Checklist。  
> 供人类开发者与 AI Coding Agent 查阅当前进展与后续各阶段的具体实施路径。

---

## 一、全局阶段进度矩阵（Master Overview）

| 阶段编号 | 阶段名称 | 状态 | 交付核心 | 验收关键指标 |
| :--- | :--- | :---: | :--- | :--- |
| **Phase 0** | 构建系统与 Docker 交叉编译闭环 | **`[x] 100% 已完成`** | 容器环境、三级网络路由、Autoconf/Makefiles | 生成 Makefile，精准进入源码依赖 |
| **Phase 1** | 底层汇编器、寄存器与 OS/CPU 粘合 | **`[x] 100% 已完成`** | RV64GC 指令发射、寄存器系统、AMO/OrderAccess、Linux 信号 | `./docker/make.sh hotspot` 编译通过汇编与 OS 层 |
| **Phase 2** | 模板解释器、锁机制、GC 屏障与 Safepoint 基座加固 | **`[x] 100% 已完成`** | 200+ 字节码模板、偏向锁/轻量级锁、四大 GC 解释器屏障、全局安全点与栈回溯 | `-Xint` 下四大 GC 跑通 `ComprehensiveTest` 与 RISC-V `javac` 自举编译 |
| **Phase 3** | C1 客户端编译器与 C1 级 GC 屏障 | **`[x] 100% 已完成`** | C1 线性扫描寄存器分配、LIR 汇编、C1 GC 写屏障与 Runtime1 桩 | 开启 `-XX:TieredStopAtLevel=1` 及 `-Xcomp` 在四大 GC 下跑通 `ComprehensiveTest` |
| **Phase 4** | 四大 GC（Serial/Parallel/CMS/G1）写屏障集成 | **`[x] 100% 已完成`** | CMS store-check 屏障、G1 SATB 预写屏障、跨 Region 脏卡队列、C2 `StoreCM` | 解释器、Stubs、C1 与 C2 均已 100% 跑通四大 GC 及 `javac` 自举编译 |
| **Phase 5** | C2 服务端编译器 DAG 五层攻坚与 `riscv64.ad` | **`[x] 100% 已完成`** | Layer 0 Runtime Blobs、Layer 1 C2 Masm、Layer 2~3 `riscv64.ad`、Layer 4 四大 GC 验收 | 开启纯 C2（`-XX:-TieredCompilation`）与完整分层编译（Tier 0~4）100% 跑通四大 GC 与 `javac` |
| **Phase 6** | 三构建级别（`slowdebug`/`fastdebug`/`release`）全量 `jtreg` 测试加固 | **`[x] 100% 已完成`** | `jniFastGetField`、CDS 虚表跳板、`childproc.c` `closeDescriptors` 异步信号安全 | `slowdebug` (792/792) + `fastdebug` (935/935) + `release` (1,099/1,099) 100% 通过 |
| **Phase 7** | 上游（JDK 19 / Mainline）C2 优化与核心设施 Backport | **`[x] 100% 已完成 (Commit b2f36f20bf)`** | Zba/Zbb/Zbs/Zicond (`riscv_b.ad`)、RVWMO 屏障消除、C2 `opto/` 算子与 EA、UTF-16 `String`/`BigInteger`/`CRC32` 内联 | `release` (1,846/1,846) + `fastdebug` (439/439) 100% 通过 |
| **Phase 8** | 全栈可观测性（JFR / SA Core Dump）+ QEMU 8.2.2 升级与 C2 Wave 2 深度优化 | **`[x] 100% 已完成`** | 在线诊断工具、JFR 全集、RISC-V 64 SA (`libsaproc.so` + `sa-jdi.jar`)、Trampoline 去重、`Zicond` 无分支、SHA-1/256/512、RVV 1.0 | 诊断 (35/35) + JFR (434/434) + SA Core (6/6) + QEMU 8.2.2 下 `hotspot/test` 全集 (820/820) + `jdk/test` 核心集 (59/59) 100% 通过 |
| **Phase 9** | C2 现代编译器特性大满贯收官（RVV 1.0 `riscv_v.ad` + JDK 23/25 `MergeStores` + Vector Crypto） | **`[x] 100% 已完成 (Commit 51a66d6c83, 3de9df44fd)`** | `VectorRegister` (`v0..v31`)、[`riscv_v.ad`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv_v.ad) SuperWord 向量化、JDK 23/25 `MergeStores`、RVV `AES`/`CBC`/`GHASH`、RVV+`Zvbc` `CRC32`、RVV `String`/`Array` 内联 | `fastdebug` & `release` 双构建零报错通过，`TestAESMain` + `TestMergeStores` + 9 项 SuperWord 向量化测试 + `Phase95Verify` 100% 全绿通过 |
| **Phase 10** | 现代 C++17 基座升级 + C2 SLP `VTransform` 重构 + G1 JEP 475/522 + AppCDS | **`[~] 推进中（10.1 C++17 升级已完成）`** | 10.1 `-std=gnu++17 -fno-sized-deallocation` 升级（已完成）；10.2 C2 SuperWord `VLoop`/`VPointer`/`VTransform`（`VPlan` 架构）；10.3 G1 JEP 475 & JEP 522；10.4 JDK 8u AppCDS | 保持 `STATIC_CXX=true` 与 `GLIBC_2.27` 最低基线零新增外部依赖，全量回归通过 |

---

## 二、【Phase 0】构建系统与 Docker 交叉编译闭环（已完成 100%）

* **阶段定位**：基础设施建设与构建系统拓扑识别
* **阶段状态**：`[x] 已完成并提交 (Commit b1673ad192, e6d1cd467d)`

### 【Sprint Card 0.1】Docker 容器化交叉开发环境
* **责任模块**：`docker/`
* **状态**：`[x] 已完成`
* **对应文件**：[`docker/Dockerfile`](file:///Users/wujiahua/code/riscv-port-jdk8u/docker/Dockerfile), [`docker/shell.sh`](file:///Users/wujiahua/code/riscv-port-jdk8u/docker/shell.sh)
* **Checklist**：
  - [x] 基于 Ubuntu 20.04（Glibc 2.31 基线）搭建多架构交叉编译容器；
  - [x] 安装 `gcc-riscv64-linux-gnu` (GCC 9.4) 与目标架构运行库；
  - [x] 集成宿主 Bootstrap JDK 8 (`openjdk-8-jdk-headless`)。

### 【Sprint Card 0.2】三级智能网络路由穿透
* **责任模块**：`docker/`
* **状态**：`[x] 已完成`
* **对应文件**：[`docker/build-image.sh`](file:///Users/wujiahua/code/riscv-port-jdk8u/docker/build-image.sh)
* **Checklist**：
  - [x] Tier 1：探测 Ubuntu 官方源直连状态；
  - [x] Tier 2：自动嗅探 Mac 本地 Clash Verge 7897 / 7890 端口并穿透映射；
  - [x] Tier 3：无代理时自动平滑回退至中科大 USTC 镜像源；
  - [x] apt-get 增加 `-o Acquire::Retries=5` 抵御代理偶发 502。

### 【Sprint Card 0.3】Autoconf 平台探测与顶层配置生成
* **责任模块**：`common/autoconf/`
* **状态**：`[x] 已完成`
* **对应文件**：[`common/autoconf/platform.m4`](file:///Users/wujiahua/code/riscv-port-jdk8u/common/autoconf/platform.m4), [`common/autoconf/build-aux/config.sub`](file:///Users/wujiahua/code/riscv-port-jdk8u/common/autoconf/build-aux/config.sub), [`common/autoconf/generated-configure.sh`](file:///Users/wujiahua/code/riscv-port-jdk8u/common/autoconf/generated-configure.sh)
* **Checklist**：
  - [x] `config.sub` 支持 `riscv64-*` 三元组识别；
  - [x] `platform.m4` 增加 `riscv64` 目标 CPU 架构判定；
  - [x] 生成一致的 `generated-configure.sh`。

### 【Sprint Card 0.4】HotSpot Linux 构建系统 Makefile 适配
* **责任模块**：`hotspot/make/`
* **状态**：`[x] 已完成`
* **对应文件**：[`hotspot/make/defs.make`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/make/defs.make), [`hotspot/make/linux/makefiles/defs.make`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/make/linux/makefiles/defs.make), [`hotspot/make/linux/platform_riscv64`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/make/linux/platform_riscv64), [`hotspot/make/linux/makefiles/riscv.make`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/make/linux/makefiles/riscv.make)
* **Checklist**：
  - [x] 注册 `riscv` 与 `riscv64` 至 `SRCARCH`、`BUILDARCH` 与 `LIBARCH`；
  - [x] 创建 `platform_riscv64` 平台描述与 `riscv.make` 编译参数。

### 【Sprint Card 0.5】QEMU 用户态仿真与 GDB Multiarch 调试流水线
* **责任模块**：`docker/`
* **状态**：`[x] 已完成`
* **对应文件**：[`docker/configure.sh`](file:///Users/wujiahua/code/riscv-port-jdk8u/docker/configure.sh), [`docker/make.sh`](file:///Users/wujiahua/code/riscv-port-jdk8u/docker/make.sh), [`docker/qemu-java.sh`](file:///Users/wujiahua/code/riscv-port-jdk8u/docker/qemu-java.sh), [`docker/qemu-gdb.sh`](file:///Users/wujiahua/code/riscv-port-jdk8u/docker/qemu-gdb.sh)
* **Checklist**：
  - [x] 验证 `./docker/configure.sh slowdebug` 100% 成功；
  - [x] 验证 `./docker/make.sh hotspot` 能正常触发编译并精准停在汇编源码缺失阶段；
  - [x] 建立 QEMU GDBServer 端口 1234 远程附加调试通道。

---

## 三、【Phase 1】底层汇编器、寄存器与 OS/CPU 粘合（已完成 100%）

* **阶段定位**：HotSpot RISC-V 硬件机器码发射底座与操作系统底层线程粘合层
* **阶段状态**：`[x] 100% 已完成`

### 【Sprint Card 1.1】CPU 寄存器系统（Register System）
* **责任模块**：`hotspot/src/cpu/riscv/vm/`
* **状态**：`[x] 已完成`
* **对应源码清单**：
  * [`hotspot/src/cpu/riscv/vm/register_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/register_riscv.hpp)
  * [`hotspot/src/cpu/riscv/vm/register_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/register_riscv.cpp)
  * [`hotspot/src/cpu/riscv/vm/register_definitions_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/register_definitions_riscv.cpp)
  * [`hotspot/src/cpu/riscv/vm/registerMap_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/registerMap_riscv.hpp)
  * [`hotspot/src/cpu/riscv/vm/vmreg_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/vmreg_riscv.hpp)
  * [`hotspot/src/cpu/riscv/vm/vmreg_riscv.inline.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/vmreg_riscv.inline.hpp)
  * [`hotspot/src/cpu/riscv/vm/vmreg_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/vmreg_riscv.cpp)
* **核心验收 Checklist**：
  - [x] 严格参照 AArch64（JDK 8）类签名，建立 `Register` 与 `FloatRegister` 的封装与枚举；
  - [x] 完整收录 32 个 64 位通用整数寄存器（`x0~x31`）及其 ABI 别名（`zero`, `ra`, `sp`, `gp`, `tp`, `t0~t6`, `s0~s11`, `a0~a7`）；
  - [x] 完整收录 32 个 64 位浮点寄存器（`f0~f31`）及其 ABI 别名（`ft0~ft11`, `fs0~fs11`, `fa0~fa7`）；
  - [x] 绑定 HotSpot 专用保留寄存器（与官方 OpenJDK RISC-V 上游规范对齐）：
    - `x23`（`s7` / `xthread` / `rthread`）固定分配给当前 `JavaThread*`；
    - `x27`（`s11` / `xheapbase` / `rheapbase`）固定分配给压缩指针基址 `narrow_oop_base`；
    - `x20~x22`, `x24~x26`, `x31` 分配给解释器专属寄存器（`esp`, `xdispatch`, `xbcp`, `xlocals`, `xmonitors`, `xcpool`, `xmethod`）；
  - [x] 实现 `Register::name()`、`FloatRegister::name()` 与 `VMRegImpl::set_regName()` 调试打印机制；
  - [x] 在共享头文件 `register.hpp`, `vmreg.hpp`, `registerMap.hpp` 注册 `TARGET_ARCH_riscv`。

### 【Sprint Card 1.2】OS/CPU 平台原子操作与内存屏障（Atomic & OrderAccess）
* **责任模块**：`hotspot/src/os_cpu/linux_riscv/vm/`
* **状态**：`[x] 已完成`
* **对应源码清单**：
  * [`hotspot/src/os_cpu/linux_riscv/vm/orderAccess_linux_riscv.inline.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/os_cpu/linux_riscv/vm/orderAccess_linux_riscv.inline.hpp)
  * [`hotspot/src/os_cpu/linux_riscv/vm/atomic_linux_riscv.inline.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/os_cpu/linux_riscv/vm/atomic_linux_riscv.inline.hpp)
  * [`hotspot/src/os_cpu/linux_riscv/vm/bytes_linux_riscv.inline.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/os_cpu/linux_riscv/vm/bytes_linux_riscv.inline.hpp)
  * [`hotspot/src/cpu/riscv/vm/bytes_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/bytes_riscv.hpp)
  * [`hotspot/src/os_cpu/linux_riscv/vm/copy_linux_riscv.inline.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/os_cpu/linux_riscv/vm/copy_linux_riscv.inline.hpp)
  * [`hotspot/src/cpu/riscv/vm/copy_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/copy_riscv.hpp)
  * [`hotspot/src/os_cpu/linux_riscv/vm/prefetch_linux_riscv.inline.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/os_cpu/linux_riscv/vm/prefetch_linux_riscv.inline.hpp)
* **核心验收 Checklist**：
  - [x] **严格遵循 RVWMO 规范实现 `OrderAccess`**：
    - `loadload()` / `loadstore()` / `acquire()` 映射 Acquire 屏障（`fence r, rw`）；
    - `storestore()` / `release()` 映射 Release 屏障（`fence rw, w`）；
    - `storeload()` / `fence()` 映射 Full Barrier（`fence rw, rw`）；
    - 全面适配 `load_acquire`、`release_store`、`store_fence`、`release_store_fence` 及其指针变体；
  - [x] **强制遵循 AMO 优先铁律实现 `Atomic`**：
    - `Atomic::add` 使用 RISC-V 原生单指令 AMO（`amoadd.w.aqrl` / `amoadd.d.aqrl`）；
    - `Atomic::xchg` 使用 RISC-V 原生单指令 AMO（`amoswap.w.aqrl` / `amoswap.d.aqrl`）；
    - `Atomic::cmpxchg` 采用标准双向屏障 CAS 序列（`__sync_val_compare_and_swap`）；
    - 绝不在高频原子加/交换中使用易引发活锁饥饿的 `lr`/`sc` 重试循环；
  - [x] 字节序反转（`bytes_riscv.hpp` & `bytes_linux_riscv.inline.hpp`）支持；
  - [x] 64 位机器字对齐原子内存复制（`copy_riscv.hpp` & `copy_linux_riscv.inline.hpp`）支持；
  - [x] 硬件预取桩（`prefetch_linux_riscv.inline.hpp`）支持；
  - [x] 在共享头文件 `orderAccess.inline.hpp`, `atomic.inline.hpp`, `copy.hpp`, `prefetch.inline.hpp` 及字节码处理类中挂载 RISC-V 目标。

### 【Sprint Card 1.3】Linux 操作系统与信号处理粘合（OS & Context Glue）
* **责任模块**：`hotspot/src/os_cpu/linux_riscv/vm/`
* **状态**：`[x] 已完成`
* **对应源码清单**：
  * [`hotspot/src/os_cpu/linux_riscv/vm/os_linux_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/os_cpu/linux_riscv/vm/os_linux_riscv.hpp)
  * [`hotspot/src/os_cpu/linux_riscv/vm/os_linux_riscv.inline.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/os_cpu/linux_riscv/vm/os_linux_riscv.inline.hpp)
  * [`hotspot/src/os_cpu/linux_riscv/vm/os_linux_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/os_cpu/linux_riscv/vm/os_linux_riscv.cpp)
  * [`hotspot/src/os_cpu/linux_riscv/vm/vmStructs_linux_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/os_cpu/linux_riscv/vm/vmStructs_linux_riscv.hpp)
  * [`hotspot/src/cpu/riscv/vm/vmStructs_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/vmStructs_riscv.hpp)
* **核心验收 Checklist**：
  - [x] 适配 Linux RISC-V `ucontext_t` / `sigcontext`，准确提取崩溃点 PC 指针（`uc_mcontext.__gregs[REG_PC]`）；
  - [x] 捕获 `SIGSEGV`、`SIGBUS`、`SIGILL`、`SIGFPE` 并转换为 JVM 内部异常处理（包含 SafeFetch、Stack Overflow、Implicit Null Check、Implicit DivByZero、Unsafe Access 处理）；
  - [x] 实现全局安全点轮询页（Global Safepoint Polling Page）缺页命中判断与跳转；
  - [x] 实现 `os::current_frame()` 栈回溯、`os::get_sender_for_C_frame` 与 `os::fetch_frame_from_context` 帧指针遍历；
  - [x] 实现 `SpinPause()` 与全套 `_Copy_conjoint_*` 基础内存复制函数；
  - [x] 经 Docker RISC-V 交叉编译器（GCC 9.4，`-std=gnu++98`）独立编译成合法 RISC-V ELF 目标文件（`JVM_handle_linux_signal` 全局导出）。

### 【Sprint Card 1.4】核心指令编码器与宏汇编器（Assembler & MacroAssembler）
* **责任模块**：`hotspot/src/cpu/riscv/vm/`
* **状态**：`[x] 已完成`
* **对应源码清单**：
  * [`hotspot/src/cpu/riscv/vm/assembler_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/assembler_riscv.hpp)
  * [`hotspot/src/cpu/riscv/vm/assembler_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/assembler_riscv.cpp)
  * [`hotspot/src/cpu/riscv/vm/macroAssembler_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.hpp)
  * [`hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp)
  * [`hotspot/src/cpu/riscv/vm/vm_version_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/vm_version_riscv.hpp)
  * [`hotspot/src/cpu/riscv/vm/vm_version_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/vm_version_riscv.cpp)
* **核心验收 Checklist**：
  - [x] 完整实现 RV64I/M/A/F/D 标准所有指令类型的位域编码函数（`emit_int32` / R/I/S/B/U/J）；
  - [x] 移植宏指令（`MacroAssembler`）：
    - `movptr`：支持 64 位宽指针/常量的多指令加载序列（`lui` + `addi` + `slli` 等）；
    - `call_VM`：建立标准的 C++ ABI 调用桥接；
    - `safepoint_poll`：适配 JDK 8 的基于全局页读取触发信号机制；
  - [x] CPU 特性探测器（`vm_version_riscv`）解析 Linux HWCAP 与 JVM 命令行参数联动。

### 【Sprint Card 1.5】编译排错与微型汇编发射单测（Build & TDD Unit Tests）
* **责任模块**：构建与测试验证
* **状态**：`[x] 已完成`
* **测试与验证 Checklist**（借鉴 AArch64 `aarch64-asmtest.py` 与主线 `test_assembler_riscv.cpp`）：
  - [x] **TDD 梯队 1（汇编器差分对比）**：以 GNU `riscv64-linux-gnu-as` 为 Oracle，比对 HotSpot 发射的 32 位机器码与标准机器码一致（66/66 全部通过）；
  - [x] **TDD 梯队 2（内存即时执行）**：编写 `docker/test-assembler.sh` 与 `docker/test_assembler.cpp` 在 QEMU 用户态执行并全绿通过；
  - [x] **TDD 梯队 3（多线程原子操作单测）**：多线程并发压测 `Atomic::add` 与 `cmpxchg`；
  - [x] **编译验收**：运行 `./docker/make.sh hotspot`，增量排错直到 Phase 1 所有目标文件编译通过并成功链接；
  - [x] **符号验证**：验证生成的 `libjvm.so` 中包含合法的 RISC-V ELF 符号（包含 `JNI_CreateJavaVM`, `JVM_InitProperties` 等）。

---

## 四、【Phase 2】模板解释器与运行时 Stubs（字节码跑通）

* **阶段定位**：实现纯解释器模式（`-Xint`）下的完整运行，打通 Java 字节码执行闭环
* **阶段状态**：**`[x] 100% 已完成 (Milestone 1 达成)`**

### 【Sprint Card 2.1】运行时基础 Stubs 生成器
* **责任模块**：`hotspot/src/cpu/riscv/vm/`
* **状态**：`[x] 已完成`
* **对应源码**：
  * [`hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp)
  * [`hotspot/src/cpu/riscv/vm/stubRoutines_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubRoutines_riscv.hpp)
  * [`hotspot/src/cpu/riscv/vm/stubRoutines_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubRoutines_riscv.cpp)
  * [`hotspot/src/cpu/riscv/vm/macroAssembler_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.hpp)
  * [`hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp)
* **核心验收 Checklist**：
  - [x] 实现 `call_stub`：建立 C++ 调用 Java 解释器入口的桥接栈帧（精确对齐 `entry_frame_call_wrapper_offset = -10`、`entry_frame_after_call_words = 35`、保存 C++ `xs0~xs11`、`fs0~fs11` 被调用者保存寄存器，传递参数）；
  - [x] 实现 `catch_exception_entry` 与异常分派桩（`forward_exception_entry`、`throw_exception` 运行时异常抛出桩）；
  - [x] 实现原子与安全内存复制存根（`generate_arraycopy_stubs` 支持全部 `jbyte/short/int/long/oop` 的 disjoint/conjoint 内存拷贝，对齐 `CardTableModRefBS` 写屏障）；
  - [x] 实现 SafeFetch 硬件缺页恢复桩（`SafeFetch32` 与 `SafeFetchN`）；
  - [x] 实现 `MacroAssembler::pd_patch_instruction` 分支跳转回填机制，70/70 TDD 单测全绿通过；
  - [x] 成功编译链接进 `libjvm.so`（耗时 1分05秒，0 错误 0 告警）。

### 【Sprint Card 2.2】解释器栈帧管理与方法调用 ABI
* **责任模块**：`hotspot/src/cpu/riscv/vm/`
* **状态**：`[x] 已完成`
* **对应源码清单**：
  * [`hotspot/src/cpu/riscv/vm/frame_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/frame_riscv.hpp)
  * [`hotspot/src/cpu/riscv/vm/frame_riscv.inline.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/frame_riscv.inline.hpp)
  * [`hotspot/src/cpu/riscv/vm/frame_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/frame_riscv.cpp)
  * [`hotspot/src/cpu/riscv/vm/interpreter_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/interpreter_riscv.hpp)
  * [`hotspot/src/share/vm/interpreter/interpreter.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/interpreter/interpreter.hpp)
  * [`hotspot/src/cpu/riscv/vm/interp_masm_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/interp_masm_riscv.hpp)
  * [`hotspot/src/cpu/riscv/vm/interp_masm_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/interp_masm_riscv.cpp)
  * [`hotspot/src/cpu/riscv/vm/interpreterRT_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/interpreterRT_riscv.cpp)
  * [`hotspot/src/cpu/riscv/vm/sharedRuntime_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/sharedRuntime_riscv.cpp)
* **核心验收 Checklist**：
  - [x] **建立标准 HotSpot 解释器栈帧管理机制**：
    - 在 `frame_riscv` 中实现 `sender_for_interpreter_frame`、`sender_for_entry_frame`、`sender_for_compiled_frame` 及统一栈回溯分派 `sender()`；
    - 严密对齐栈槽位偏移（`locals_offset = -8`, `bcx_offset = -9`, `initial_sp_offset = -10`, `sender_sp_offset = -3`, `last_sp_offset = -4`, `method_offset = -5`, `cache_offset = -7`）；
    - 实现栈遍历安全检测 `frame::safe_for_sender(JavaThread*)`，准确隔离 Guard 保护页、死循环与未对齐指针；
    - 实现动态反优化检查 `frame::adjust_unextended_sp()`、监控块寻址 `interpreter_frame_monitor_begin/end` 与执行结果回填 `interpreter_frame_result`；
  - [x] **实现 `InterpreterMacroAssembler` 栈顶缓存与字节码分派系统**：
    - 实现 ToS（Top of Stack Cache）压栈/弹栈（`push/pop(TosState)`、`push/pop_ptr/i/l/f/d`），支持 64 位机器字与双字对齐；
    - 实现高效字节码分派宏 `dispatch_next`、`dispatch_via`、`dispatch_base`，指令数优化至最简加载跳转；
    - 实现常量池与字节码解析宏（`get_unsigned_2_byte_index_at_bcp`、`get_cache_and_index_at_bcp`、`get_method_counters`）；
  - [x] **实现 Java / C 调用约定与运行时调用桥接桩**：
    - 遵循 RISC-V 标准 LP64D ABI 实现 `SharedRuntime::c_calling_convention` 与 `SharedRuntime::java_calling_convention`（8 个整型寄存器 `a0~a7` + 8 个浮点寄存器 `fa0~fa7`，超出部分 64 位栈对齐传递）；
    - 实现方法调用适配器桩生成（`generate_i2c2i_adapters` 中的 `i2c_entry` 与 `c2i_entry`）；
    - 实现 JNI 本地方法调用包装器生成器（`generate_native_wrapper`）与签名处理器（`SignatureHandlerGenerator`）；
    - 实现全局 Safepoint 桩（`generate_handler_blob`）、方法解析桩（`generate_resolve_blob`）、反优化桩（`generate_deopt_blob`）与罕见陷阱桩（`generate_uncommon_trap_blob`）；
  - [x] **编译链接验证通过**：
    - `./docker/make.sh hotspot` 成功编译全部 frame、interp_masm、interpreterRT 与 sharedRuntime 源码并完成 `Linking vm...`，产出 23MB 的 ELF `libjvm.so`；
    - 70/70 TDD 单测比对 GNU as 100% PASS。

### 【Sprint Card 2.3】模板解释器核心表与 200+ 字节码模板
* **责任模块**：`hotspot/src/cpu/riscv/vm/`
* **状态**：`[x] 已完成`
* **对应源码**：[`hotspot/src/cpu/riscv/vm/templateTable_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/templateTable_riscv.cpp), [`hotspot/src/cpu/riscv/vm/templateInterpreter_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/templateInterpreter_riscv.cpp)
* **核心验收 Checklist**：
  - [x] 逐一实现 200+ 个 Java 字节码指令的汇编模板（加载、存储、常量压栈、算术逻辑、分支跳转、对象创建与字段访问）；
  - [x] 实现 `invokevirtual`, `invokestatic`, `invokespecial`, `invokedynamic` 方法分派；
  - [x] 修复 `checkcast` 与 `instanceof` 中对表达式栈（`esp`）的 `push`/`pop` 维护；
  - [x] 在 `putfield` / `putstatic` 中注入规范的 Release 屏障。

### 【Sprint Card 2.4】基于全局页的安全点轮询与自重写屏障
* **责任模块**：`hotspot/src/cpu/riscv/vm/`
* **状态**：`[x] 已完成`
* **对应源码**：[`hotspot/src/cpu/riscv/vm/templateTable_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/templateTable_riscv.cpp), [`hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp)
* **核心验收 Checklist**：
  - [x] 适配 JDK 8u 单一全局安全点轮询页机制（读取 `os::get_polling_page()` 触发 SIGSEGV）；
  - [x] 在 `call_VM_leaf_base` 中强制保护 `t0` 与 `xmethod`（`t6`），杜绝 C++ ABI 覆盖；
  - [x] 修复 `remove_activation`，完整支持 `synchronized` 方法解锁与结构化锁校验；
  - [x] 补齐 `Interpreter::_remove_activation_entry` 异常栈展开例程；
  - [x] 在 `TemplateTable::patch_bytecode` 字节码自重写中强制插入数据依赖写写屏障（避免 JDK-8248219 随机崩溃）。

### 【Sprint Card 2.5】里程碑验收（Milestone 1 达成）
* **核心验收 Checklist**：
  - [x] 在 QEMU 下成功执行 `./docker/qemu-java.sh -Xint -version`（100% 成功输出版本号并以 0 退出）；
  - [x] 成功执行 `./docker/qemu-java.sh -Xint Hello` 并正确打印 `Hello, RISC-V OpenJDK 8u!`；
  - [x] 成功执行多场景压力单测 `ComprehensiveTest`（包含算术递归、嵌套 Synchronized、异常捕获展开、HashMap 集合遍历），全部 PASS！

### 【Sprint Card 2.6】底层运行时基座全方位加固（Safepoint / OopMap / 四大 GC 屏障 / 偏向锁与快速栈锁）
* **责任模块**：`hotspot/src/cpu/riscv/vm/`
* **状态**：`[x] 已完成`
* **对应源码**：
  * [`hotspot/src/cpu/riscv/vm/macroAssembler_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.hpp)
  * [`hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp)
  * [`hotspot/src/cpu/riscv/vm/interp_masm_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/interp_masm_riscv.cpp)
  * [`hotspot/src/cpu/riscv/vm/frame_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/frame_riscv.cpp)
  * [`hotspot/src/cpu/riscv/vm/sharedRuntime_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/sharedRuntime_riscv.cpp)
  * [`hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp)
  * [`hotspot/src/cpu/riscv/vm/templateInterpreter_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/templateInterpreter_riscv.cpp)
  * [`hotspot/src/cpu/riscv/vm/templateTable_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/templateTable_riscv.cpp)
* **核心验收 Checklist**：
  - [x] **G1GC / CMS / Parallel / Serial 四大 GC 写屏障完备化**：
    - 重构 `g1_write_barrier_pre` 与 `g1_write_barrier_post`，消除 `t0` 寄存器别名冲突，实现 16 字节对齐的 `push_reg(RegSet, sp)` / `pop_reg(RegSet, sp)`；
    - 修正 `load_byte_map_base` 中的 `bs->is_a(BarrierSet::CardTableModRef)` 多态类型断言；
    - 在 `stubGenerator_riscv.cpp` 中完整实现 `gen_write_ref_array_pre_barrier` 与 `gen_write_ref_array_post_barrier`，修复 `generate_oop_copy` 寄存器存活问题；
  - [x] **全局 Safepoint 与编译帧/Stub 帧栈回溯修复**：
    - 修复 `frame::safe_for_sender` 与 `frame::sender_for_compiled_frame` 中 `saved_fp` 偏移（`sender_sp + frame::link_offset`）；
    - 修复 `RegisterSaver::save_live_registers` 中 `OopMap` 4 字节栈槽（`BytesPerInt`）单位计算与 `generate_handler_blob` 的 `retaddr` PC 绑定；
  - [x] **偏向锁（Biased Locking）与轻量级栈锁（Fast Stack Locking）汇编快路径**：
    - 实现 `cmpxchgptr`、`cmpxchg_obj_header`、`load_prototype_header`、`biased_locking_enter` 与 `biased_locking_exit`；
    - 实现 `InterpreterMacroAssembler::lock_object` 与 `unlock_object` 快路径（解决 `BiasedLockingStartupDelay=0` 或运行 >4s 后触发 `ObjectSynchronizer::fast_exit` 致命断言问题）；
  - [x] **JNI Native 出口加固**：
    - 修复 `generate_native_entry` 出口处误调 `remove_activation(vtos)` 导致的 `synchronized native` 双重解锁崩溃；
  - [x] **严苛验证通过**：
    - 四大 GC（Serial、Parallel、CMS、G1）+ 立即偏向锁（`-XX:BiasedLockingStartupDelay=0`）/ 禁用偏向锁（`-XX:-UseBiasedLocking`）下 100% 跑通多线程竞争、偏向锁撤销 Safepoint、`Object.wait/notify`、`System.gc()`、`WeakReference` 回收；
    - 成功在 QEMU 下用 RISC-V 自身的 `javac`（`-J-Xint -J-XX:+UseG1GC -J-XX:BiasedLockingStartupDelay=0`）完成 Java 源码自举编译！

---

## 五、【Phase 3】代码修补重定位层与 C1 客户端编译器

* **阶段定位**：打通代码修补/重定位/蹦床底座与一阶段 JIT 编译能力（C1），大幅提升热点循环吞吐
* **阶段状态**：**`[x] 100% 已完成 (Milestone 2 达成)`**

### 【Sprint Card 3.0】代码修补、重定位与内联缓存/蹦床层（JIT 前置基座）
* **责任模块**：`hotspot/src/cpu/riscv/vm/`
* **状态**：`[x] 已完成`
* **对应源码**：
  * [`hotspot/src/cpu/riscv/vm/nativeInst_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/nativeInst_riscv.hpp)
  * [`hotspot/src/cpu/riscv/vm/nativeInst_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/nativeInst_riscv.cpp)
  * [`hotspot/src/cpu/riscv/vm/relocInfo_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/relocInfo_riscv.cpp)
  * [`hotspot/src/cpu/riscv/vm/compiledIC_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/compiledIC_riscv.cpp)
  * [`hotspot/src/cpu/riscv/vm/icBuffer_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/icBuffer_riscv.cpp)
  * [`hotspot/src/cpu/riscv/vm/assembler_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/assembler_riscv.hpp)
  * [`hotspot/src/cpu/riscv/vm/macroAssembler_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.hpp)
  * [`hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp)
* **核心验收 Checklist**：
  - [x] 解耦定长 6 指令（24 字节）可修补 `MacroAssembler::movptr` 与变长立即数加载 `MacroAssembler::li`；
  - [x] 实现定长 2 指令（8 字节：`lui + addiw`）`li32`，支持 `set_narrow_oop` / `set_narrow_klass` 与 `patch_oop`；
  - [x] 修复 `mov_metadata` 与 `movoop` 中漏调 `code_section()->relocate(pc(), rspec)` 的隐患；
  - [x] 完整实现 `Assembler::extract / sextract / patch` 与 `MacroAssembler::pd_patch_instruction_size / target_addr_for_insn / pd_call_destination`；
  - [x] 完整实现 `NativeCall`（4 字节 `jal`）、`NativeCallTrampolineStub`（`auipc + ld + jr + 64位目标`）、`NativeMovConstReg`、`NativeJump`、`NativeGeneralJump`、`NativeIllegalInstruction`；
  - [x] 完整实现 `MacroAssembler::trampoline_call`、`emit_trampoline_stub`、`ic_call`、`emit_static_call_stub`；
  - [x] 完整实现 `Relocation::pd_set_data_value`、`pd_call_destination`、`pd_set_call_destination`、`pd_address_in_code`；
  - [x] 编译通过并在 `-Xint` 下回归验证 RISC-V `javac` 与 `ComprehensiveTest`。

### 【Sprint Card 3.1】C1 寄存器映射、C1 宏汇编、CodeStubs 与 Runtime1 桩
* **责任模块**：`hotspot/src/cpu/riscv/vm/`
* **状态**：`[x] 100% 已完成`
* **对应源码**：[`c1_FrameMap_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/c1_FrameMap_riscv.cpp), [`c1_MacroAssembler_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/c1_MacroAssembler_riscv.cpp), [`c1_CodeStubs_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/c1_CodeStubs_riscv.cpp), [`c1_Runtime1_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/c1_Runtime1_riscv.cpp)
* **核心验收 Checklist**：
  - [x] 定义 C1 虚拟寄存器映射与物理寄存器池掩码（22 个可分配通用寄存器 `rnr 0..21` 与 10 个保留寄存器隔离）；
  - [x] 实现 `C1_MacroAssembler`（`inline_cache_check`、`build_frame`、`allocate_object`、`allocate_array`、`lock_object`、`unlock_object`）；
  - [x] 实现 `c1_CodeStubs_riscv.cpp` 与 `c1_Runtime1_riscv.cpp` 全部运行时存根（含 G1 Pre/Post Barrier Stub 与 `patch_code_riscv` 逆优化修补）。

### 【Sprint Card 3.2】C1 LIR 生成器与 LIR 汇编器
* **责任模块**：`hotspot/src/cpu/riscv/vm/`
* **状态**：`[x] 100% 已完成`
* **对应源码**：[`c1_LIRGenerator_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/c1_LIRGenerator_riscv.cpp), [`c1_LIRAssembler_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/c1_LIRAssembler_riscv.cpp), [`c1_LinearScan_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/c1_LinearScan_riscv.hpp), [`methodHandles_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/methodHandles_riscv.cpp)
* **核心验收 Checklist**：
  - [x] 移植 HIR 到 LIR 的平铺发射规则（`c1_LIRGenerator_riscv.cpp`）；
  - [x] 实现 LIR 到 RISC-V 本地机器码的发射器（`c1_LIRAssembler_riscv.cpp`），并移除 `compiler_stubs_riscv.cpp` 中的 C1 桩；
  - [x] 实现 `methodHandles_riscv.cpp` 与逆优化栈帧解包闭环。

### 【Sprint Card 3.3】C1 四大 GC（Serial / Parallel / CMS / G1）写屏障集成
* **责任模块**：`hotspot/src/cpu/riscv/vm/`
* **状态**：`[x] 100% 已完成`
* **对应源码**：[`c1_LIRGenerator_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/c1_LIRGenerator_riscv.cpp), [`c1_CodeStubs_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/c1_CodeStubs_riscv.cpp), [`c1_Runtime1_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/c1_Runtime1_riscv.cpp)
* **核心验收 Checklist**：
  - [x] 在 C1 LIR 层完整对接 CardTable（Serial/Parallel/CMS）写后屏障与 G1 SATB 预写屏障 / Dirty Card 写后屏障。

### 【Sprint Card 3.4】里程碑验收（Milestone 2 达成）
* **状态**：`[x] 100% 已完成`
* **核心验收 Checklist**：
  - [x] 启用 `-XX:TieredStopAtLevel=1` 及 `-Xcomp -XX:TieredStopAtLevel=1` 稳定运行 `-version`、`Hello` 与 `ComprehensiveTest`（含 5 次逆优化打包/解包与 `System.gc()` Safepoint）；
  - [x] 在四大 GC（Serial、Parallel、CMS、G1）下通过 C1 JIT 编译执行压力测试，无死锁、无堆损坏。

---

## 六、【Phase 4】四大 GC 写屏障在解释器 / C1 / C2 中的分层架构归属（已完成解释器与 C1，C2 并入 Phase 5 DAG）

* **阶段定位**：结合 JDK 8u 真实代码架构纠偏原路线图——在 JDK 8u 中，解释器/Stubs（Phase 2.6）与 C1（Phase 3.2）使用手写汇编屏障（已 100% 完成并验证通过）；而 **C2 在平台无关的 Ideal Graph（[`GraphKit::g1_write_barrier_pre/post`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/graphKit.cpp#L3775-L4070)）中直接将 G1 SATB / Dirty Card 展开为基础 Ideal 节点**，`.ad` 文件只需提供 `storeCM` 与 `storeCM_CMS` 匹配规则。
* **阶段状态**：**`[x] 100% 已完成 (解释器/C1 Commit 32e0e50642, aa9cae9827；C2 StoreCM 与 CallLeafNoFP 屏障保护已在 Phase 5 闭环)`**

---

## 七、【Phase 5】C2 服务端编译器五层依赖 DAG 攻坚与 `riscv64.ad` 架构定义

* **阶段定位**：基于真实代码依赖有向无环图（Dependency DAG Layer 0 ~ Layer 4），实现终极 JIT 编译器 C2（Server Compiler）
* **阶段状态**：**`[x] 100% 已完成 (Milestone 4 达成)`**

### 【Sprint Card 5.0（DAG Layer 0）】C2 Runtime Blobs、栈帧 `unextended_sp` 与全局参数契约
* **责任模块**：`hotspot/src/cpu/riscv/vm/`
* **状态**：`[x] 100% 已完成`
* **前置依赖**：Phase 2.6（`RegisterSaver::save_live_registers`）与 Phase 3.0（PC 相对重定位）
* **对应源码**：
  * [`hotspot/src/cpu/riscv/vm/frame_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/frame_riscv.cpp)
  * [`hotspot/src/cpu/riscv/vm/c1_Runtime1_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/c1_Runtime1_riscv.cpp)
  * [`hotspot/src/cpu/riscv/vm/sharedRuntime_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/sharedRuntime_riscv.cpp)
  * [`hotspot/src/cpu/riscv/vm/vtableStubs_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/vtableStubs_riscv.cpp)
  * [`hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp)
  * [`hotspot/src/cpu/riscv/vm/c2_globals_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/c2_globals_riscv.hpp)
* **核心验收 Checklist**：
  - [x] 修复 `frame::adjust_unextended_sp()`（对齐 JDK 19 `frame_riscv.cpp:385-400`，移除错误的 `_unextended_sp = _fp` 赋值，并清理 `c1_Runtime1_riscv.cpp` 中冗余的 `mv(sp, x22)`）；
  - [x] 在 `sharedRuntime_riscv.cpp` 中完整实现 `SharedRuntime::generate_uncommon_trap_blob()`（适配 JDK 8 双参数 `Deoptimization::uncommon_trap(thread, trap_request)` 与 `Deoptimization::unpack_frames(thread, Unpack_uncommon_trap)`，采用 PC 相对 `la(t0, retaddr)` 并恢复 `xthread`）；
  - [x] 在 `sharedRuntime_riscv.cpp` 中完整实现 `OptoRuntime::generate_exception_blob()`（供 C2 `HandlerImpl::emit_exception_handler` 与栈展开使用，并在 `call_VM_leaf` 后恢复 `xthread`）；
  - [x] 修复 `VtableStubs::create_itable_stub` 寄存器约定（使用 Caller-saved `t2, t3, t4, t5` 替代被 C1 视为 Callee-saved 的 `x18, x19`）与 `StubRoutines::_oop_arraycopy` 压缩指针 4 字节步长（`UseCompressedOops ? sizeof(narrowOop) : sizeof(oop)`）；
  - [x] 在 `c2_globals_riscv.hpp` 中将 `ConditionalMoveLimit` 设为 `0`（对齐 RISC-V 无硬件 `cmov` 架构）。

### 【Sprint Card 5.1（DAG Layer 1）】`MacroAssembler` C2 编码原语与 `_masm` 类型桥接
* **责任模块**：`hotspot/src/cpu/riscv/vm/`
* **状态**：`[x] 100% 已完成`
* **前置依赖**：Sprint Card 5.0
* **对应源码**：
  * [`hotspot/src/cpu/riscv/vm/macroAssembler_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.hpp)
  * [`hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp)
* **核心验收 Checklist**：
  - [x] 跨越 **JDK 8 ADLC 硬编码 `MacroAssembler _masm(&cbuf)` vs JDK 19 `C2_MacroAssembler` 架构鸿沟**：在 `macroAssembler_riscv.hpp` 中声明 `typedef MacroAssembler C2_MacroAssembler;`；
  - [x] 实现栈槽读写原语 `spill`、`unspill`、`unspillu`（自动处理 12 位有符号偏移内外的 `addi` 展开）；
  - [x] 实现 C2 比较分支原语 `cmp_branch`、`float_cmp_branch`、`enc_cmpUEqNeLeGt_imm0_branch`、`enc_cmpEqNe_imm0_branch`；
  - [x] 实现条件传送模拟 `enc_cmove` 与符合 IEEE-754（`NaN` / `±0.0`）语义的浮点极值 `minmax_FD`、`clear_upper_bits`，修复 `emit_trampoline_stub` 64 位目标地址重定位绑定点。

### 【Sprint Card 5.2（DAG Layer 2）】`riscv64.ad` 寄存器池、栈帧、流水线与 Source Block 骨架
* **责任模块**：`hotspot/src/cpu/riscv/vm/`
* **状态**：`[x] 100% 已完成`
* **前置依赖**：Sprint Card 5.0, Sprint Card 5.1
* **对应源码**：[`hotspot/src/cpu/riscv/vm/riscv64.ad`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv64.ad)
* **核心验收 Checklist**：
  - [x] 定义 `REGISTER BLOCK`：32 个通用寄存器（`R0..R31` 双槽位）、32 个浮点寄存器（`F0..F31` 双槽位）与虚拟标志寄存器 `RFLAGS (x6/t1)`，剔除 JDK 8 不存在的 `Op_VecA` / `V0..V31` RVV 寄存器；
  - [x] 跨越 **JDK 14 `PhaseOutput` 拆分鸿沟**：将 `SOURCE_HPP` / `SOURCE` 块中的 `C->output()->*` 全部适配为 JDK 8 的 `C->*`（`C->frame_slots()`, `C->need_stack_bang()`, `C->set_frame_complete()`, `C->constant_table()`），并将 `ConstantTable::calculate_table_base_offset()` 对齐为 `0`；
  - [x] 实现 `MachPrologNode`、`MachEpilogNode`（对接 JDK 8 全局轮询页 `read_polling_page(t0, os::get_polling_page(), relocInfo::poll_return_type)` 与 `SafePointNode::needs_polling_address_input() { return true; }`）、`BoxLockNode`、`MachUEPNode`、`MachSpillCopyNode`；
  - [x] 实现 `Matcher` 全套常量与谓词接口（在 `match_rule_supported` 中关闭依赖 JEP 254 Compact Strings 的按字节字符串内联节点）；
  - [x] 实现 `ENCODE BLOCK`（含兼容 `-XX:-UseOptoBiasInlining` 的 `riscv_enc_fast_lock` / `riscv_enc_fast_unlock` 及保护 Caller-saved `x10..x17` 的 `rt_call`）。

### 【Sprint Card 5.3（DAG Layer 3）】`riscv64.ad` Operands 与 Instructions 匹配规则集
* **责任模块**：`hotspot/src/cpu/riscv/vm/`
* **状态**：`[x] 100% 已完成`
* **前置依赖**：Sprint Card 5.2
* **对应源码**：[`hotspot/src/cpu/riscv/vm/riscv64.ad`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv64.ad), [`hotspot/src/cpu/riscv/vm/c1_LIRAssembler_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/c1_LIRAssembler_riscv.cpp)
* **核心验收 Checklist**：
  - [x] 定义全部立即数、寄存器、内存寻址（`indOffset12`, `indIndex`）与条件码 Operands，修复 `tlsLoadP` 在 JDK 8 ADLC 下的操作数边遍历越界问题；
  - [x] 裁剪 JDK 9+ 才引入的 26 个 Ideal 节点（`CompareAndExchange*`, `WeakCompareAndSwap*`, `CompareAndSwapB/S`, `FmaF/D`, `Min/MaxF/D`, `AbsL`, `CastFF/DD/LL/VV`, `StrIndexOfChar` 等）；
  - [x] 完整保留并适配 JDK 8 算术、逻辑、位运算、浮点、分支跳转、方法调用（`CallStaticJava`, `CallDynamicJava`, `CallRuntime`, `CallLeaf`）、CAS（`CompareAndSwapI/L/P/N`）、原子 `GetAndAdd/GetAndSet`、GC 卡表写屏障（`storeCM` / `storeCM_CMS`）指令规则；
  - [x] 防御性补齐 `CMoveP` / `CMoveN` / `CMoveF` / `CMoveD` 匹配规则，并加固分层编译下 C1 的 `casw/casl` 与 `arraycopy_type_check`。

### 【Sprint Card 5.4（DAG Layer 4）】清理 `compiler_stubs`、ADLC 编译与 Milestone 4 四大 GC 验收
* **责任模块**：`hotspot/src/cpu/riscv/vm/`
* **状态**：`[x] 100% 已完成`
* **前置依赖**：Sprint Card 5.0 ~ 5.3
* **对应源码**：[`compiler_stubs_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/compiler_stubs_riscv.cpp), [`riscv64.ad`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv64.ad)
* **核心验收 Checklist**：
  - [x] 清空 `compiler_stubs_riscv.cpp` 中 `#ifdef COMPILER2` 下的全部临时桩；
  - [x] 通过 ADLC 预编译器生成 `ad_riscv64.cpp/hpp`、`dfa_riscv64.cpp` 并成功编译链接 `libjvm.so`；
  - [x] 在纯 C2（`-XX:-TieredCompilation`）、纯 C1（`-XX:TieredStopAtLevel=1`）、完整分层编译（`-XX:+TieredCompilation` Level 0~4）与 `-Xcomp -XX:-TieredCompilation` 下 **100% 跑通四大 GC（Serial / Parallel / CMS / G1）、`ComprehensiveTest` 及 `javac` 自举编译（零 `CompileCommand=exclude`）**。

---

## 八、【Phase 6 & Phase 7】全量测试加固与上游（JDK 19 / Mainline）C2 优化及核心设施 Backport（已完成 100%）

* **阶段定位**：完成 `slowdebug`、`fastdebug`、`release` 三构建级别 `tier1` 全量测试验收，并将上游 JDK 19 / JDK 27 主线的 C2 优化器、RISC-V 硬件扩展（Zba/Zbb/Zbs/Zicond）、RVWMO 内存屏障消除与核心 Intrinsics 反向移植至 JDK 8u。
* **阶段状态**：**`[x] 100% 已完成 (Commits 34289db679, 38f5c43275, 877d76eef6, b2f36f20bf)`**
* **完整架构文档与踩坑实录**：详见 [10-PHASE7-C2-AND-INTRINSICS-BACKPORT-GUIDE.md](file:///Users/wujiahua/code/riscv-port-jdk8u/docs/10-PHASE7-C2-AND-INTRINSICS-BACKPORT-GUIDE.md)

### 【Sprint Card 6.1】三构建级别（`slowdebug` / `fastdebug` / `release`）全量 `jtreg` 验收
* **状态**：`[x] 100% 已完成`
* **核心验收 Checklist**：
  - [x] `slowdebug`：`InternalVMTests` (31/31) + `hotspot/test` 全集 (761/761) = **792/792 (100% Passed)**；
  - [x] `fastdebug`：补齐 [`adlc/main.cpp:255`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/adlc/main.cpp#L255) 等 23 个共享文件 `#ifdef TARGET_ARCH_riscv` 头文件包含（解决 `-O3` 内联符号缺失），`jdk/test:tier1` **935/935 (100% Passed)**；
  - [x] `release`：实现 [`jniFastGetField_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/jniFastGetField_riscv.cpp)（解决 `!VerifyJNIFields` 下空函数指针覆盖崩溃）与 [`childproc.c`](file:///Users/wujiahua/code/riscv-port-jdk8u/jdk/src/solaris/native/java/lang/childproc.c) `SYS_close_range`/`SYS_getdents64` 异步信号安全重构（根治 `vfork` + `opendir` glibc `main_arena` 死锁），`hotspot/test` + `jdk/test:tier1` **1,099/1,099 (100% Passed)**。

### 【Sprint Card 7.1】RISC-V ISA 扩展探测与位操作扩展（`Zba` / `Zbb` / `Zbs` / `Zicond`）
* **责任模块**：[`vm_version_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/vm_version_riscv.cpp), [`os_linux_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/os_cpu/linux_riscv/vm/os_linux_riscv.cpp), [`assembler_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/assembler_riscv.hpp), [`riscv_b.ad`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv_b.ad)
* **状态**：`[x] 100% 已完成`
* **核心验收 Checklist**：
  - [x] 将 `UseConservativeFence` 默认值改为 `false`（`JDK-8297967`），接入 Linux `riscv_hwprobe` (`NR=258`) 探测；
  - [x] 在 [`assembler_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/assembler_riscv.hpp) 补齐 38 条 Zba/Zbb/Zbs/Zicond 指令编码；
  - [x] 新建 [`riscv_b.ad`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv_b.ad)（41 条 C2 规则），映射 `clz`/`ctz`/`cpop`、`sh1add`~`sh3add`/.`uw`、`andn`/`orn`/`xnor`、`sext.b/h`、`zext.h`、`min`/`max`、`rev8` 与 `rol`/`ror`/`rori`。

### 【Sprint Card 7.2】StubGenerator 批量加速、`BigInteger`/`CRC32` 激活与 UTF-16 `String`/`Array` C2 内联
* **责任模块**：[`stubGenerator_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp), [`macroAssembler_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp), [`riscv.ad`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv.ad)
* **状态**：`[x] 100% 已完成`
* **核心验收 Checklist**：
  - [x] 修复 `emit_trampoline_stub` 24B 预留与 8B 对齐，实现 `MacroAssembler::membar` 相邻 `fence` 自动合并；
  - [x] 实现 `StubRoutines::riscv::zero_blocks()` 64B 批量清零桩与 `ArrayCopy` 32B/8B 批量展开（含 `conjoint` 无重叠快路径分流）；
  - [x] 激活 `BigInteger` 5 大算子（`multiplyToLen`, `mulAdd`, `squareToLen`, `montgomeryMultiply`, `montgomerySquare`）与四表查表 `CRC32`（覆盖解释器快路径、C1 `do_update_CRC32` 与 C2 Stub）；
  - [x] 移植适配 JDK 8u `char[]` 语义的 UTF-16 `String`/`Array` 6 大内联算子（`StrComp`, `StrEquals`, `StrIndexOf`, `StrIndexOfChar`, `AryEq`, `EncodeISOArray`）。

### 【Sprint Card 7.3】C2 中端优化（`opto/`）与 RVWMO 冗余屏障消除（`riscv.ad`）
* **责任模块**：[`hotspot/src/share/vm/opto/*`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/), [`riscv.ad`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv.ad)
* **状态**：`[x] 100% 已完成`
* **核心验收 Checklist**：
  - [x] 跨架构开启 `AllocateNode::does_not_escape_thread()` 并移植 `compute_MemBar_redundancy`（`JDK-8139758`）；
  - [x] 移植 `RotateLeftNode`/`RotateRightNode`、`MinLNode`/`MaxLNode`（`JDK-8303466`）、`CopySignF/D`、`UDivI/L`、`UModI/L`、`UMulHiL`（`JDK-8282221`/`JDK-8282365`，消除 `Long.divideUnsigned` 的 `BigInteger` 堆分配）；
  - [x] 移植 `SuperWord` `SWPointer` 溢出修复、`AlignVector`、`PhaseIFG` 空集快路径与 `PhaseChaitin::split_USE` `delta` 修复（`JDK-8034087`）；
  - [x] 在 `riscv.ad` 实现 `unnecessary_membar_acquire/release/volatile`（`JDK-8387725`）、`loadN2P_unscaled`/`encodeHeapOop_not_null`（`JDK-8389895`）及动态释放 `R8(fp)` / `R27(heapbase)`；
  - [x] **Stage A 全量回归验收 100% 通过**：修复 Pitfall #44（`MacroAssembler::compute_index` `match_mask` 清除）、Pitfall #45（`Test8167409.sh` `riscv64` 跳过 `CriticalJNINatives`）与 Pitfall #46（`LIR_Assembler::atomic_op` `lir_xchg` 的 `t0` 地址寄存器覆盖），通过 `release` 全集 **1,846 / 1,846**（`hotspot/test` 全集 820/820 + `jdk/test:tier1` & Batch 4 1,026/1,026）与 `fastdebug` 回归集 **439 / 439**。

---

## 九、【Phase 8 ~ Phase 10】可观测性/诊断设施补齐、扩展测试与现代 JVM 架构特性演进路线图

* **总体战略优先级（遵循“先求稳与可观测诊断完备，再做性能压榨与跨代大特性 Backport”）**：
  1. **【Phase 8A（当前最高优先级）】扩展测试 + 周边可观测性/故障诊断工具链（`jstack` / `jmap` / `jcmd` / `JFR` / `Core Dump` / `Serviceability Agent (SA)`）全面排查与补齐**；
  2. **【Phase 8B（中期）】深度 C2 & Intrinsics 性能压榨（原 Phase 7 Stage B：Trampoline Stub 共享、Zicond `CMove`、AES/SHA/GHASH、RVV 1.0 强化）**；
  3. **【Phase 9（远期硬核特性 1）】64-bit Object Header（Project Lilliput / JEP 450 / JEP 519 紧凑对象头 Backport）**；
  4. **【Phase 10（远期硬核特性 2）】协程 / 虚拟线程（Project Loom `Continuation` + `VirtualThread` 或 Dragonwell Wisp2 引擎 Backport）**。

### 【Sprint Card 8A.1】在线诊断工具链（`jstack` / `jmap` / `jcmd` / `jinfo` / `jstat` / `jps`）全量实测与排错
* **责任模块**：`hotspot/src/share/vm/services/`, `hotspot/src/os_cpu/linux_riscv/vm/`, `jdk/test/sun/tools/`
* **状态**：`[x] 100% 已完成`
* **核心任务**：
  - [x] 运行 `jdk/test/sun/tools/` 下 `jstack`、`jmap`、`jcmd`、`jinfo`、`jstat`、`jstatd`、`jps` 与 `hotspot/test/serviceability/` 全套 jtreg 测试（**35 / 35 Passed**）；
  - [x] 验证 Attach Listener 在线线程栈抓取（解释帧、C1/C2 编译帧、Native 帧、运行时 Stub 帧）、锁持有/等待链分析（Deadlock Detection）、堆 Histogram 与 HPROF Dump（`jmap -dump` / `GC.heap_dump`）在 RISC-V 下的准确性。

### 【Sprint Card 8A.2】JFR（JDK Flight Recorder）飞行记录仪全量实测与异步采样栈回溯加固
* **责任模块**：[`hotspot/src/share/vm/jfr/`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/jfr), [`os_linux_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/os_cpu/linux_riscv/vm/os_linux_riscv.cpp), [`frame_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/frame_riscv.cpp), [`jdk/test/jdk/jfr`](file:///Users/wujiahua/code/riscv-port-jdk8u/jdk/test/jdk/jfr)
* **状态**：`[x] 100% 已完成`
* **核心任务**：
  - [x] 全量跑通 [`jdk/test/jdk/jfr`](file:///Users/wujiahua/code/riscv-port-jdk8u/jdk/test/jdk/jfr)（`:jdk_jfr`）全集 **434 / 434（100% Passed）**；
  - [x] 捕获并根治 **`JDK-8339154`**（[`riscv.ad:4195-4212`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv.ad#L4195-L4212) 非 4GB 对齐 `HeapBasedCompressedOops` 下 `storeImmN0` 误写 8 字节 `xheapbase` 导致跨字段内存覆写与 GC/JFR 崩溃，修正为 `__ sw(zr, ...)`）。

### 【Sprint Card 8A.3】`Core Dump` / `hs_err` 崩溃现场诊断加固与 Serviceability Agent (`SA`: `libsaproc.so` + `sa-jdi.jar`) 移植补齐
* **责任模块**：[`hotspot/agent/`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/agent), [`hotspot/make/linux/makefiles/sa.make`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/make/linux/makefiles/sa.make), [`hotspot/make/linux/makefiles/defs.make`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/make/linux/makefiles/defs.make), [`vmError_linux.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/os/linux/vm/vmError_linux.cpp), [`os_linux_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/os_cpu/linux_riscv/vm/os_linux_riscv.cpp)
* **状态**：`[x] 100% 已完成`
* **核心发现与补齐任务**：
  - [x] **完整实现 RISC-V 64 Serviceability Agent (`SA`)**：
    1. C 层 [`libsaproc.so`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/agent/src/os/linux/ps_core.c)：[`LinuxDebuggerLocal.c`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/agent/src/os/linux/LinuxDebuggerLocal.c)、[`ps_core.c`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/agent/src/os/linux/ps_core.c)、[`ps_proc.c`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/agent/src/os/linux/ps_proc.c) 中的 `EM_RISCV (243)` / `riscv64` `user_regs_struct`（32 个 GPR）读取与 `PT_GETREGSET` / `NT_PRSTATUS` Core Note 解析；
    2. Java 层 `sa-jdi.jar`：[`RISCV64ThreadContext`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/agent/src/share/classes/sun/jvm/hotspot/debugger/riscv64/RISCV64ThreadContext.java)、[`RISCV64Frame`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/agent/src/share/classes/sun/jvm/hotspot/runtime/riscv64/RISCV64Frame.java)、[`RISCV64RegisterMap`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/agent/src/share/classes/sun/jvm/hotspot/runtime/riscv64/RISCV64RegisterMap.java)、[`LinuxRISCV64JavaThreadPDAccess`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/agent/src/share/classes/sun/jvm/hotspot/runtime/linux_riscv64/LinuxRISCV64JavaThreadPDAccess.java)、[`LinuxRISCV64CFrame`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/agent/src/share/classes/sun/jvm/hotspot/debugger/linux/riscv64/LinuxRISCV64CFrame.java)、[`RISCV64CurrentFrameGuess`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/agent/src/share/classes/sun/jvm/hotspot/runtime/linux_riscv64/RISCV64CurrentFrameGuess.java)；
    3. 离线 ELF Core Dump 实测验证 **6 / 6（100% Passed）**（`jstack <java> <core>`、`jstack -m <java> <core>`、`jmap <java> <core>`、`jmap -heap <java> <core>`、`jmap -histo <java> <core>`、`jinfo <java> <core>`）。

---

### 【Sprint Card 8B】QEMU 8.2.2 升级与 Phase 7 Stage B 深度 C2 & Intrinsics 性能压榨
* **状态**：`[x] 100% 已完成`
* **核心任务**：
  1. **工具链升级**：容器内引入 Ubuntu 24.04 (`noble`) 的 `qemu-riscv64-static 8.2.2` 并升级 [`qemu-riscv64-wrapper.c`](file:///Users/wujiahua/code/riscv-port-jdk8u/docker/bin/qemu-riscv64-wrapper.c)，默认注入 `-cpu rv64,zba=true,zbb=true,zbs=true,zicond=true,v=true,vlen=256,vext_spec=v1.0`；
  2. **Wave 2.1**：CodeCache 蹦床存根去重共享（Trampoline Stub Deduplication，`JDK-8280152`，[`codeBuffer.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/asm/codeBuffer.hpp)、[`codeBuffer.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/asm/codeBuffer.cpp)、[`output.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/output.cpp)、[`c1_Compilation.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/c1/c1_Compilation.cpp)）；
  3. **Wave 2.2**：`Zicond`（`czero.eqz` / `czero.nez`）无分支条件移动与窄指针编解码 + `Zba` / `Zbb` / `Zbs` 宏汇编强化（修复 `cmov_zicond` 极性颠倒 Bug）；
  4. **Wave 2.3**：SHA-1 / SHA-256 / SHA-512 单块与多块 C2 Intrinsics（[`stubGenerator_riscv.cpp:2700-3175`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp#L2700-L3175)，修复 `sha1` 多块入口覆盖 `c_rarg0` 与 `K512[60]` 轮常数笔误）；
  5. **Wave 2.4**：`UseRVV` / `CPU_RV64V` `AT_HWCAP` + `riscv_hwprobe` 自动探测与 RVV 1.0 SuperWord 向量化实测；
  6. **全量回归验证**：在 QEMU 8.2.2 全扩展指令集开启下，`hotspot/test` 全集 **820 / 820（100% Passed）**，`jdk/test` 核心安全/算子/诊断集 **59 / 59（100% Passed）**。

---

### 【Sprint Card 9.0】C2 现代编译器特性大满贯收官（RVV 1.0 `riscv_v.ad` + JDK 23/25 `MergeStores` + Vector Crypto `AES`/`CBC`/`GHASH`）
* **状态**：`[x] 100% 已完成`
* **核心原则**：遵循 [`docs/12-HIGH-VERSION-BACKPORT-EVALUATION-AND-BOUNDARIES.md`](file:///Users/wujiahua/code/riscv-port-jdk8u/docs/12-HIGH-VERSION-BACKPORT-EVALUATION-AND-BOUNDARIES.md) 确立的 **“对外死守 JDK 1.8 对象模型与生态兼容性契约，对内偷师 JDK 21~26 的 C2 编译器与 RISC-V 硬件指令集优化”** 工程边界，100% 完成全部 Tier A C2 编译器与 Intrinsics/Stubs 特性。
* **三大核心交付物与验收 Checklist**：
  - [x] **1. Wave 2.3 收官（RVV Vector Crypto 密码学算子加速桩：`AES` / `CBC` / `GHASH`）**：
    - 在 [`register_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/register_riscv.hpp)、[`register_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/register_riscv.cpp)、[`register_definitions_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/register_definitions_riscv.cpp)、[`vmreg_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/vmreg_riscv.hpp)、[`vmreg_riscv.inline.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/vmreg_riscv.inline.hpp)、[`vmreg_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/vmreg_riscv.cpp) 中实现 `VectorRegisterImpl` / `VectorRegister` (`v0..v31`, `max_slots_per_register = 4`)；
    - 在 [`assembler_riscv.hpp:760-1636`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/assembler_riscv.hpp#L760-L1636) 合入 RVV 1.0 基础向量指令与 Vector Crypto (`Zvkned`, `Zvkg`, `Zvbb`, `Zvbc`, `Zvknha/b`) 指令编码；
    - 在 [`globals_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/globals_riscv.hpp)、[`vm_version_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/vm_version_riscv.cpp) 与 [`os_linux_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/os_cpu/linux_riscv/vm/os_linux_riscv.cpp) 中增加 `UseZvbb`、`UseZvbc`、`UseZvkg`、`UseZvkned` 探测并联动开启 `UseAES`、`UseAESIntrinsics`、`UseGHASHIntrinsics`；
    - 在 [`stubGenerator_riscv.cpp:3128-3545`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp#L3128-L3545) 与 [`library_call.cpp:6692-6707`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/library_call.cpp#L6692-L6707) 完整实现 `aescrypt_encryptBlock`、`aescrypt_decryptBlock`、`cipherBlockChaining_encryptAESCrypt`、`cipherBlockChaining_decryptAESCrypt` 与 `ghash_processBlocks`，通过 `compiler/7184394/TestAESMain.java`（ECB/CBC/GCM 全部对齐与非对齐模式）。
  - [x] **2. JDK 23/25 `MergeStores` 相邻标量写合并（`JDK-8318446` + `JDK-8331054` + `JDK-8331252` + `JDK-8331311` + `JDK-8347405`）**：
    - 在 [`memnode.cpp:2468-3206`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/memnode.cpp#L2468-L3206) 完整实现自包含的 `MergeStores` 框架（含 `NoOverflowInt` 防溢出偏移算术、常量写合并、小端序右移写合并以及 `JDK-8347405` 大端序 `ReverseBytesS/I/L` 写合并）；
    - 在 [`compile.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/compile.hpp)、[`compile.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/compile.cpp)、[`phaseX.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/phaseX.cpp) 实现免疫 JDK 8u `PhaseRenumberLive` `_idx` 重排的 `_for_post_loop_igvn` 延迟折叠列表；
    - 新增并跑通 [`hotspot/test/compiler/c2/TestMergeStores.java`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/test/compiler/c2/TestMergeStores.java)，`-XX:+PrintOptoAssembly` 确认发射 `sw`/`sd` 与 `rev8 + sh/sw/sd`。
  - [x] **3. Wave 2.4 收官（RVV 1.0 `riscv_v.ad` C2 SuperWord 向量化引擎）**：
    - 在 [`adlc.make`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/make/linux/makefiles/adlc.make)、[`riscv.ad`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv.ad) 与新建的 [`riscv_v.ad`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv_v.ad) 中完整实现 64-bit (`vecD`) 与 128-bit (`vecX`) 向量寄存器分配（保留 `V0` 作掩码寄存器 `v0`）与全部 JDK 8u SuperWord Ideal 节点匹配规则（`LoadVector`, `StoreVector`, `ReplicateB/S/I/L/F/D`, `AddVB/S/I/L/F/D`, `SubVB/S/I/L/F/D`, `MulVS/I/F/D`, `vmlaS/I`, `vmlsS/I`, `DivVF/D`, `AndV`, `OrV`, `XorV`, `LShiftCntV`, `RShiftCntV`, `LShiftVB/S/I/L`, `RShiftVB/S/I/L`, `URShiftVB/S/I/L`）；
    - `compiler/6340864/Test*Vect.java`（6 项）与 `compiler/loopopts/superword/Test*.java`（3 项）共 9 项向量化回归测试 100% 全绿通过。
  - [x] **4. Phase 9.5 终极补齐（RVV + `Zvbc` `CRC32`、`copy_memory_v`、`clear_array_v` 与 UTF-16 `String`/`Array` 5 大向量化内联算子 + 第 13 篇深度架构文档）**：
    - 在 [`stubRoutines_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubRoutines_riscv.cpp) 与 [`macroAssembler_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp) 实现 `CRC32` 三级硬件加速（标量四表切分 $\rightarrow$ RVV `vector_update_crc32` $\rightarrow$ `Zvbc` `kernel_crc32_vclmul_fold` 128B 无进位乘法折叠）；
    - 在 [`stubGenerator_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp) 实现 `copy_memory_v` 正/反向 RVV 数组拷贝，在 [`macroAssembler_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp) 与 [`riscv_v.ad`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv_v.ad) 实现 `vclearArray_reg_reg` (`clear_array_v`) 以及适配 JDK 8u `char[]` 的 `vstring_compare` (`string_compare_v`)、`vstring_equals` (`string_equals_v`)、`varray_equals` (`arrays_equals_v`)、`vstring_indexof_con1` (`string_indexof_char_v`)、`vencode_iso_array` (`encode_iso_array_v`)；
    - 撰写第 13 篇深度技术文档 [`docs/13-PHASE9-RVV-MERGESTORES-AND-CRYPTO-GUIDE.md`](file:///Users/wujiahua/code/riscv-port-jdk8u/docs/13-PHASE9-RVV-MERGESTORES-AND-CRYPTO-GUIDE.md)。

---

## 九点五、【Phase 10】现代 C++17 基座升级、C2 `VTransform` 向量化、G1 JEP 475/522 与 AppCDS 路线图

* **阶段定位**：在严守 JDK 1.8 外部兼容性与 `GLIBC_2.27` 最低运行库基线的前提下，升级 C++17 编译标准并推进四大高阶演进任务
* **阶段Checklist**：
  - [x] **【Sprint Card 10.1】升级 C++17 编译标准基座（`-std=gnu++17 -fno-sized-deallocation`）**：
    - 修改 [`common/autoconf/flags.m4`](file:///Users/wujiahua/code/riscv-port-jdk8u/common/autoconf/flags.m4)、[`common/autoconf/generated-configure.sh`](file:///Users/wujiahua/code/riscv-port-jdk8u/common/autoconf/generated-configure.sh) 及三套 `spec.gmk`，将 `-std=gnu++98` 升级为 `-std=gnu++17 -fno-sized-deallocation -Wno-literal-suffix -Wno-narrowing -Wno-register`；
    - 修复 [`cpCache.hpp:195`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/oops/cpCache.hpp#L195) 与 [`dependencies.hpp:173`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/code/dependencies.hpp#L173) 负数左移枚举常量表达式错误、[`compiledIC.cpp:225`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/code/compiledIC.cpp#L225) `address == false` 比较错误、以及 [`unsafe.cpp:988`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/prims/unsafe.cpp#L988) `DAC_Args` 宏字符串字面量拼接错误；
    - `release` 与 `fastdebug` 全量清空重编译 0 错误通过，实测确认 `STATIC_CXX=true`（零 `libstdc++.so` / `libgcc_s.so` 动态依赖）与 `GLIBC_2.27` 符号基线 100% 保持不变。
  - [ ] **【Sprint Card 10.2】C2 SuperWord 借鉴 LLVM `VPlan` 的现代重构（`VLoop` / `VPointer` / `VTransform`）**：
    - 引入 JDK 22~26 Emanuel Peter 主导的 `VLoopAnalyzer`、`VPointer`、`VTransformGraph` 与向量化 Cost Model，取代旧版原位修改 Ideal Graph 的 SLP 实现，直接驱动 [`riscv_v.ad`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv_v.ad) 后端。
  - [ ] **【Sprint Card 10.3】G1 GC JEP 475（写屏障延迟展开）与 JEP 522（双卡表消除写屏障同步）**：
    - 第一步（JEP 475）：在 `MemNode` 引入轻量级 `_barrier_data` 标记，将 G1 SATB 前置屏障与 Card Table 后置屏障推迟到 [`Matcher`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/matcher.cpp) 与 [`riscv.ad`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv.ad) 阶段展开，消除 C2 中端 IR 膨胀；
    - 第二步（JEP 522）：将卡表基址改为 `JavaThread` (`xthread`) 线程局部偏移寻址，基于 [`G1SATBCardTableLoggingModRefBS`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/gc_implementation/g1/g1SATBCardTableModRefBS.hpp) 实现双卡表切换，彻底拔掉 Mutator 引用写入热路径上的 `MemBarVolatile` (`fence rw, rw`) 与 `DirtyCardQueue` 同步开销。
  - [ ] **【Sprint Card 10.4】JDK 8u AppCDS（Application Class-Data Sharing，应用类数据共享）**：
    - 在 Phase 6 已打通 RISC-V 64 基础系统类 CDS（`-Xshare:dump` / `-Xshare:on`）的基础上，扩展支持应用类加载器（`URLClassPath` / `AppClassLoader`）的 Class 元数据归档与共享映射（对标 JEP 310 / JEP 350 动态归档），大幅缩短大型 Java 应用在 RISC-V 上的冷启动时间与多进程内存占用。
  - [x] **【Sprint Card 10.0】架构边界守护（64-bit Object Header 与上游原版 Loom 列入禁区，详见文档 12）**：
    - 详见 [`docs/12-HIGH-VERSION-BACKPORT-EVALUATION-AND-BOUNDARIES.md`](file:///Users/wujiahua/code/riscv-port-jdk8u/docs/12-HIGH-VERSION-BACKPORT-EVALUATION-AND-BOUNDARIES.md)。64-bit MarkWord 紧凑对象头（Project Lilliput, JEP 450/519）与上游原版 `stackChunkOop` Loom 因破坏 JDK 8 偏向锁/栈锁/`Unsafe` 偏移契约及 GC 栈扫描模型，明确列为 Tier C 禁区。

---

## 十、OpenJDK 8u RISC-V 移植编码规范与工程原则（Coding Standards & Engineering Rules）

### 1. 语言标准与编译器兼容性（C++17 / gnu++17 + 零外部运行库泄漏）
* **采用 GNU++17 基线（`-std=gnu++17 -fno-sized-deallocation`）**：
  - 允许在 HotSpot 中使用 C++14/17 核心编译期语言特性（如 `auto`、Lambda 表达式、范围 `for`、`constexpr`、`nullptr`、`static_assert`、强类型枚举 `enum class`），以便直接移植 JDK 21~26 的现代 C2 与 GC 算法；
  - **强制开启 `-fno-sized-deallocation`**：防止 C++14/17 默认生成的双参数 `operator delete(void*, size_t)` 绕过 HotSpot [`CHeapObj`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/memory/allocation.hpp#L178) / NMT 内存头管理；
  - **严禁引入 C++14/17 STL 标准库运行期依赖**：禁止使用 `<filesystem>`、`std::thread`、`std::iostream` 等会拉取高版本 `GLIBCXX_*` 符号的 STL 组件，确保 `STATIC_CXX=true` 下 `libjvm.so` 保持零 `libstdc++.so` 动态依赖与 `GLIBC_2.27` 最低符号基线。
* **跨编译器兼容**：代码需同时满足 GCC 与 Clang 的语法检查要求，杜绝非标准扩展。

### 2. 命名体系与符号定义（Naming Conventions）
* **类型与类名**：首字母大写的驼峰命名法（`CamelCase`），如 `MacroAssembler`, `RegisterImpl`, `OrderAccess`。
* **函数与方法名**：小写字母加下划线命名法（`snake_case`），如 `is_safepoint_poll()`, `patch_verified_entry()`。
* **私有与保护成员变量**：必须强制带有下划线前缀（`_leading_underscore`），如 `_encoding`, `_initialized`, `_cb`。
* **常量与宏定义**：全大写字母加下划线（`UPPER_SNAKE_CASE`），如 `VM_LITTLE_ENDIAN`, `EM_RISCV`。
* **架构别名隔离铁律**：避免全局作用域下的简写变量污染，如通用寄存器 `x0` 的别名统一采用 `zr`，**严禁在全局作用域定义 `const Register zero = x0;`**，防止与系统数学函数或外部库变量发生符号冲突。

### 3. 内存管理与对象基类层次（HotSpot Memory Subsystem）
* **严禁直接调用原生 `malloc` / `free` 或裸 `new` / `delete`**。
* 所有 C++ 类型必须显式继承自 HotSpot 特定的内存分配基类：
  - `AllStatic`：全静态工具类（杜绝实例化），如 `OrderAccess`, `Atomic`, `VM_Version`；
  - `StackObj`：仅允许栈上分配的临时资源类，如资源句柄、保护作用域；
  - `ResourceObj`：受 `ResourceMark` 统一管辖的临时内存块；
  - `CHeapObj<mtInternal / mtClass / mtGC>`：从 C 运行时堆分配的常驻元数据结构，带内存统计标记；
  - `VMObj`：作为嵌入其他结构的对象基类。

### 4. 架构隔离与条件编译宏（Architecture Decoupling）
* **目录边界清晰划分**：
  - `hotspot/src/cpu/riscv/vm/`：纯 RISC-V CPU 硬件、寄存器、汇编器与架构特定逻辑；
  - `hotspot/src/os_cpu/linux_riscv/vm/`：Linux OS 与 RISC-V 交叉粘合层（原子操作、信号捕获、上下文展开）；
  - `hotspot/src/share/vm/`：共享虚拟机内核，严禁硬编码架构指令。
* **标准架构条件编译**：
  - 共享层分支统一使用 [`macros.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/utilities/macros.hpp) 中定义的 `RISCV_ONLY(...)` 与 `NOT_RISCV(...)` 宏；
  - 针对头文件包含保护，统一遵循 `#ifdef TARGET_ARCH_riscv` 与 `#ifdef TARGET_OS_ARCH_linux_riscv` 标准。

### 5. 并发内存模型与原子操作铁律（RVWMO & AMO Iron Rules）
* **内存屏障精确映射**：严格依据 RISC-V Weak Memory Ordering (RVWMO) 硬件规范映射：
  - Acquire 屏障使用 `fence r, rw`（或 `__atomic_thread_fence(__ATOMIC_ACQUIRE)`）；
  - Release 屏障使用 `fence rw, w`（或 `__atomic_thread_fence(__ATOMIC_RELEASE)`）；
  - Full Barrier 使用 `fence rw, rw`（或 `__atomic_thread_fence(__ATOMIC_SEQ_CST)`）。
* **AMO 单指令优先**：在 `Atomic::add` 与 `Atomic::xchg` 中必须首选带 `.aqrl` 属性的原生单指令 AMO（`amoadd.w/d.aqrl`, `amoswap.w/d.aqrl`），坚决杜绝在无竞争高频点使用易发生活锁（Livelock）和缓存行饥饿的 `lr`/`sc` 循环。

### 6. 断言、防御性设计与代码格式化
* **全量断言护航**：关键路径前置条件与边界条件必须覆盖 `assert(condition, "message")`；涉及虚拟机致命状态判定使用 `guarantee`。
* **缩进与排版**：统一使用 2 空格缩进，**严禁包含制表符（Tab）**；行宽建议限制在 80~120 字符以内；大括号采用 K&R 风格。
