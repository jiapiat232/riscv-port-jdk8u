# 13. Phase 9 & 9.5 深度架构指南：C2 `MergeStores`、RVV 1.0 SuperWord 向量化、Vector Crypto 与向量化内联算子全景解析

> **文档定位**：本文档是 `riscv-port-jdk8u` 技术演进系列的第 13 篇核心文献，全面剖析 **Phase 9（C2 `MergeStores` 连续写合并、RVV 1.0 SuperWord 自动向量化、RVV Vector Crypto 密码学硬件加速）** 与 **Phase 9.5（RVV 1.0 + `Zvbc` `CRC32`、`ArrayCopy`、`ClearArray` 及 UTF-16 `String`/`Array` 向量化内联算子）** 的底层设计原理、指令编码、寄存器分配契约、JDK 8u 跨代适配陷阱以及实测验证。

---

## 目录

1. [架构总览与跨代向后移植设计哲学](#1-架构总览与跨代向后移植设计哲学)
2. [模块一：RISC-V Vector (`v0..v31`) 寄存器模型与 C2 RegMask 扩展](#2-模块一risc-v-vector-v0v31-寄存器模型与-c2-regmask-扩展)
3. [模块二：RVV 1.0 汇编器基础设施与 Vector Crypto (`Zvkned`/`Zvkg`/`Zvkb`/`Zvbb`/`Zvbc`) 指令编码](#3-模块二rvv-10-汇编器基础设施与-vector-crypto-zvknedzvkgzvkbzvbbzvbc-指令编码)
4. [模块三：JDK 23/25 `MergeStores` 连续存储合并优化与大端 `ReverseBytes` 折叠](#4-模块三jdk-2325-mergestores-连续存储合并优化与大端-reversebytes-折叠)
5. [模块四：C2 SuperWord 自动向量化与 `riscv_v.ad` 128-bit/64-bit 向量规则](#5-模块四c2-superword-自动向量化与-riscv_vad-128-bit64-bit-向量规则)
6. [模块五：RVV Vector Crypto 硬件加速桩（AES / CBC / CTR / GHASH）](#6-模块五rvv-vector-crypto-硬件加速桩aes--cbc--ctr--ghash)
7. [模块六：Phase 9.5 补齐——RVV + `Zvbc` `CRC32`、`copy_memory_v`、`clear_array_v` 与 UTF-16 字符串/数组向量化算子](#7-模块六phase-95-补齐rvv--zvbc-crc32copy_memory_vclear_array_v-与-utf-16-字符串数组向量化算子)
8. [模块七：跨代移植五大深水区陷阱与根因剖析](#8-模块七跨代移植五大深水区陷阱与根因剖析)
9. [模块八：QEMU RVV 1.0 全量回归测试与性能验证](#9-模块八qemu-rvv-10-全量回归测试与性能验证)

---

## 1. 架构总览与跨代向后移植设计哲学

在完成 Phase 8（RISC-V `Zba`/`Zbb`/`Zbs`/`Zicond` 标量扩展、RVWMO 内存模型精化、C2 中端 Ideal 变换及标量内联算子）之后，JDK 8u RISC-V 64-bit 移植在标量执行路径上已经达到了工业级成熟度。然而，对比 JDK 21 ~ JDK 26 主线 HotSpot C2 编译器，仍存在四大决定吞吐量上限的核心代差：

1. **连续窄存储未合并（Missing `MergeStores`）**：序列化框架（Jackson、Fastjson、Protobuf、Netty `ByteBuf`）中大量存在连续的 `b[i] = (byte)(v >> ...)` 写入序列，JDK 8u 原生 C2 会生成 4~8 条独立的 `sb` 指令，而非单条 32/64-bit `sw`/`sd`（及可选的 `revb`）。
2. **缺乏 RVV 1.0 (`v0..v31`) C2 SuperWord 自动向量化**：数值计算、数组规约、位运算循环无法利用 RISC-V Vector 1.0 的 128-bit `VecX` / 64-bit `VecD` SIMD 执行单元。
3. **密码学热点缺乏 Vector Crypto (`Zvkned`/`Zvkg`) 硬件加速**：TLS 1.2/1.3 与 HTTPS 流量依赖的 `AES`、`CipherBlockChaining (CBC)`、`CounterMode (CTR)` 与 `GHASH (GCM)` 在纯标量路径下吞吐受限。
4. **`CRC32`、内存拷贝清零与 UTF-16 字符串/数组内联算子缺乏 RVV 加速快路径**：`CRC32` 缺少 `Zvbc` 无进位乘法（`vclmul`/`vclmulh`）折叠加速，`ArrayCopy`、`ClearArray` 以及 JDK 8u `char[]` 模型的 `StrComp`、`StrEquals`、`AryEq`、`StrIndexOfChar`、`EncodeISOArray` 在 `UseRVV` 开启时仍走标量循环。

### 黄金边界准则

在向后移植上述四大特性时，我们严格坚守 **“对外死守 JDK 1.8 的对象模型与生态兼容性契约，对内偷师 JDK 21~26 的 C2 编译器与 RISC-V 硬件指令集优化”**：

```mermaid
flowchart TB
    subgraph "对外死守 JDK 1.8 兼容性契约 (Immutable Boundaries)"
        B1["String 内部保持 char[] UTF-16 表示<br/>禁止引入 CompactStrings byte[] + coder"]
        B2["数组基址偏移 arrayOopDesc::base_offset_in_bytes<br/>与 Unsafe.ARRAY_*_BASE_OFFSET 保持不变"]
        B3["Java ClassFile (Major 52) / JNI / JVMTI<br/>及 sun.misc.Unsafe 契约 100% 兼容"]
    end

    subgraph "对内偷师 JDK 21~26 C2 与硬件指令集 (Phase 9 & 9.5 Backports)"
        C1["C2 MergeStores (JDK-8318446 + JDK-8347405)<br/>小端/大端连续 sb/sh/sw 合并为 sh/sw/sd + revb"]
        C2["RVV 1.0 SuperWord 自动向量化 (riscv_v.ad)<br/>V0 掩码保留 + V1..V31 (VecD/VecX) 70+ 向量规则"]
        C3["RVV Vector Crypto 密码学桩<br/>Zvkned AES/CBC/CTR + Zvkg GHASH"]
        C4["Phase 9.5 RVV 内联算子全集<br/>Zvbc CRC32 + copy_memory_v + clear_array_v + UTF-16 String/Array"]
    end

    B1 --> C4
    B2 --> C1
    B3 --> C2
    B3 --> C3
```

---

## 2. 模块一：RISC-V Vector (`v0..v31`) 寄存器模型与 C2 RegMask 扩展

### 2.1 `VectorRegister` 物理编码与 VMReg 槽位映射

在 [`register_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/register_riscv.hpp) 与 [`vmreg_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/vmreg_riscv.hpp) 中，我们引入了完整的 `VectorRegisterImpl` 抽象：

- **物理寄存器数量**：`number_of_registers = 32`（`v0` ~ `v31`）。
- **每寄存器 VMReg 槽位数**：`max_slots_per_register = 4`（每个槽位代表 32-bit，4 个槽位对应 128-bit `Op_VecX`；前 2 个槽位对应 64-bit `Op_VecD`）。
- **`ConcreteRegisterImpl::number_of_registers` 计算公式**：
  $$\text{number\_of\_registers} = 32 \times 2\ (\text{GPR}) + 32 \times 2\ (\text{FPR}) + 32 \times 4\ (\text{VR}) + 1\ (\text{RFLAGS}) = 64 + 64 + 128 + 1 = 257$$

### 2.2 C2 `RegMask` 大小计算与 `riscv.ad` 寄存器定义

在 [`regmask.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/regmask.hpp) 中，C2 的寄存器掩码位图大小必须足以容纳 257 个物理寄存器槽位以及栈溢出槽位。在 [`riscv.ad`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv.ad) 中，每个向量寄存器按 4 个 32-bit 子槽（`Vn`, `Vn_H`, `Vn_J`, `Vn_K`）声明为调用者保存（`SOC, SOC`）：

```cpp
reg_def V0    ( SOC, SOC, Op_VecX, 0,  v0->as_VMReg()          );
reg_def V0_H  ( SOC, SOC, Op_VecX, 0,  v0->as_VMReg()->next(1) );
reg_def V0_J  ( SOC, SOC, Op_VecX, 0,  v0->as_VMReg()->next(2) );
reg_def V0_K  ( SOC, SOC, Op_VecX, 0,  v0->as_VMReg()->next(3) );
// ... V1 .. V31 ...
```

> [!IMPORTANT]
> **`V0` 掩码寄存器隔离契约**：
> 在 RVV 1.0 架构中，`v0` 是唯一可作为指令级掩码操作数（`v0.t`）的向量寄存器。为了使 `riscv_v.ad` 中的条件归约、浮点 NaN 掩码、向量条件选择（`VectorBlend` / `vmerge.vvm`）及内联算子能够随时安全地将 `v0` 用作隐式掩码临时寄存器，**`V0` 被排除在 C2 可分配向量寄存器类 `vectord_reg` 与 `vectorx_reg` 之外**（仅包含 `V1..V31`）。
> 同时，针对在内部使用固定向量寄存器组（如 `m2` 的 `v2..v5`、`m4` 的 `v4..v7`）的字符串/数组内联算子，我们在 `riscv.ad` 中定义了单寄存器类 `vectorx_v1_reg` .. `vectorx_v7_reg` 及对应操作数 `vecX_v1` .. `vecX_v7`，通过 `effect(TEMP v2, TEMP v3, TEMP v4, TEMP v5)` 显式通知 C2 图着色寄存器分配器（`PhaseChaitin`），彻底杜绝内联算子与外层循环 SuperWord 向量寄存器之间的静默踩踏！

---

## 3. 模块二：RVV 1.0 汇编器基础设施与 Vector Crypto (`Zvkned`/`Zvkg`/`Zvkb`/`Zvbb`/`Zvbc`) 指令编码

### 3.1 `vsetvli` / `vsetivli` 与动态向量配置

RISC-V Vector 1.0 采用基于 `vtype`（包含元素位宽 `SEW`、寄存器分组倍率 `LMUL`、尾部策略 `vta`、掩码策略 `vma`）和向量长度 `vl` 的配置模型。我们在 [`assembler_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/assembler_riscv.hpp) 中完整实现了：

- **元素位宽枚举 `SEW`**：`e8` (`0b000`), `e16` (`0b001`), `e32` (`0b010`), `e64` (`0b011`)，并提供 `ByteSize` / `BasicType` 到 `SEW` 的映射函数 `elembytes_to_sew` / `elemtype_to_sew`。
- **寄存器分组倍率 `LMUL`**：`mf8` (`0b101`), `mf4` (`0b110`), `mf2` (`0b111`), `m1` (`0b000`), `m2` (`0b001`), `m4` (`0b010`), `m8` (`0b011`)。
- **`vsetvli` 与 `vsetivli`**：支持动态长度（GPR 输入 `AVL`）和 5-bit 立即数长度（`uimm5` 输入 `AVL`）配置。

### 3.2 Vector Crypto 与无进位乘法指令编码矩阵

为了支撑 AES/GCM/CBC/CTR 与 CRC32 硬件加速，我们在 [`assembler_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/assembler_riscv.hpp) 中补齐了 RISC-V Vector Cryptography 扩展簇与 `Zvbc` 扩展的机器码发射器：

| 扩展标准 | 指令助记符 | 编码格式 (`op` / `funct3` / `funct6`) | 硬件语义与算法角色 |
| :--- | :--- | :--- | :--- |
| **`Zvkned`** | `vaesem_vv`, `vaesem_vs` | `0b1110111` / `0b010` / `0b101000` (`0b101001`) | AES 单轮加密中间轮（SubBytes + ShiftRows + MixColumns + AddRoundKey） |
| **`Zvkned`** | `vaesef_vv`, `vaesef_vs` | `0b1110111` / `0b010` / `0b101000` (`0b101001`) | AES 单轮加密最终轮（SubBytes + ShiftRows + AddRoundKey） |
| **`Zvkned`** | `vaesdm_vv`, `vaesdm_vs` | `0b1110111` / `0b010` / `0b101000` (`0b101001`) | AES 单轮解密中间轮（InvShiftRows + InvSubBytes + InvMixColumns + AddRoundKey） |
| **`Zvkned`** | `vaesdf_vv`, `vaesdf_vs` | `0b1110111` / `0b010` / `0b101000` (`0b101001`) | AES 单轮解密最终轮（InvShiftRows + InvSubBytes + AddRoundKey） |
| **`Zvkned`** | `vaesz_vs` | `0b1110111` / `0b010` / `0b101001` (`Vs1=0b00111`) | AES 第 0 轮密钥白化（AddRoundKey with scalar vector group `vs2`） |
| **`Zvkg`** | `vghsh_vv` | `0b1110111` / `0b010` / `0b101100` | $\text{GF}(2^{128})$ 伽罗瓦域乘加：$(Y_i \oplus X_i) \cdot H$（用于 GCM GHASH） |
| **`Zvkb`** | `vbrev8_v`, `vrev8_v` | `0b1010111` / `0b010` / `0b010010` | 字节内位反转（GHASH 比特反射域转换）与元素内字节序反转（CTR 大端计数器） |
| **`Zvbb`** | `vclz_v`, `vctz_v`, `vcpop_v`, `vror_vi` | `0b1010111` / `0b010` / `0b010010` | 向量前导零、尾随零、种群计数与循环移位 |
| **`Zvbc`** | `vclmul_vv`, `vclmulh_vv` | `0b1010111` / `0b010` / `0b001100` (`0b001101`) | 64-bit 向量无进位乘法低 64 位与高 64 位（用于 CRC32 多项式折叠） |

---

## 4. 模块三：JDK 23/25 `MergeStores` 连续存储合并优化与大端 `ReverseBytes` 折叠

### 4.1 为什么 `MergeStores` 是序列化与网络 I/O 的杀手级优化？

在 UTF-8 编码、JSON/Protobuf 序列化、Little-Endian/Big-Endian 协议打包中，Java 代码通常写作：

```java
// Little-Endian 32-bit 写入
buf[off    ] = (byte) (val);
buf[off + 1] = (byte) (val >> 8);
buf[off + 2] = (byte) (val >> 16);
buf[off + 3] = (byte) (val >> 24);

// Big-Endian 32-bit 写入 (如 DataOutputStream / Netty ByteBuf.writeInt)
buf[off    ] = (byte) (val >> 24);
buf[off + 1] = (byte) (val >> 16);
buf[off + 2] = (byte) (val >> 8);
buf[off + 3] = (byte) (val);
```

未优化前，C2 生成 4 条 `sb` + 3 条 `srli`。回移 JDK 23 `JDK-8318446` 与 JDK 25 `JDK-8347405`（[`memnode.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/memnode.cpp) 中的 `MergeStores` 框架）后：

1. **小端序列**：4 条 `StoreB` 被直接折叠为 1 条 `StoreI`（`sw`），8 条 `StoreB` 被折叠为 1 条 `StoreL`（`sd`），常数写入被折叠为单条 `li + sw/sd`！
2. **大端序列（`JDK-8347405`）**：当识别到位移序列呈逆序递减（如 `24, 16, 8, 0` 或 `56, 48, ..., 0`）时，自动合成 `ReverseBytesI` / `ReverseBytesL` + `StoreI` / `StoreL`，在 RISC-V `Zbb` 下仅需 **1 条 `rev8` + 1 条 `srli` + 1 条 `sw`**！

```mermaid
flowchart LR
    subgraph "优化前 Ideal Graph (4x StoreB)"
        S0["StoreB(mem, adr+0, val >> 24)"] --> S1["StoreB(mem, adr+1, val >> 16)"]
        S1 --> S2["StoreB(mem, adr+2, val >> 8)"]
        S2 --> S3["StoreB(mem, adr+3, val)"]
    end

    subgraph "MergeStores + JDK-8347405 优化后"
        R["ReverseBytesI(val)<br/>(Zbb: rev8 + srli)"] --> SI["StoreI(mem, adr, R)<br/>(单条 sw 指令!)"]
    end

    S3 ==>|"PhaseIterGVN 后轮折叠"| SI
```

### 4.2 延迟至 Post-Loop IGVN 执行的设计深意

如果在常规 `StoreNode::Ideal` 的首次 IGVN 阶段立即合并 `StoreB`，会破坏循环归纳变量（Induction Variable）结构，反而阻碍 C2 `SuperWord` 对循环体的向量化分析！因此：
- 在首次 IGVN 中，当检测到潜在可合并存储时，将其压入 `Compile::_for_post_loop_igvn` 队列；
- 待所有循环优化与 `SuperWord` 自动向量化完成后，在 `Compile::Optimize()` 的收尾 IGVN 阶段开启 `_post_loop_opts_phase` 标志，一次性完成所有剩余标量存储链的合并！

---

## 5. 模块四：C2 SuperWord 自动向量化与 `riscv_v.ad` 128-bit/64-bit 向量规则

### 5.1 向量宽度与架构 predicate 绑定

在 [`vm_version_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/vm_version_riscv.cpp) 与 [`riscv_v.ad`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv_v.ad) 中，当检测到硬件支持 RVV 1.0（`UseRVV`）且 `MaxVectorSize >= 16` 时：
- `Matcher::vector_width_in_bytes(BasicType)` 返回 16（对应 128-bit `Op_VecX`），并同时支持 8 字节子向量（64-bit `Op_VecD`）。
- `Matcher::match_rule_supported_vector(int opcode, int vlen)` 精确校验目标向量算子及元素个数是否在 RVV 规则集中受支持。

### 5.2 `riscv_v.ad` 覆盖的 70+ 核心向量指令族

我们在 [`riscv_v.ad`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv_v.ad) 中实现了完整的 64-bit (`vecD`) 与 128-bit (`vecX`) 向量匹配规则：

1. **向量访存（Vector Load/Store）**：`loadV8` (`vle8_v`, 8B) 与 `loadV16` (`vle8_v`, 16B)、`storeV8` (`vse8_v`, 8B) 与 `storeV16` (`vse8_v`, 16B)。
2. **标量广播（Replicate）**：`ReplicateB` / `ReplicateS` / `ReplicateI` / `ReplicateL`（含寄存器 `vmv_v_x` 与 5-bit 立即数 `vmv_v_i` 优化）、`ReplicateF` / `ReplicateD`（`vfmv_v_f`）。
3. **整型算术（Vector Integer Arithmetic）**：
   - 加法：`AddVB`, `AddVS`, `AddVI`, `AddVL` $\rightarrow$ `vadd_vv`
   - 减法：`SubVB`, `SubVS`, `SubVI`, `SubVL` $\rightarrow$ `vsub_vv`
   - 乘法：`MulVS`, `MulVI`, `MulVL` $\rightarrow$ `vmul_vv`
4. **浮点算术與 FMA（Vector FP Arithmetic & FMA）**：
   - `AddVF`, `AddVD` (`vfadd_vv`), `SubVF`, `SubVD` (`vfsub_vv`), `MulVF`, `MulVD` (`vfmul_vv`), `DivVF`, `DivVD` (`vfdiv_vv`)
   - `AbsVF`, `AbsVD` (`vfabs_v`), `NegVF`, `NegVD` (`vfneg_v`), `SqrtVF`, `SqrtVD` (`vfsqrt_v`)
5. **位逻辑与移位（Bitwise & Shifts）**：
   - `AndV`, `OrV`, `XorV` $\rightarrow$ `vand_vv`, `vor_vv`, `vxor_vv`
   - `LShiftVB/S/I/L`, `RShiftVB/S/I/L`, `URShiftVB/S/I/L`（支持向量移位量与立即数移位量 `vsll_vi` / `vsra_vi` / `vsrl_vi`）
6. **位计数向量化（`Zvbb` PopCount/CLZ/CTZ）**：
   - 当 `UseZvbb` 开启时，`PopCountVI` (`vcpop_v`)、`CountLeadingZerosV` (`vclz_v`)、`CountTrailingZerosV` (`vctz_v`)。
7. **寄存器溢出与搬运（Vector Spill/Move）**：`MachSpillCopy` 的 `VecD` / `VecX` 寄存器间搬运（`vmv1r_v`）与栈帧内存读写。

---

## 6. 模块五：RVV Vector Crypto 硬件加速桩（AES / CBC / CTR / GHASH）

在 [`stubGenerator_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp) 中，我们实现了基于 `Zvkned` 与 `Zvkg`/`Zvkb` 的 5 个密码学硬件加速 Stub：

1. **`aescrypt_encryptBlock` & `aescrypt_decryptBlock`**：
   - 将 11/13/15 轮扩展密钥一次性预加载至 `v4..v18` 向量寄存器组；
   - 使用 `vaesem_vv` / `vaesef_vv`（加密）与 `vaesdm_vv` / `vaesdf_vv`（解密）在寄存器内完成全部 AES-128/192/256 轮变换。
2. **`cipherBlockChaining_encryptAESCrypt` & `cipherBlockChaining_decryptAESCrypt`**：
   - **CBC 加密**：由于 CBC 加密存在跨块串行依赖（$C_i = E_K(P_i \oplus C_{i-1})$），在循环内 keeping IV 驻留于向量寄存器 `v19`，省去块间内存往返；
   - **CBC 解密**：CBC 解密天然具备块间数据并行性（$P_i = D_K(C_i) \oplus C_{i-1}$），利用 `vaesdm_vs` / `vaesdf_vs` 配合多块并行流水线，大幅提升批量解密吞吐。
3. **`ghash_processBlocks`（`Zvkg` + `Zvkb`）**：
   - GCM 模式的 GHASH 定义在比特反射域 $\text{GF}(2^{128})$ 上，首先使用 `vbrev8_v` 对子密钥 $H$、状态向量 $Y$ 及输入密文块 $X_i$ 执行字节内比特反转（Bit-Reflection within Bytes）；
   - 核心循环仅需单条 `vghsh_vv(state, h, data)` 即可在一个周期内完成 128-bit 伽罗瓦域无进位乘法与模约减！

---

## 7. 模块六：Phase 9.5 补齐——RVV + `Zvbc` `CRC32`、`copy_memory_v`、`clear_array_v` 与 UTF-16 字符串/数组向量化算子

在 Phase 9.5 中，我们将除暂缓 G1 GC 外的全部剩余 RVV 硬件加速点悉数补齐：

### 7.1 `CRC32` 三级硬件加速体系（Scalar Slicing-by-4 $\rightarrow$ RVV Table-Lookup $\rightarrow$ `Zvbc` `vclmul` 128-Byte Folding）

在 [`stubRoutines_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubRoutines_riscv.cpp) 与 [`macroAssembler_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp) 中，`MacroAssembler::kernel_crc32` 构建了三级自适应加速：

1. **Level 1（纯标量 4 表切分 `L_by32_loop`）**：当 `!UseRVV` 或输入长度小于向量阈值时，每次循环加载 32 字节并通过 4 张 256 项查找表并行折叠。
2. **Level 2（`+UseRVV -UseZvbc`：`vector_update_crc32`）**：
   - 在 `_crc_table` 后追加 4 张 `N=16, W=4` 向量化查找表；
   - 使用 `vluxei32_v` 向量聚集加载（Vector Indexed Unordered Load）每轮并行处理 64 字节（16 个 32-bit 字）。
3. **Level 3（`+UseRVV +UseZvbc`：`kernel_crc32_vclmul_fold`）**：
   - 在 `_crc_table` 末尾追加 10 个 `juint`（5 对 64-bit 常数）的 $\text{GF}(2)[x]$ 多项式折叠常数；
   - 同时支持 `MaxVectorSize == 16`（`kernel_crc32_vclmul_fold_vectorsize_16`，使用 8 组 128-bit 向量寄存器 `v0..v7`）与 `MaxVectorSize >= 32`（`kernel_crc32_vclmul_fold_vectorsize_32`，使用 `LMUL=m4`）；
   - 主循环每轮通过 `vclmul_vv`（低 64 位无进位乘法）与 `vclmulh_vv`（高 64 位无进位乘法）将 **128 字节**数据流折叠归约，最后经 `128B -> 64B -> 16B` 树形折叠后交由标量表完成最终 16 字节 Barret 归约！

### 7.2 `ArrayCopy` 向量化快路径（`StubGenerator::copy_memory_v`）

在 [`stubGenerator_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp) 的 `copy_memory` 中，当 `UseRVV` 开启时直接分派至 `copy_memory_v`：
- 采用 `LMUL=m4`（在 VLEN=128 下单次读写 64 字节，VLEN=256 下单次读写 128 字节）；
- **天然免疫非对齐惩罚**：无需标量路径复杂的 `same_aligned` / 8 字节对齐序言，直接通过 `vsetvli` + `vlex_v` + `vsex_v` 处理任意长度与任意对齐度的正/反向数组拷贝（含重叠区 `conjoint` 反向拷贝）。

### 7.3 `ClearArray` 向量化大块清零（`vclearArray_reg_reg` / `clear_array_v`）

在 [`macroAssembler_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp) 与 [`riscv_v.ad`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv_v.ad) 中：
- 新增 `vclearArray_reg_reg` 规则（`predicate(UseRVV)`），通过 `effect(USE_KILL cnt, USE_KILL base, TEMP v4, TEMP v5, TEMP v6, TEMP v7)` 借用 `v4..v7`（`LMUL=m4`）；
- 使用 `vsetvli(t0, cnt, Assembler::e64, Assembler::m4)` + `vse64_v(v4, base)` 直接在 C2 编译代码内联完成对象分配与大数组清零。

### 7.4 UTF-16 `String` / `Array` 五大 C2 向量化内联算子

针对 JDK 8u 的 `char[]`（UTF-16，`SEW=e16`）字符串表示，我们在 [`macroAssembler_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp) 与 [`riscv_v.ad`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv_v.ad) 中实现了 5 个 RVV 向量化内联算子：

| AD 规则名 | Ideal 节点 | MacroAssembler 实现 | 占用向量寄存器 (`effect TEMP`) | 核心 RVV 指令序列 |
| :--- | :--- | :--- | :--- | :--- |
| `vstring_compare` | `StrComp` | `string_compare_v` | `TEMP v2, v3, v4, v5` (`m2`) | `vsetvli(e16, m2)` $\rightarrow$ `vle16_v` $\rightarrow$ `vmsne_vv` $\rightarrow$ `vfirst_m` |
| `vstring_equals` | `StrEquals` | `string_equals_v` | `TEMP v2, v3, v4, v5` (`m2`) | `element_compare(a1, a2, result, cnt, ..., e16, m2)` |
| `varray_equals` | `AryEq` | `arrays_equals_v` | `TEMP v2, v3, v4, v5` (`m2`) | 引用/null/length 快检 + `element_compare(..., e16, m2)` |
| `vstring_indexof_con1` | `StrIndexOf` (`cnt2==1`) | `string_indexof_char_v` | `TEMP v4, v5, v6, v7` (`m4`) | `vsetvli(e16, m4)` $\rightarrow$ `vle16_v` $\rightarrow$ `vmseq_vx` $\rightarrow$ `vfirst_m` |
| `vencode_iso_array` | `EncodeISOArray` | `encode_iso_array_v` | `TEMP v1, v2, v3` (+ `v0` mask) | `vle16_v` $\rightarrow$ `vmsgtu_vx(0xff)` $\rightarrow$ `vfirst_m` $\rightarrow$ `vmsbf_m` $\rightarrow$ `vncvt_x_x_w` $\rightarrow$ `vse8_v(v0_t)` |

---

## 8. 模块七：跨代移植五大深水区陷阱与根因剖析

在将 JDK 21~26 的 `MergeStores`、RVV SuperWord 与 RVV 内联算子移植回 JDK 8u 的过程中，我们排查并攻克了 5 个极具代表性的底层深水区陷阱：

### 陷阱一：`PhaseRenumberLive` 引发 `Unique_Node_List` 位图失步（SIGSEGV / 死循环）
- **现象**：将 JDK 23 的 `_for_post_loop_igvn` 作为 `Unique_Node_List` 移植到 JDK 8u 后，当开启 `-XX:+RenumberLiveNodes`（JDK 8u 默认开启）时，`PhaseRenumberLive` 会重写全图所有存活节点的 `_idx`！
- **根因**：`Unique_Node_List` 内部维护了一个按旧 `_idx` 索引的去重位图（`VectorSet`）。当 `PhaseRenumberLive` 赋予新节点一个恰好落在旧位图已置位区间内的 `_idx` 时，后续操作或遍历 `_for_post_loop_igvn` 会漏加节点或引用过期索引。
- **修复**：在 [`compile.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/compile.hpp) 中将 `_for_post_loop_igvn` 改为 `GrowableArray<Node*>*`（直接保存 `Node*` 指针，不依赖 `_idx` 位图），并在回放前校验 `n->outcnt() != 0`。

### 陷阱二：JDK 8u ADLC 语法与操作数顺序铁律（不支持 `TEMP_DEF`，`KILL` 严禁排在 `TEMP` 之前）
- **现象**：
  1. JDK 17+ ADLC 新增了 `TEMP_DEF` 效应声明，但 JDK 8u 的 ADLC 词法解析器不支持 `TEMP_DEF`。
  2. 在 `riscv_v.ad` 的 `vstring_compare` 中，若将标量临时寄存器声明为 `KILL tmp1, KILL tmp2`，而将向量临时寄存器声明为 `TEMP v2, TEMP v3`，ADLC 在生成 `MachNode` 操作数索引表时会直接触发断言崩溃：
     `Syntax Error: :vstring_compare: iRegL_R29 tmp2 must be at the end of the argument list` / `the name 'tmp2(KILL)' should not precede the name 'v2(TEMP)'`。
- **修复**：
  1. 对于 `TEMP_DEF` 语义的规则，在 JDK 8u 中通过拆分输入/输出寄存器或内部搬运转化为标准 `TEMP`；
  2. 在 `riscv_v.ad` 的所有复合内联算子中，统一将标量与向量临时寄存器声明为 `TEMP`（仅保留位于参数列表最末尾的 `rFlagsReg cr` 为 `KILL cr`）。

### 陷阱三：JDK 8u `StrComp` / `StrEquals` 长度单位契约（`char` count vs `byte` count）
- **根因**：在 JDK 9+（JEP 254 Compact Strings）中，`StrCompNode` 与 `StrEqualsNode` 传入的长度寄存器 `cnt1`、`cnt2` 是**字节数（byte count）**，因此 JDK 主线 `string_compare_v` 开头会对 UTF-16 字符串执行 `sraiw(cnt1, cnt1, 1)`。而在 JDK 8u 中，`String.value` 是 `char[]`，`LibraryCallKit` 传入的 `cnt1`、`cnt2` **已经是字符个数（char count）**！
- **修复**：在 JDK 8u 的 `string_compare_v` 与 `string_equals_v` 中，严禁对 `cnt1`/`cnt2` 右移 1 位，直接将其作为 `SEW=e16` 的元素个数传给 `vsetvli`！

### 陷阱四：`mv(reg, 0)` 在 JDK 8u `MacroAssembler` 中的 C++ 重载歧义
- **现象**：主线 `c2_MacroAssembler_riscv.cpp` 中的 `mv(result, 0)` 在 JDK 8u 中引发 C++ 编译错误：`call of overloaded 'mv(RegisterImpl*&, int)' is ambiguous`。
- **根因**：在 C++98/C++03（JDK 8u 编译标准）中，字面量 `0` 既是整数字面量（匹配 `mv(Register, int64_t)`），又是空指针常量（匹配 `mv(Register, address)` 即 `unsigned char*`）。
- **修复**：统一使用 `mv(result, zr)`（生成 `addi rd, x0, 0` 伪指令），既消除了重载歧义，又语义清晰。

### 陷阱五：`CRC32` 向量折叠与标量尾部衔接的分支偏移溢出风险
- **现象**：`vector_update_crc32` 的 `LastBlock` 包含 $16 \times 4 = 64$ 次展开循环（约 1600 字节机器码）。若将向量块直接内联在标量循环上方，条件跳转指令可能会逼近 RISC-V B-type 指令 $\pm 4\text{KB}$ 的相对偏移极限。
- **修复**：将 `L_vector_entry` 放置在 `kernel_crc32` 函数体尾部（`L_by1_loop` 之后），入口处仅通过短跳越过标量主循环，处理完 128B/64B 向量块后若剩余 `len > 0`，再通过 `bgtz(len, L_by32_entry)` 跳回标量 32B/4B/1B 尾部收尾路径。

---

## 9. 模块八：QEMU RVV 1.0 全量回归测试与性能验证

所有新增代码在 `linux-riscv64-normal-server-fastdebug` 与 `linux-riscv64-normal-server-release` 双模式下 100% 编译通过，并在 QEMU `rv64,v=true,vlen=128,vext_spec=v1.0,zvbb=true,zvkb=true,zvkg=true,zvkned=true,zvbc=true` 环境下通过以下全套验证：

1. **C2 `MergeStores` 专项测试**：小端/大端 `byte[]`/`short[]`/`int[]` 连续存储与常数折叠、大端 `ReverseBytes` 合并测试 100% PASS。
2. **C2 RVV 1.0 `SuperWord` 向量化回归**：`compiler/loopopts/superword`、`compiler/6340864`（`TestByteVect`/`TestShortVect`/`TestIntVect`/`TestLongVect`/`TestFloatVect`/`TestDoubleVect`）100% PASS。
3. **RVV Vector Crypto 密码学回归**：`compiler/codegen/aes`（AES-128/192/256 ECB/CBC/CTR/GCM 全模式校验）100% PASS。
4. **Phase 9.5 `CRC32`（`+UseRVV +UseZvbc` 与 `+UseRVV -UseZvbc` 双路径）、`ArrayCopy`、`ClearArray` 与 UTF-16 `String`/`Array` 内联算子回归**：`java/util/zip`、`compiler/intrinsics/string` 100% PASS。
