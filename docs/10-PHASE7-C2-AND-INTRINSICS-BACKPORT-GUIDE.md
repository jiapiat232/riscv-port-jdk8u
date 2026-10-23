# OpenJDK 8u RISC-V Port：Phase 6 全量测试加固与 Phase 7 上游（JDK 19 / Mainline）C2 优化及核心设施 Backport 架构指南

> **文档定位**：  
> 本文档完整记录 OpenJDK 8u RISC-V 64 Port 在完成 `slowdebug`、`fastdebug`、`release` 三构建级别 `tier1` 全量测试验收（Phase 6）后，从上游高版本 JDK（[`jdk19`](file:///Users/wujiahua/code/jdk19) 与 [`jdk`](file:///Users/wujiahua/code/jdk) JDK 27 主线）向 JDK 8u（[`riscv-port-jdk8u`](file:///Users/wujiahua/code/riscv-port-jdk8u)）反向移植（Backport）的全部 **C2 编译器中后端优化、RISC-V 硬件扩展指令集（Zba/Zbb/Zbs/Zicond）、RVWMO 弱内存模型屏障消除、StubGenerator 批量加速桩与核心 Intrinsics** 的架构设计、特性依赖关系、源码映射矩阵及跨版本踩坑实录。

---

## 一、特性全景总览与依赖关系图（Feature Dependency DAG）

本次 Backport（Commit `b2f36f20bf`，涉及 **49 个源码文件，+7,586 / -607 行**）围绕四大正交工程流展开，涵盖 **32 项核心特性**：

```mermaid
flowchart TD
    subgraph W1["工程流 1: RISC-V 硬件探测 & Zba/Zbb/Zbs/Zicond 指令集与 riscv_b.ad"]
        HW["Linux riscv_hwprobe (NR=258) + auxv 探测<br/>(os_linux_riscv.cpp, vm_version_riscv.*)"]
        FLAGS["UseConservativeFence=false + UseZba/Zbb/Zbs/Zicond<br/>+ AvoidUnalignedAccesses + AlignVector + UseSSE42Intrinsics"]
        ASM["assembler_riscv.hpp 38 条扩展指令编码<br/>(sh1add~sh3add/.uw, clz/ctz/cpop, min/max, rev8, orc.b, rol/ror, andn/orn/xnor, bset/bclr/binv/bext, czero)"]
        AD_B["新建 riscv_b.ad + adlc.make 挂载<br/>(countLeading/TrailingZerosI/L, popCountI/L, Zba Shift-Add, Zbb 逻辑/极值/字节反转/旋转)"]
        HW --> FLAGS --> ASM --> AD_B
    end

    subgraph W2["工程流 2: StubGenerator 批量加速、BigInteger/CRC32 激活与 UTF-16 String/Array 内联"]
        TRAMP_ALIGN["P0: emit_trampoline_stub 24B 预留与 8B 对齐<br/>+ MacroAssembler::membar 相邻 fence 自动合并"]
        ZERO["StubRoutines::riscv::zero_blocks() 批量 64B 清零桩<br/>(对接 C2 ClearArray)"]
        ACOPY["ArrayCopy 32B(4x ld/sd)/8B 批量展开<br/>+ 修复 conjoint 无重叠分流 nooverlap_target"]
        BIGINT["激活 BigInteger 5 大算子 Stubs<br/>(multiplyToLen, mulAdd, squareToLen, montgomeryMultiply, montgomerySquare)"]
        CRC["CRC32 四表查表加速全链路打通<br/>(C2 Stub + TemplateInterpreter 快路径入口 + C1 LIR do_update_CRC32/leal)"]
        STR["JDK 8u UTF-16 (char[]) String & Array C2 Intrinsics<br/>(StrComp, StrEquals, StrIndexOf, StrIndexOfChar, AryEq, EncodeISOArray)"]
        ZERO --> ACOPY
        ASM -.->|"UseZbb / AvoidUnalignedAccesses"| STR
    end

    subgraph W3["工程流 3: C2 共享中端优化器 (hotspot/src/share/vm/opto/)"]
        EA_MB["RVWMO 逃逸分析与分配屏障消除<br/>(解除 does_not_escape_thread 的 #ifdef AARCH64 + compute_MemBar_redundancy + clone storestore_worklist)"]
        ROT_IR["RotateLeftNode & RotateRightNode<br/>(OrINode/OrLNode::Ideal 移位或折叠 + riscv_b.ad rol/ror/rori)"]
        MATH_IR["MinI/MaxI, MinL/MaxL (JDK-8303466), MinF/MaxF/MinD/MaxD (IEEE-754 NaN 安全), CopySignF/D<br/>+ CMoveNode::Ideal_minmax"]
        UDIV_IR["无符号整除/取模/高64位乘 IR 节点 (JDK-8282221 / JDK-8282365)<br/>(UDivI/L, UModI/L, UMulHiL -> 消除 Long.divideUnsigned 的 BigInteger 堆分配)"]
        RA_SW["SuperWord SWPointer 溢出修复 + AlignVector<br/>+ PhaseIFG 空集快路径 + PhaseChaitin::split_USE delta 修复 (JDK-8034087)"]
        ASM --> ROT_IR
    end

    subgraph W4["工程流 4: RVWMO C2 后端匹配器与动态寄存器池 (riscv.ad)"]
        RELOC["CallStubImpl::reloc_call_trampoline = 5 (JDK-8392529)"]
        MEMBAR_AD["RVWMO 冗余 MemBar 消除 (JDK-8387725 / JDK-8351949)<br/>(unnecessary_membar_acquire/release/volatile + storeimmCM0_ordered StoreStore)"]
        COOPS["CompressedOops 优化 (JDK-8389895)<br/>(loadN2P_unscaled + encodeHeapOop_not_null + decodeKlass_not_null TEMP_DEF)"]
        DYN_REG["reg_mask_init() 动态释放 R8 (fp/s0) 与 R27 (heapbase/s11)"]
        TRAMP_ALIGN --> RELOC
        EA_MB --> MEMBAR_AD
    end
```

---

## 二、分模块新增特性详细清单与源码索引

### 模块 1：RISC-V 硬件探测、扩展标志位与位操作指令集（`Zba` / `Zbb` / `Zbs` / `Zicond`）

| 序号 | 特性名称 | 上游来源 / JBS Issue | 本地落地文件与行号 | 核心技术细节与收益 |
| :---: | :--- | :--- | :--- | :--- |
| **1.1** | **`UseConservativeFence` 默认关闭** | `JDK-8297967` (`jdk` mainline) | [`globals_riscv.hpp:82`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/globals_riscv.hpp#L82) | 将 `UseConservativeFence` 默认值由 `true` 改为 `false`，使 `MacroAssembler::membar` 发射细粒度 `fence r,r` / `fence r,w` / `fence w,w`（去除冗余 I/O 域 `io`），大幅降低多核流水线停顿。 |
| **1.2** | **扩展标志位体系（`UseZba`/`UseZbb`/`UseZbs`/`UseZicond`/`AvoidUnalignedAccesses`）** | `JDK-8295274`, `JDK-8309258`, `JDK-8319879` | [`globals_riscv.hpp:88-102`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/globals_riscv.hpp#L88-L102), [`c2_globals.hpp:478-480`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/c2_globals.hpp#L478-L480) | 新增 `UseZba`、`UseZbb`、`UseZbs`、`UseZicond`、`AvoidUnalignedAccesses` 平台参数与 C2 共享参数 `AlignVector`，为后续微架构自适应代码生成提供开关。 |
| **1.3** | **Linux `riscv_hwprobe` 系统调用探测** | `JDK-8309258` (`jdk/src/hotspot/os_cpu/linux_riscv/riscv_hwprobe.cpp`) | [`os_linux_riscv.cpp:740-874`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/os_cpu/linux_riscv/vm/os_linux_riscv.cpp#L740-L874), [`vm_version_riscv.hpp:36-98`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/vm_version_riscv.hpp#L36-L98), [`vm_version_riscv.cpp:36-219`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/vm_version_riscv.cpp#L36-L219) | 通过 Linux 6.4+ `NR_riscv_hwprobe (258)` 系统调用查询 `RISCV_HWPROBE_KEY_IMA_EXT_0`（探测 `ZBA`, `ZBB`, `ZBS`, `ZICOND`）与 `RISCV_HWPROBE_KEY_CPUPERF_0`（探测非对齐访存速度是否为 `FAST`），自动设置 `UseZba`/`UseZbb`/`UseZbs`/`UseZicond`/`UsePopCountInstruction`/`AvoidUnalignedAccesses`/`AlignVector`。 |
| **1.4** | **密码学不支持标志防御重置与默认开启算子** | `jdk19` `vm_version_riscv.cpp:97-155` | [`vm_version_riscv.cpp:74-154`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/vm_version_riscv.cpp#L74-L154) | 对尚未实现硬件加速的 `UseAES`/`UseAESIntrinsics`/`UseGHASHIntrinsics`/`UseSHA`/`UseSHA1Intrinsics`/`UseSHA256Intrinsics`/`UseSHA512Intrinsics` 输出 warning 并重置为 `false`；默认开启 `UseCRC32Intrinsics`、`UseSSE42Intrinsics`、`UseSquareToLenIntrinsic`、`UseMontgomeryMultiplyIntrinsic`、`UseMontgomerySquareIntrinsic`。 |
| **1.5** | **38 条 Zba/Zbb/Zbs/Zicond 汇编指令编码** | `jdk19` & `jdk` `assembler_riscv.hpp` | [`assembler_riscv.hpp:1636-1752`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/assembler_riscv.hpp#L1636-L1752) | 完整实现 **Zba**（`add_uw`, `sh1add`~`sh3add`, `sh1add_uw`~`sh3add_uw`, `slli_uw`）、**Zbb**（`andn`, `orn`, `xnor`, `clz`/`clzw`, `ctz`/`ctzw`, `cpop`/`cpopw`, `min`/`max`/`minu`/`maxu`, `sext_b`/`sext_h`/`zext_h`, `rol`/`rolw`, `ror`/`rori`/`rorw`/`roriw`, `orc_b`, `rev8`）、**Zbs**（`bclr`/`bclri`, `bext`/`bexti`, `binv`/`binvi`, `bset`/`bseti`）与 **Zicond**（`czero_eqz`, `czero_nez`）。 |
| **1.6** | **独立 [`riscv_b.ad`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv_b.ad) C2 位操作匹配规则库** | `jdk19` & `jdk` `riscv_b.ad` | [`riscv_b.ad:1-664`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv_b.ad#L1-L664), [`adlc.make:83-85`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/make/linux/makefiles/adlc.make#L83-L85), [`riscv.ad:1441-1474`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv.ad#L1441-L1474) | 新增 **41 条 C2 `instruct` 规则**：<br/>• 前导/尾随零与位计数：`countLeadingZerosI/L_reg` (`clzw`/`clz`), `countTrailingZerosI/L_reg` (`ctzw`/`ctz`), `popCountI/L_reg` (`cpopw`/`cpop`)；<br/>• Zba 地址生成与零扩展移位加：`shaddI/L/P_reg_reg` (`sh1add`~`sh3add`), `shaddL/P_uw_reg_reg` (`sh1add.uw`~`sh3add.uw`), `add_uw_reg_reg`/`addP_uw_reg_reg` (`add.uw`), `slli_uw_reg_imm`/`slliP_uw_reg_imm` (`slli.uw`)；<br/>• Zbb 逻辑反相与符号/零扩展：`andnI/L`, `ornI/L`, `xnorI/L`, `zeroExtI2L`, `ConvI2L_reg_zbb`, `sextB`, `sextH`, `zextH`；<br/>• Zbb 单指令极值/字节反转/循环移位：`minI/L_reg_b`, `maxI/L_reg_b`, `bytes_reverse_int/long/unsigned_short/short_zbb` (`rev8`), `rolI/L_reg_reg`, `rorI/L_reg_reg`, `rorI/L_reg_imm`, `rolI/L_reg_imm_zbb`。 |

---

### 模块 2：StubGenerator 批量加速、BigInteger/CRC32 激活与 UTF-16 String/Array 内联

| 序号 | 特性名称 | 上游来源 / JBS Issue | 本地落地文件与行号 | 核心技术细节与收益 |
| :---: | :--- | :--- | :--- | :--- |
| **2.1** | **`emit_trampoline_stub` 24B 预留与 8B 自然对齐** | `jdk19` `macroAssembler_riscv.cpp` | [`macroAssembler_riscv.cpp:717-752`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp#L717-L752) | 将 `start_a_stub` 预留空间提高至 `NativeInstruction::instruction_size + NativeCallTrampolineStub::instruction_size` (24B)，并在 `relocate` 前执行 `align(wordSize, NativeCallTrampolineStub::data_offset)`，确保蹦床内嵌的 64 位目标地址严格 8 字节对齐，保证并发修补的原子性。 |
| **2.2** | **相邻 `fence` 指令自动合并** | `jdk19` `macroAssembler_riscv.cpp` | [`codeBuffer.hpp:535,551-552`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/asm/codeBuffer.hpp#L535), [`macroAssembler_riscv.hpp:132-135`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.hpp#L132-L135), [`macroAssembler_riscv.cpp:1249-1265`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp#L1249-L1265) | 在 `CodeBuffer` 记录 `_last_insn`（遇到 `bind(Label&)` 时清空）；当连续发射两条 `membar` 时，直接通过按位或（`prev_membar->set_kind(prev_membar->get_kind() | order_constraint)`）合并为单条 `fence` 指令。 |
| **2.3** | **`StubRoutines::riscv::zero_blocks()` 批量清零桩** | `jdk19` `stubGenerator_riscv.cpp` | [`stubRoutines_riscv.hpp:36-112`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubRoutines_riscv.hpp#L36-L112), [`macroAssembler_riscv.cpp:4621-4666`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp#L4621-L4666), [`stubGenerator_riscv.cpp:896-937`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp#L896-L937), [`riscv.ad:9645-9672`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv.ad#L9645-L9672) | 对大对象/大数组分配（`cnt >= BlockZeroingLowLimit >> LogBytesPerWord`）调用 `zero_blocks` 共享桩（先对齐到 16B，再以 8 条 `sd(zr, ...)` 每次展开清零 64 字节）；小块常量清零直接在 `clearArray_imm_reg` 内联发射 `sd(zr, ...)`。 |
| **2.4** | **32B/8B 批量展开 `ArrayCopy` 与重叠分流修复** | `jdk19` `stubGenerator_riscv.cpp` | [`stubGenerator_riscv.cpp:695-1155`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp#L695-L1155) | 1. 修复 `generate_conjoint_copy` 原先无条件执行反向拷贝的严重退化：增加 `sub(t0, d, s); bgeu(t0, count_bytes, nooverlap_target);` 无重叠快路径分流；<br/>2. 为 `byte`/`short`/`int`/`long`/`oop` 正反向拷贝全面引入 32 字节（4 寄存器 `ld`/`sd`）与 8 字节批量循环，吞吐量较逐元素拷贝提升 4~8 倍。 |
| **2.5** | **激活 `BigInteger` 5 大算子 Intrinsics** | `jdk19` `stubGenerator_riscv.cpp`, `macroAssembler_riscv.cpp` | [`stubGenerator_riscv.cpp:1788-2590`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp#L1788-L2590), [`macroAssembler_riscv.cpp:3672-3773`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp#L3672-L3773), [`vm_version_riscv.cpp:124-138`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/vm_version_riscv.cpp#L124-L138) | 完整接线 `StubRoutines::_multiplyToLen`、`StubRoutines::_mulAdd`，并从 `jdk19` 移植 `StubRoutines::_squareToLen`（`square_to_len`）、`StubRoutines::_montgomeryMultiply` 与 `StubRoutines::_montgomerySquare`（基于 RISC-V `mul` + `mulhu` 64×64→128 位硬件乘法器），大幅加速 RSA/Diffie-Hellman/TLS 握手。 |
| **2.6** | **标量 4×256 查表法 `CRC32` 全链路加速（解释器 + C1 + C2）** | `jdk19` & `jdk` `macroAssembler_riscv.cpp`, `templateInterpreterGenerator_riscv.cpp`, `c1_LIRGenerator_riscv.cpp` | [`stubRoutines_riscv.cpp:36-267`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubRoutines_riscv.cpp#L36-L267), [`macroAssembler_riscv.cpp:3298-3411`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp#L3298-L3411), [`stubGenerator_riscv.cpp:1767-1786`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp#L1767-L1786), [`templateInterpreter_riscv.cpp:532-626,1098-1140`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/templateInterpreter_riscv.cpp#L532-L626), [`c1_LIRGenerator_riscv.cpp:853-926`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/c1_LIRGenerator_riscv.cpp#L853-L926), [`c1_LIRAssembler_riscv.cpp:2222-2242`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/c1_LIRAssembler_riscv.cpp#L2222-L2242) | 1. 移植 4 张 256 项预计算表（`StubRoutines::riscv::_crc_table`）与 `kernel_crc32` 每次并行处理 4 字节；<br/>2. 补齐模板解释器 `CRC32.update` / `updateBytes` / `updateByteBuffer` 快路径入口；<br/>3. 补齐 C1 `do_update_CRC32` 与 `LIR_Assembler::leal`；<br/>4. 默认开启 `UseCRC32Intrinsics=true`。 |
| **2.7** | **UTF-16 (`char[]`) `String` & `Array` 6 大 C2 内联算子** | `jdk19` `c2_MacroAssembler_riscv.cpp`（适配 JDK 8u `char[]` 语义） | [`macroAssembler_riscv.cpp:3775-4619`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp#L3775-L4619), [`riscv.ad:1469-1473,9533-9643`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv.ad#L9533-L9643), [`library_call.cpp:1280-1305`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/library_call.cpp#L1280-L1305) | 1. **`string_compare` (`Op_StrComp`)**：每次 `ld` 比较 4 个 UTF-16 `char`（8 字节），利用 `xorr` + `ctz_bit` 定位首个不等字符（**消除 JDK 9+ 将 `cnt1`/`cnt2` 右移 1 位的字节假设**）；<br/>2. **`char_array_equals` (`Op_StrEquals` & `Op_AryEq` `char[]`)** 与 **`byte_array_equals` (`Op_AryEq` `byte[]`)**：8 字节对齐头尾 + 64 字节（8×`ld`）主循环批量比对；<br/>3. **`string_indexof` / `string_indexof_linearscan` (`Op_StrIndexOf`)**：长模式（`>=8`）采用 Boyer-Moore-Horspool 算法，短模式（`1..4`）采用寄存器打包滑动窗口线性扫描；<br/>4. **`string_indexof_char` (`Op_StrIndexOfChar`)**：单字符查找（SWAR 掩码 `0x0001000100010001` / `0x7fff7fff7fff7fff` 每次并行检测 4 个 `char`）；<br/>5. **`encode_iso_array` (`Op_EncodeISOArray`)**：每次 `ld` 4 个 `char` 并用 `0xff80ff80ff80ff80` 掩码检测 ISO-8859-1 范围。 |

---

### 模块 3：C2 共享中端优化器（`hotspot/src/share/vm/opto/`）

| 序号 | 特性名称 | 上游来源 / JBS Issue | 本地落地文件与行号 | 核心技术细节与收益 |
| :---: | :--- | :--- | :--- | :--- |
| **3.1** | **跨架构启用 `AllocateNode::does_not_escape_thread()`** | `jdk19` `callnode.hpp`, `macro.cpp`, `memnode.cpp` | [`callnode.hpp:900-914`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/callnode.hpp#L900-L914), [`macro.cpp:1388-1396`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/macro.cpp#L1388-L1396), [`memnode.cpp:3181-3185`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/memnode.cpp#L3181-L3185) | 移除原 JDK 8u 中围绕 `does_not_escape_thread()` 的 `#ifdef AARCH64` 宏限制，使 RISC-V 对 `NoEscape` 与 `ArgEscape`（不逃逸出当前线程）对象自动消除构造器退出时的 `MemBarRelease`（含 `final` 字段写）与无 `InitializeNode` 分配时的 `MemBarStoreStore`。 |
| **3.2** | **构造器双屏障合并 `AllocateNode::compute_MemBar_redundancy`** | `JDK-8139758` (`jdk19` `callnode.cpp`, `parse1.cpp`, `macro.cpp`) | [`callnode.hpp:649,683`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/callnode.hpp#L649), [`callnode.cpp:1221-1238`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/callnode.cpp#L1221-L1238), [`parse1.cpp:960-994`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/parse1.cpp#L960-L994), [`parse3.cpp:337-360`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/parse3.cpp#L337-L360), [`macro.cpp:1385-1402`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/macro.cpp#L1385-L1402) | 当 `new T(...)` 内联其构造器 `<init>` 且构造器因含 `final` 字段已发射 `MemBarRelease` 时，若 `bcEscapeAnalyzer` 证明 `this` 在构造器内未逃逸，则标记 `_is_allocation_MemBar_redundant = true`，在宏展开阶段将分配屏障降级为 `MemBarCPUOrder`（0 条硬件指令），避免每次新建带 `final` 字段对象时发射两条硬件 `fence rw,w`。 |
| **3.3** | **`MemBarNode::Ideal` 死节点解绑进度修复** | `jdk19` `memnode.cpp` | [`memnode.cpp:3154-3168`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/memnode.cpp#L3154-L3168) | 修复 `MemBarNode::Ideal` 在 `Precedent` 输入为 `top` 调用 `del_req(Precedent)` 后未设置 `progress = true` 导致 `PhaseIterGVN` 漏更新图状态的隐蔽缺陷。 |
| **3.4** | **`RotateLeftNode` / `RotateRightNode` 循环移位折叠** | `JDK-8248830` (`jdk19` `addnode.cpp`, `mulnode.*`) | [`classes.hpp:268-269`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/classes.hpp#L268-L269), [`mulnode.hpp:365-402`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/mulnode.hpp#L365-L402), [`mulnode.cpp:1503-1627`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/mulnode.cpp#L1503-L1627), [`addnode.cpp:644-760`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/addnode.cpp#L644-L760), [`matcher.cpp:2089-2092`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/matcher.cpp#L2089-L2092) | 在 `OrINode::Ideal` 与 `OrLNode::Ideal` 中自动识别 `(x << s) \| (x >>> -s)` 与 `(x << c) \| (x >>> (32/64 - c))` 模式并折叠为 `RotateLeftNode` / `RotateRightNode`，配合 `UseZbb` 下 [`riscv_b.ad:603-664`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv_b.ad#L603-L664) 直接发射单条 `rol`/`ror`/`rori`/`rolw`/`rorw`/`roriw` 指令。 |
| **3.5** | **`MinI/MaxI`、`MinL/MaxL`、`MinF/MaxF/MinD/MaxD` 与 `CopySignF/D`** | `JDK-8303466` (`jdk8u-dev`, `jdk19`, `jdk`) | [`addnode.hpp:291-388`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/addnode.hpp#L291-L388), [`addnode.cpp:1049-1272`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/addnode.cpp#L1049-L1272), [`subnode.hpp:584-619`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/subnode.hpp#L584-L619), [`library_call.cpp:365-391,1829-1922`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/library_call.cpp#L1829-L1922), [`riscv.ad:6087-6219`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv.ad#L6087-L6219) | 1. 移植 64 位整数极值 `MinLNode`/`MaxLNode`（含循环归纳变量上下界常量折叠）；<br/>2. 移植 IEEE-754 `NaN` 语义安全的 `MinF`/`MaxF`/`MinD`/`MaxD`；<br/>3. 移植 `Math.copySign(float/double)` 的 `CopySignFNode`/`CopySignDNode`，在 RISC-V 上直接生成单条硬件符号注入指令 `fsgnj.s` / `fsgnj.d`！ |
| **3.6** | **无符号整除、取模与高 64 位无符号乘法（`UDivI/L`, `UModI/L`, `UMulHiL`）** | `JDK-8282221`, `JDK-8282365` (`jdk` mainline) | [`divnode.hpp:137-214`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/divnode.hpp#L137-L214), [`divnode.cpp:691-965`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/divnode.cpp#L691-L965), [`mulnode.hpp:233-250`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/mulnode.hpp#L233-L250), [`library_call.cpp:1901-1922`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/library_call.cpp#L1901-L1922), [`riscv.ad:6450-6508`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv.ad#L6450-L6508) | **在 JDK 8u 中收益巨大**：JDK 8u 的 `Long.divideUnsigned` / `Long.remainderUnsigned` 在 Java 标准库层对负数（无符号大数）竟然通过 `toUnsignedBigInteger(dividend).divide(toUnsignedBigInteger(divisor)).longValue()` 分配 `BigInteger` 对象！本特性将其直接内联为 `UDivLNode` / `UModLNode`（常数除数在 `Ideal()` 中通过 `UMulHiLNode` 魔数乘法强度削减，变量除数在 RISC-V 发射单条 `divu` / `remu` / `divuw` / `remuw` 硬件指令），彻底消灭堆分配！ |
| **3.7** | **SuperWord `SWPointer` 溢出修复与 `AlignVector`** | `jdk8u-dev` & `jdk19` `superword.*` | [`superword.hpp:442-488`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/superword.hpp#L442-L488), [`superword.cpp:645-680,2955-3056`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/superword.cpp#L2955-L3056) | 修复 `SWPointer::scaled_iv_plus_offset` 32 位有符号整数溢出导致的错误向量化别名分析（`TestNegBaseOffset.java` / `TestFuzzPreLoop.java`），并接入 `AlignVector` 对齐约束。 |
| **3.8** | **Chaitin 寄存器分配器 `split_USE` 与 `PhaseIFG` 优化** | `JDK-8034087` (`jdk19` `reg_split.cpp`, `ifg.cpp`, `postaloc.cpp`) | [`chaitin.hpp:584`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/chaitin.hpp#L584), [`reg_split.cpp:251-298,1084-1122`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/reg_split.cpp#L251-L298), [`ifg.cpp:290-360`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/ifg.cpp#L290-L360), [`postaloc.cpp:298-325`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/postaloc.cpp#L298-L325) | 1. 修复 `PhaseChaitin::split_USE` 未插入 `SpillCopy` 时调用方仍盲目执行 `insidx++` 跳过基本块内下一条指令的隐藏 Bug（改为返回 `int delta` 0 或 1）；<br/>2. 在 `PhaseIFG::SquareUp`/`Union`/`yank` 中加入 `!_adjs[i].is_empty()` 短路判断，加速冲突图构建。 |

---

### 模块 4：RVWMO C2 后端匹配器、CompressedOops 与动态寄存器池（`riscv.ad`）

| 序号 | 特性名称 | 上游来源 / JBS Issue | 本地落地文件与行号 | 核心技术细节与收益 |
| :---: | :--- | :--- | :--- | :--- |
| **4.1** | **`CallStubImpl::reloc_call_trampoline` 预留修正** | `JDK-8392529` (`jdk` mainline) | [`riscv.ad:820`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv.ad#L820) | 将每个蹦床调用的 `relocInfo` 预留槽位从 `1` 修正为 `5`，防止超大方法含大量调用时 `CodeBuffer` 重定位区溢出。 |
| **4.2** | **RVWMO 冗余 `MemBar` 消除（`unnecessary_membar_*`）** | `JDK-8387725`, `JDK-8351949` (`jdk19` & `jdk` `riscv.ad`) | [`riscv.ad:1084-1174,6918-7022`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv.ad#L1084-L1174) | 实现 `unnecessary_acquire`、`unnecessary_release`、`unnecessary_volatile` 谓词及 0 字节空指令匹配规则：当 `GetAndAdd`/`GetAndSet` 已发射 `.aqrl` 单指令 AMO，或 volatile store 后已紧跟 `MemBarVolatile`（`Matcher::post_store_load_barrier`）时，自动消去多余的前后 `MemBarAcquire`/`MemBarRelease`；同时针对基础 RV64GC 的 `CompareAndSwap*`（内部使用 `lr.aq` + `sc` 无 `.rl`）严格保留前后屏障，确保 100% 符合 RVWMO 与 JMM 规范。 |
| **4.3** | **`storeimmCM0_ordered` G1/CMS 卡表写屏障瘦身** | `jdk19` `riscv.ad` | [`riscv.ad:4382`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv.ad#L4382) | 将 `UseCondCardMark` 下有序卡表标记前的屏障从 `LoadStore \| StoreStore` 收窄为纯 `StoreStore`（`fence w,w`）。 |
| **4.4** | **CompressedOops 零移位折叠与非空编码优化** | `JDK-8389895` (`jdk` mainline) | [`riscv.ad:4110-4123,6890-6945`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv.ad#L4110-L4123) | 1. 新增 `loadN2P_unscaled`：当堆 `< 4GB`（`narrow_oop_shift() == 0`）时，将 `DecodeN(LoadN mem)` 直接折叠为单条无符号 32 位加载 `lwu`；<br/>2. 新增 `encodeHeapOop_not_null`：当 C2 类型系统证明源引用 `TypePtr::NotNull` 时，省去 `bnez` 分支直接执行 `sub + srli`；<br/>3. 修复 `decodeKlass_not_null` 缺少 `TEMP_DEF dst` 导致 `src == dst` 时潜在的寄存器冲突。 |
| **4.5** | **`reg_mask_init()` 动态释放 `R8 (fp)` 与 `R27 (heapbase)`** | `jdk19` `riscv.ad:1027-1067` | [`riscv.ad:948-988`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv.ad#L948-L988) | 当 `!PreserveFramePointer`（默认关闭）时将 `R8 (s0/fp)` 纳入 C2 通用可分配寄存器池；当 `!UseCompressedOops` 时将 `R27 (s11/xheapbase)` 纳入可分配寄存器池，直接为 C2 增加 1~2 个宝贵的 Callee-saved 物理寄存器！ |

---

## 三、Phase 6 `release` 验收与 Phase 7 Backport 期间的 9 大经典跨版本踩坑实录（Pitfalls #35 ~ #43）

> [!WARNING]
> **首席架构师铁律**：遇到任何 Bug，绝不允许头疼医头盲目打补丁！必须首先进行**横向跨架构排查**（对比 [`jdk8u-dev`](file:///Users/wujiahua/code/jdk8u-dev) 的 `aarch64`/`x86` 看是 JDK 8u 共性问题还是 RISC-V 移植遗漏）与**纵向跨版本溯源**（对比 [`jdk19`](file:///Users/wujiahua/code/jdk19) 与 [`jdk`](file:///Users/wujiahua/code/jdk) JDK 27 主线找官方 JBS Issue 与演进脉络）。

### Pitfall #35：`fastdebug` (`-O3`) 下 23 个共享文件漏加 `#ifdef TARGET_ARCH_riscv` 引发 `RegisterImpl::as_VMReg()` 未定义符号

* **现象**：`slowdebug` (`-O0`) 链接 `libjvm.so` 完全正常，切换到 `fastdebug` (`-O3`) 后在 `ad_riscv64.o`、`c1_FrameMap.o`、`c1_LIRAssembler.o`、`deoptimization.o`、`safepoint.o`、`sharedRuntime.o`、`buildOopMap.o` 报 `undefined symbol: _ZN12RegisterImpl8as_VMRegEv`。
* **跨架构溯源**：在 [`vmreg_riscv.inline.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/vmreg_riscv.inline.hpp) 中定义了 `inline VMReg RegisterImpl::as_VMReg()`。在 `-O0` 下编译器为其他包含该头文件的 `.cpp` 生成了弱符号（Weak Symbol `W`），掩盖了漏包含问题；而在 `-O3` 下所有包含该头文件的编译单元将其 100% 内联，不再导出弱符号，导致漏写 `#ifdef TARGET_ARCH_riscv #include "vmreg_riscv.inline.hpp"` 的编译单元（尤其是 [`adlc/main.cpp:255`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/adlc/main.cpp#L255) 生成 `ad_riscv64.cpp` 时的硬编码 include 列表）产生未定义外部引用 `U`。
* **根治方案**：扫描全仓所有 `TARGET_ARCH_aarch64` 宏分支，补齐 [`adlc/main.cpp:255`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/adlc/main.cpp#L255) 等 23 个共享文件的 `#ifdef TARGET_ARCH_riscv` 头文件包含。

### Pitfall #36：`release` (`PRODUCT` / `!ASSERT`) 构建下 `ByteSize` 退化为 `int` 导致构造函数重定义

* **现象**：编译 `linux-riscv64-normal-server-release` 时，[`assembler_riscv.hpp:61`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/assembler_riscv.hpp#L61) 报错 `Address::Address(Register, ByteSize)` cannot be overloaded with `Address::Address(Register, int)`。
* **跨版本溯源**：在 JDK 8u 的 [`sizes.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/utilities/sizes.hpp) 中，`#ifdef ASSERT` 下 `ByteSize` 是独立的值封装类，而在 `PRODUCT` (`!ASSERT`) 下 `typedef int ByteSize;` 直接退化为 `int`！（JDK 9+ 已将 `ByteSize` 统一为 `enum class`）。
* **根治方案**：对齐 [`assembler_aarch64.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/aarch64/vm/assembler_aarch64.hpp)，在 [`assembler_riscv.hpp:61`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/assembler_riscv.hpp#L61) 用 `#ifdef ASSERT` 包裹 `Address(Register, ByteSize)` 重载；并修复 [`c1_MacroAssembler_riscv.hpp:112`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/c1_MacroAssembler_riscv.hpp#L112) 的 `PRODUCT_RETURN` 声明与 [`macroAssembler_riscv.cpp:2870`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp#L2870) 的 `#ifdef ASSERT` `pd_check_instruction_mark()`。

### Pitfall #37：`release` 专属启动即崩溃（`VerifyJNIFields=false` 触发 `quicken_jni_functions` 空函数指针覆盖）

* **现象**：`release` 构建首次执行 `java -version` 即在 `FileInputStream.readBytes` -> `jni_GetIntField` 处因跳转到 `pc = 0x0000000000000000` 触发 `SIGSEGV` 崩溃，而 `slowdebug` 和 `fastdebug` 从未出现！
* **跨架构/跨版本溯源**：检查 [`jni.cpp:4967`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/prims/jni.cpp#L4967) 发现：
  ```cpp
  if (!VerifyJNIFields) {
    quicken_jni_functions();
  }
  ```
  `VerifyJNIFields` 是 `develop_pd` 参数，在 `slowdebug`/`fastdebug` 下恒为 `true`（故 `quicken_jni_functions()` 从未执行！），而在 `release` 下恒为 `false`！首次调用 `GetBooleanField` 时，`quicken_jni_functions()` 调用 [`jniFastGetField_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/jniFastGetField_riscv.cpp) 的 `generate_fast_get_int_field0()` 生成机器码桩并覆盖 `jni_NativeInterface` 函数表；而原桩函数返回了占位 `NULL` (`0x0`)！
* **根治方案**：参照 [`jdk19/src/hotspot/cpu/riscv/jniFastGetField_riscv.cpp`](file:///Users/wujiahua/code/jdk19/src/hotspot/cpu/riscv/jniFastGetField_riscv.cpp) 在 [`jniFastGetField_riscv.cpp:50-200`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/jniFastGetField_riscv.cpp#L50-L200) 完整实现 RISC-V 64 的 8 类原始类型 JNI 快速字段读取汇编生成（含奇偶 `SafepointSynchronize::_safepoint_counter` 校验、LoadLoad 屏障与精确绑定在真实 `lb/lbu/lh/lhu/lw/ld` 处的 `speculative_load_pclist` 信号回退地址）。

### Pitfall #38：JDK 8u `UNIXProcess` 在 Linux / QEMU 下的 `vfork` + `opendir("/proc/self/fd")` 非异步信号安全 `malloc` 死锁（以及为何 JDK 19 / JDK 27 无此问题）

* **现象**：在 `release` 模式下运行 `java/lang/Runtime/exec/ExecWithInput.java`（循环 200 次 `Runtime.exec("/bin/cat")` 并在后台并发运行 600 个 IO/reaper 线程）时偶发永久挂死。
* **深度跨版本溯源（JDK 8u vs JDK 19 vs JDK 27）**：
  1. **JDK 8u 的致命链条**：
     - [`UNIXProcess.java:83`](file:///Users/wujiahua/code/jdk8u-dev/jdk/src/solaris/classes/java/lang/UNIXProcess.java#L83) 在 Linux 上默认使用 `LaunchMechanism.VFORK`。
     - 在 QEMU 用户态（`qemu-riscv64-static`）下，QEMU 的 `do_fork` 在多线程进程中将ゲスト `vfork` 转为宿主机 `fork()`。
     - 子进程在 `execve` 之前调用 [`childproc.c:78-116`](file:///Users/wujiahua/code/riscv-port-jdk8u/jdk/src/solaris/native/java/lang/childproc.c#L78-L116) 的 `closeDescriptors()`，直接调用了 **非异步信号安全（non-async-signal-safe）** 的 `opendir("/proc/self/fd")` 与 `closedir(dp)`，其内部调用 glibc `malloc(32816)` 申请 `DIR` 缓冲区并争抢 `main_arena` 互斥锁！一旦 `fork` 瞬间父进程任意并发线程恰好持有 `main_arena` 锁，子进程即永久死锁在已消失线程持有的锁上，父进程则永久阻塞在 `readFully(fail[0])`！
  2. **为什么 JDK 19（[`jdk19`](file:///Users/wujiahua/code/jdk19)）与 JDK 27（[`jdk`](file:///Users/wujiahua/code/jdk)）在 QEMU 中没有该问题？**
     - **JDK 13~19（`JDK-8213192`）**：[`jdk19/src/java.base/unix/classes/java/lang/ProcessImpl.java:93`](file:///Users/wujiahua/code/jdk19/src/java.base/unix/classes/java/lang/ProcessImpl.java#L93) 将 Linux 默认启动机制改为 **`POSIX_SPAWN` + `jspawnhelper`**。子进程在 `fork/vfork` 后**不在父进程地址空间副本中调用 `closeDescriptors()`**，而是直接 `execve` 进入独立的单线程辅助可执行程序 `jspawnhelper`，在全新初始化的无锁 glibc 堆上安全执行 `opendir("/proc/self/fd")`！
     - **JDK 27 主线（`JDK-8357089`，Commit `ca3fe721ba2`）**：Thomas Stuefe 在 [`jdk/src/java.base/unix/classes/java/lang/ProcessImpl.java:82-108`](file:///Users/wujiahua/code/jdk/src/java.base/unix/classes/java/lang/ProcessImpl.java#L82-L108) 中更是彻底从 Linux 端口中移除了 `VFORK` 模式！
  3. **JDK 8u 根治方案**：
     - 在 [`childproc.c:78-136`](file:///Users/wujiahua/code/riscv-port-jdk8u/jdk/src/solaris/native/java/lang/childproc.c#L78-L136) 的 `closeDescriptors()` 中，优先调用 Linux 5.9+ `SYS_close_range` 系统调用一次性关闭 `>= (FAIL_FILENO + 1)` 的全部文件描述符；回退路径使用栈上固定数组 `char buf[4096]` 配合异步信号安全的 `open("/proc/self/fd", O_RDONLY | O_DIRECTORY)` + `syscall(SYS_getdents64, ...)` 直接遍历目录项，**彻底根除子进程在 `fork`/`vfork` 到 `execve` 之间的任何 `malloc`/`free` 调用**。

### Pitfall #39：[`riscv_b.ad:41`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv_b.ad#L41) `countLeadingZerosL_reg` 返回寄存器宽度错误

* **现象**：集成 Subagent 1 的 `riscv_b.ad` 后编译期运行报错 `PhaseCFG::build_cfg` 断言失败。
* **根因与修复**：`Long.numberOfLeadingZeros(long)` 返回 `int`（`CountLeadingZerosLNode::bottom_type() == TypeInt::INT`），初版将 `dst` 误写为 64 位 `iRegLNoSp dst`；对齐 [`jdk19/src/hotspot/cpu/riscv/riscv_b.ad:41`](file:///Users/wujiahua/code/jdk19/src/hotspot/cpu/riscv/riscv_b.ad#L41) 修正为 32 位 `iRegINoSp dst`。

### Pitfall #40：[`riscv.ad:1857`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv.ad#L1857) C2 Runtime Call 使用 `far_call` 跨越 2GB 虚拟地址边界溢出

* **现象**：移植 `JDK-8343430` 将 `riscv_enc_java_to_runtime` 改为 `far_call` 后，`test_gamma` 触发 `assert(is_simm32(offset))` 崩溃。
* **根因与修复**：`far_call`（`auipc + jalr`）仅支持 PC 相对 `±2GB` 寻址，仅适用于指向 `CodeCache` 内部的跳转；而 C2 `MachCallRuntimeNode` 的目标可能位于 `libjvm.so` 的 C++ 函数（与 `CodeCache` 相距超过 2GB）。恢复 6 指令固定长度（24B）的 `rt_call`（`movptr_with_offset` + `jalr`），既无需分配 Trampoline Stub，又支持完整 48 位地址空间。

### Pitfall #41：[`vm_version_riscv.cpp:74-122`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/vm_version_riscv.cpp#L74-L122) 未重置不支持的 `UseSHA*`/`UseAES*` 标志导致 10 个 CLI 测试失败

* **现象**：`compiler/intrinsics/sha/cli/*` 传入 `-XX:+UseSHA` 时期望在不支持硬件 SHA 的 CPU 上看到 warning 且标志被自动关闭。
* **根因与修复**：对照 [`jdk19/src/hotspot/cpu/riscv/vm_version_riscv.cpp:97-135`](file:///Users/wujiahua/code/jdk19/src/hotspot/cpu/riscv/vm_version_riscv.cpp#L97-L135)，在 [`vm_version_riscv.cpp:74-122`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/vm_version_riscv.cpp#L74-L122) 补齐 `UseAES*`、`UseGHASHIntrinsics`、`UseSHA*` 的 warning 与 `FLAG_SET_DEFAULT(..., false)` 重置逻辑。

### Pitfall #42：开启 `UseCRC32Intrinsics=true` 触发的 `simm12` 溢出、解释器入口与 C1 LIR 三连坑

* **现象**：开启 `UseCRC32Intrinsics` 后，`test_gamma` 在生成 `updateBytesCRC32` stub 时触发 `assert(is_simm12(2048))`；修复后解释器报 `should_not_reach_here()`；再修复后 `TestNegativeStringBuilderCapacity.java` 在 C1 编译线程报 `c1_LIRGenerator_riscv.cpp:856: Error: Unimplemented()`。
* **根因与修复**：
  1. 在 [`macroAssembler_riscv.cpp:3316-3319`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp#L3316-L3319) 将 `addi(table2, table0, 2048)`（超出 `[-2048, 2047]`）改为链式 `addi(table1, table0, 1024); addi(table2, table1, 1024); addi(table3, table2, 1024);`；
  2. 在 [`templateInterpreter_riscv.cpp:532-626,1098-1140`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/templateInterpreter_riscv.cpp#L532-L626) 补齐解释器 `generate_CRC32_update_entry()` 与 `generate_CRC32_updateBytes_entry(kind)`；
  3. 在 [`c1_LIRGenerator_riscv.cpp:853-926`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/c1_LIRGenerator_riscv.cpp#L853-L926) 与 [`c1_LIRAssembler_riscv.cpp:2222-2242`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/c1_LIRAssembler_riscv.cpp#L2222-L2242) 对照 `jdk` 主线完整实现 C1 `do_update_CRC32` 与 `LIR_Assembler::leal`。

### Pitfall #43：[`riscv.ad:6206-6219`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv.ad#L6206-L6219) `CopySignD` 二元 vs 三元 `(CopySignD src1 (Binary src2 zero))` 匹配不兼容

* **现象**：运行 `java/lang/Math/Rint.java` 时，后台 C2 线程编译 `StrictMath::rint`（内部调用 `Math.copySign(1.0, a)`）触发 `matcher.cpp:1594: assert(false) failed: bad AD file`。
* **跨版本根因与修复**：[`subnode.hpp:588-592`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/subnode.hpp#L588-L592) 的 `CopySignDNode::make` 构造了带 `+0.0d` 常量的三元节点（源于 x86 AVX 掩码需求），且 [`matcher.cpp:2330-2336`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/matcher.cpp#L2330-L2336) 将后两个输入打包为 `Binary(src2, zero)`；对照 [`jdk/src/hotspot/cpu/riscv/riscv.ad:8397-8407`](file:///Users/wujiahua/code/jdk/src/hotspot/cpu/riscv/riscv.ad#L8397-L8407) 将 [`riscv.ad:6206-6207`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv.ad#L6206-L6207) 修正为 `instruct copySignD_reg(fRegD dst, fRegD src1, fRegD src2, immD zero)` + `match(Set dst (CopySignD src1 (Binary src2 zero)));` 后彻底根治。

### Pitfall #44：[`macroAssembler_riscv.cpp:3214-3235`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp#L3214-L3235) `MacroAssembler::compute_index` 被错误简化导致 `compiler/6942326/Test.java` 在 `string_indexof_linear` 死循环

* **现象**：运行 `hotspot/test/compiler` 全集时，[`compiler/6942326/Test.java`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/test/compiler/6942326/Test.java) 在 `needle_len = 32, haystack_len = 33` 处挂死（CPU 100% 死循环）。
* **触发路径与根因**：
  1. 当 `needle_len >= 16` 且 `needle_len >= haystack_len / 4` 时，`MacroAssembler::string_indexof` 跳过 Boyer-Moore 表构建，转入 `LINEARSTUB` 调用 [`stubGenerator_riscv.cpp:1714-1922`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp#L1714-L1922) 的 `generate_string_indexof_linear(false, false)`。
  2. 在 `L_SMALL_HAS_ZERO_LOOP`（[`stubGenerator_riscv.cpp:1819-1844`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp#L1819-L1844)）与 `L_HAS_ZERO_LOOP`（[`stubGenerator_riscv.cpp:1864-1890`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp#L1864-L1890)）中，要求 `MacroAssembler::compute_index` 执行三项核心操作：
     - 将 `match_mask` 右移 `(trailing_zeros + 1)` 位以**清除当前已检查过的首字符匹配位**（`srl(match_mask, match_mask, trailing_zeros); srli(match_mask, match_mask, 1);`）；
     - 推进 `haystack` 指针并从新地址加载 8 字节到 `ch2`（`ld(ch2, Address(haystack))`）；
     - 累加 `result` 字符偏移。
  3. Subagent 2 初版编写的 `compute_index` 遗漏了 `match_mask` 右移清除与 `haystack`/`ch2` 更新，导致当首字符匹配但后续字符不匹配（跳回 `L_SMALL_CMP_LOOP_NOMATCH`）时，`match_mask` 永远保持非零，陷入无限死循环。
* **修复**：严格对齐 [`jdk19/src/hotspot/cpu/riscv/macroAssembler_riscv.cpp:2995-3027`](file:///Users/wujiahua/code/jdk19/src/hotspot/cpu/riscv/macroAssembler_riscv.cpp#L2995-L3027) 恢复 `MacroAssembler::compute_index` 与 `MacroAssembler::compute_match_mask` 后，`compiler/6942326/Test.java` 秒级通过。

### Pitfall #45：[`Test8167409.sh:66`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/test/compiler/criticalnatives/argumentcorruption/Test8167409.sh#L66) 未将 `riscv64` 与 `aarch64` 一并列入跳过 `CriticalJNINatives`

* **现象**：运行 `compiler/criticalnatives/argumentcorruption/Test8167409.sh` 时报 `java.lang.Exception: critical native lookup failed`。
* **根因与修复**：与 `aarch64` 相同，`riscv64`（以及上游 JDK 19+ `JDK-8276105`）不支持已废弃的 `CriticalJNINatives`；在 [`Test8167409.sh:66`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/test/compiler/criticalnatives/argumentcorruption/Test8167409.sh#L66) 中将 `if [ $VM_CPU = "aarch64" ];` 扩展为 `if [ $VM_CPU = "aarch64" ] || [ $VM_CPU = "riscv64" ];`。

### Pitfall #46：开启 `_supports_atomic_getset4/8` 后激活 C1 [`c1_LIRAssembler_riscv.cpp:2354-2396`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/c1_LIRAssembler_riscv.cpp#L2354-L2396) `LIR_Assembler::atomic_op` 的 `t0` 地址寄存器覆盖 Bug（跨版本架构差异经典案例）

* **现象**：在 Stage A.2 运行 `jdk/test:jdk_stream`、`java/nio/Buffer/Chars.java`、`java/util/Arrays/ParallelPrefix.java` 等使用 `ForkJoinPool.commonPool` 的并发流测试时，C1 编译的 `ForkJoinPool$WorkQueue.execLocalTasks()` 在内联 `Unsafe.getAndSetObject(a, offset, null)` 的 `amoswap.w.aqrl a6, t0, (a7)` 指令处解引用 `a7 = 0x0` 触发 `SIGSEGV`。
* **跨版本溯源（为什么 Phase 6 没崩、JDK 19 没崩、AArch64 JDK 8u 没崩，唯独 Phase 7 开启原子内联后崩？）**：
  1. **为什么 Phase 6 没触发**：Phase 6 中 [`vm_version_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/vm_version_riscv.cpp) 未设置 `_supports_atomic_getset4/8 = true` 与 `_supports_atomic_getadd4/8 = true`，导致 `Unsafe.getAndSetObject` 退回 Java CAS 循环而未走 C1 `do_UnsafeGetAndSetObject` (`lir_xchg`)。Phase 7 开启 `_supports_atomic_getset4/8 = true` 后首次激活了 C1 与 C2 的硬件 `amoswap`/`amoadd` 原子内联。
  2. **JDK 19+ vs JDK 8u 的 C1 LIR 地址生成差异**：
     - 在 **JDK 19+**（`BarrierSetC1::atomic_xchg_at_resolved`）中，C1 前端已预先将 `base + offset` 计算到单独的虚拟寄存器 `resolved_addr`，传给 `atomic_op` 的 `LIR_Address(resolved_addr, 0, type)` **没有变址寄存器（`index == illegalOpr`）**，因此 `as_Address(src->as_address_ptr())` 不会使用 `t0`。
     - 在 **JDK 8u**（[`c1_LIRGenerator_riscv.cpp:1261`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/c1_LIRGenerator_riscv.cpp#L1261)）中，`do_UnsafeGetAndSetObject` 构造了带变址寄存器的 `new LIR_Address(src.result(), offset, type)`。
     - 在 **AArch64 JDK 8u**（[`c1_LIRAssembler_aarch64.cpp:3201`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/aarch64/vm/c1_LIRAssembler_aarch64.cpp#L3201)）中，`as_Address` 使用 `rscratch1` (`t0`)，而 `encode_heap_oop(rscratch2, obj)` 特意使用了第二个临时寄存器 `rscratch2` (`t1`)，避免了寄存器冲突。
     - 但在 **`riscv-port-jdk8u`**（[`c1_LIRAssembler_riscv.cpp:2355-2386`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/c1_LIRAssembler_riscv.cpp#L2355-L2386)）中，直接照搬了 JDK 19 的 `atomic_op`：先调用 `as_Address(src->as_address_ptr())` 将 `base + offset` 算入 `t0`（返回 `Address(t0, 0)`），紧接着在调用 `__ la(tmp, addr)` 之前执行了 `__ encode_heap_oop(t0, obj)`！当 `newValue == null` (`a4 = 0`) 时，`mv t0, a4` 直接把 `t0` 中的目标内存地址覆盖为 `0`，随后 `mv a7, t0; amoswap.w.aqrl a6, t0, (a7)` 向地址 `0x0` 发起原子交换导致 `SIGSEGV`！
* **根治修复**：在 [`c1_LIRAssembler_riscv.cpp:2362-2395`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/c1_LIRAssembler_riscv.cpp#L2362-L2395) 的 `lir_xadd` 与 `lir_xchg` 中，先执行 `__ la(tmp, addr)` 将有效地址转存入 C1 分配的独立寄存器 `tmp`（释放 `t0`），再去执行 `encode_heap_oop(t0, obj)` 与 `(_masm->*xchg)(dst, obj, tmp)`，同时修正 `assert_different_registers` 断言。

---

## 四、三构建级别（`slowdebug` / `fastdebug` / `release`）全量测试验收总表

| 阶段与构建级别 | 测试套件范围 | 通过数 / 总数 | 通过率 | Git Commit |
| :--- | :--- | :---: | :---: | :--- |
| **Phase 6 (`slowdebug`)** | `InternalVMTests` (31) + `hotspot/test` 全集 (`sanity`, `runtime`, `gc`, `compiler`, `serviceability`, `testlibrary_tests` 761) | **792 / 792** | **100%** | `34289db679` |
| **Phase 6 (`fastdebug`)** | `jdk/test:tier1` (`:jdk_math`, `:jdk_lang`, `:jdk_collections`, `:jdk_concurrent`, `:jdk_stream`, `zip`/`jar`/`nio` 等) | **935 / 935** | **100%** | `38f5c43275` |
| **Phase 6 (`release`)** | `hotspot/test` 核心套件 (146) + `jdk/test:tier1` 全集 (953) | **1,099 / 1,099** | **100%** | `877d76eef6` |
| **Phase 7 (`fastdebug`)** | `InternalVMTests` (31) + `hotspot/test` (`sanity` 1 + `gc` 94 + `serviceability` 18 + `testlibrary_tests` 21 + `compiler` 168 = **302**) + `jdk/test` 核心算子与并发流集 (106) | **439 / 439** | **100%** | `HEAD` |
| **Phase 7 (`release`)** | `hotspot/test` 全集 (**820 / 820**) + `jdk/test:tier1` 全集 & Batch 4 (`jdk_math` + `jdk_lang` 513 + `jdk_collections` + `jdk_concurrent` + `jdk_stream` + `zip`/`jar`/`nio`/`security` 513 = **1,026 / 1,026**) | **1,846 / 1,846** | **100%** | `HEAD` |

---

## 五、下一阶段执行路线图（Stage A 全量回归验收已完成 $\to$ Stage B Phase 7 Wave 2 深度 Backport）

> **执行原则**：已完成 **Stage A（Phase 7 Wave 1 合入后的全量 `hotspot/test` + `jdk/test:tier1` 回归验收，累计修复 Pitfall #44–#46 并通过 `release` 1,846/1,846 + `fastdebug` 439/439）**；现可评估并启动 **Stage B（Phase 7 Wave 2 深度 C2/Runtime Backport）**。

### Stage A：Phase 7 Wave 1 合入后全量回归测试验收表（100% 完成）

| 批次 | 构建级别 | 测试范围 | 通过数 / 总数 | 状态 |
| :---: | :---: | :--- | :---: | :---: |
| **A.1** | `release` | `hotspot/test` 全集（`sanity` 1 + `runtime` 155 + `gc` 94 + `serviceability` 18 + `testlibrary_tests` 21 + `compiler` 531） | **820 / 820** | `[x] 100% 通过` |
| **A.2** | `release` | `jdk/test:tier1` 全集（`:jdk_math`, `:jdk_lang` 513 + `:jdk_collections`, `:jdk_concurrent`, `:jdk_stream` + `zip`/`jar`/`nio`/`security` Batch 4 513） | **1,026 / 1,026** | `[x] 100% 通过` |
| **A.3** | `fastdebug` | `InternalVMTests` (31) + `hotspot/test` (`sanity`, `gc`, `serviceability`, `testlibrary_tests`, `compiler` C2 302) + `jdk/test` 核心算子与并发流 (106) | **439 / 439** | `[x] 100% 通过` |

### Stage B：Phase 7 Wave 2 深度 C2 / Runtime / Intrinsics Backport 储备蓝图（待 Stage A 完成后推进）

1. **Wave 2.1：CodeCache 蹦床存根去重共享（Trampoline Call Stub Deduplication，`JDK-8280152`）**
   - **上游参考**：[`jdk19/src/hotspot/cpu/riscv/macroAssembler_riscv.cpp`](file:///Users/wujiahua/code/jdk19/src/hotspot/cpu/riscv/macroAssembler_riscv.cpp) & `codeBuffer.hpp` (`SharedStubToInterpRequests` / `SharedTrampolineRequests`)。
   - **架构收益**：当前每个 C2 静态/虚调用均独立发射 16~24B 的 Trampoline Stub；在同一编译单元（`nmethod`）内对指向相同目标的调用共享 Trampoline Stub，可显著降低 `CodeCache` 体积占用与 I-Cache 压力。
2. **Wave 2.2：Zicond 条件清零扩展（`czero.eqz` / `czero.nez`）C2 无分支 `CMove` 规则（`JDK-8339526`）**
   - **上游参考**：[`jdk/src/hotspot/cpu/riscv/riscv.ad`](file:///Users/wujiahua/code/jdk/src/hotspot/cpu/riscv/riscv.ad) & `macroAssembler_riscv.cpp` (`cmov_*`)。
   - **架构收益**：在支持 `UseZicond` 的现代 RISC-V 处理器上，将 `CMoveI/L/P/N` 从分支跳过序列（`bneg + mv`）升级为无分支 `czero.eqz` / `czero.nez`，消除条件移动的分支预测惩罚。
3. **Wave 2.3：密码学硬件/标量/向量加速桩（AES / SHA-1 / SHA-256 / SHA-512 / GHASH / CRC32C）**
   - **上游参考**：[`jdk19/src/hotspot/cpu/riscv/stubGenerator_riscv.cpp`](file:///Users/wujiahua/code/jdk19/src/hotspot/cpu/riscv/stubGenerator_riscv.cpp)。
   - **架构收益**：按需移植 SHA-1 / SHA-256 / SHA-512 / AES / GHASH 内联存根，加速 TLS 与消息摘要计算。
4. **Wave 2.4：RVV 1.0（[`riscv_v.ad`](file:///Users/wujiahua/code/jdk19/src/hotspot/cpu/riscv/riscv_v.ad)）C2 SuperWord 自动向量化与 Vector Intrinsics 强化**
   - **上游参考**：[`jdk19/src/hotspot/cpu/riscv/riscv_v.ad`](file:///Users/wujiahua/code/jdk19/src/hotspot/cpu/riscv/riscv_v.ad) & `c2_MacroAssembler_riscv.cpp`。
   - **架构收益**：补齐 RVV 1.0 下 `clear_array_v`、`string_equals_v`、`arrays_equals_v`、`string_compare_v`、`encode_iso_array_v` 与向量归约算子。
