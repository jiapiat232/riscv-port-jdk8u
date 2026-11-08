# 12. 高版本（JDK 19 ~ JDK 26）核心性能特性深度剖析与向 JDK 8u Backport 的架构边界指南

> **核心工程哲学**：
> **“对外死守 JDK 1.8 的对象模型与生态兼容性契约，对内偷师 JDK 21~26 的 C2 编译器与 RISC-V 硬件指令集优化。”**
>
> 高版本 OpenJDK（JDK 19 ~ JDK 26）涌现了大量极具吸引力的性能特性（如 64-bit 紧凑对象头 Project Lilliput、Project Loom 虚拟线程、G1 单标记位图与双卡表无同步写屏障、JEP 475 G1 Late Barrier Expansion、C2 SuperWord `MemPointer`/`VTransform` 向量化重构、`MergeStores` 相邻标量写合并等）。
> 然而，高版本的许多特性并非孤立的局部补丁，而是建立在长达数年甚至十年的**前置重构多米诺骨牌**之上。本文档从第一性原理与源码级实现出发，深度拆解这些高版本特性的底层机制、前置依赖链与生态兼容风险，确立 `riscv-port-jdk8u` 的特性吸纳边界与后续演进路线图。

---

## 一、为什么 64-bit MarkWord（Project Lilliput）与上游原版 Loom 属于 JDK 8u 的“架构禁区”？

### 1.1 深度剖析：为什么不向 JDK 8u Backport 64-bit MarkWord 紧凑对象头（JEP 450 / JEP 519）？

在传统的 64 位 HotSpot JVM（JDK 8 ~ JDK 23 默认开启 `-XX:+UseCompressedClassPointers`）中，一个普通 Java 对象头（`oopDesc`）固定占用 **96 bits（12 字节）**，数组对象头占用 **128 bits（16 字节）**：
* `offset 0..7`（64 bits）：`_mark`（在 JDK 8u 中为 [`markOop.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/oops/markOop.hpp)，现代主线中为 [`markWord.hpp`](file:///Users/wujiahua/code/jdk/src/hotspot/share/oops/markWord.hpp)）；
* `offset 8..11`（32 bits）：`_metadata._compressed_klass`（32 位压缩类指针 `narrowKlass`）；
* `offset 12..15`（32 bits）：对于普通对象是第一个 4 字节字段（或 8 字节字段前的对齐间隙 `_klass_gap`）；对于数组对象则是 32 位数组长度 `_length`。

而在 JDK 24（JEP 450，Experimental）与 JDK 25（JEP 519，Product）落地的 **Project Lilliput（Compact Object Headers，`-XX:+UseCompactObjectHeaders`）** 中，普通对象头被直接压缩到了 **64 bits（8 字节）**——彻底消除了独立的 `_compressed_klass` 字段，将 22 bits 的 `narrowKlass` 直接编码进了 64-bit `markWord` 的最高 22 位（`bits [63:42]`）。

对比本地 [`riscv-port-jdk8u` 的 `markOop.hpp:44-55`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/oops/markOop.hpp#L44-L55) 与主线 [`jdk` 的 `markWord.hpp:44-58`](file:///Users/wujiahua/code/jdk/src/hotspot/share/oops/markWord.hpp#L44-L58)：

```cpp
// ==================== JDK 8u (riscv-port-jdk8u markOop.hpp) ====================
//  64 bits:
//  --------
//  unused:25 hash:31 -->| cms_free:1 age:4    biased_lock:1 lock:2 (COOPs && normal object)
//  JavaThread*:54 epoch:2 cms_free:1 age:4    biased_lock:1 lock:2 (COOPs && biased object)
//
//  Lock states in JDK 8u:
//  [ptr             | 00]  locked             ptr points to real header (BasicLock) on C stack!
//  [header      | 0 | 01]  unlocked           regular object header
//  [ptr             | 10]  monitor            inflated lock (ObjectMonitor* swaps out header!)
//  [ptr             | 11]  marked             used by GC to forward/mark an object

// ==================== JDK 25+ (Mainline jdk markWord.hpp) ======================
//  64 bits (with compact headers, +UseCompactObjectHeaders):
//  -------------------------------
//  klass:22   hash:31  valhalla:4  age:4  self-fwd:1  lock:2
//
//  Lock states in JDK 25+:
//  [header          | 00]  fast_locked        object has been fast-locked (header stays in-place!)
//  [header          | 01]  lock_neutral       object has no monitor and is not locked
//  [header          | 10]  monitor            object has a monitor
//  [ptr             | 11]  marked             used to mark/forward an object
```

表面上看，似乎只是把 JDK 8u `normal object` 中闲置的高位 `unused:25` 拿出来存放 `klass:22`（见主线 [`oop.inline.hpp:115-124`](file:///Users/wujiahua/code/jdk/src/hotspot/share/oops/oop.inline.hpp#L115-L124)）。**但实际上，要在 JDK 8u 中实现这一布局，面前横亘着四座无法逾越的底层大山**：

#### （1）第一座大山：偏向锁（Biased Locking）霸占了 `markOop` 的高 54 位（JEP 374，JDK 15 废弃、JDK 18 彻底移除）
* 在 JDK 8u 中，偏向锁（`-XX:+UseBiasedLocking`）默认开启。当一个对象偏向某个线程时，`markOop` 的位布局变为 `JavaThread*:54 | epoch:2 | cms_free:1 | age:4 | 1 | 01`——即**最高 54 位直接存储持锁线程的 `JavaThread*` 原生 C++ 指针**！
* 如果不先把整个偏向锁子系统（含解释器、C1、C2 ` MacroAssembler::biased_locking_enter/exit`、安全点批量重偏向/批量撤销 `VM_BulkRevokeBias`）从 JDK 8u 中连根拔除，一旦对象进入偏向状态，`JavaThread*` 就会直接覆写掉高 22 位的 `klass:22`，导致 JVM 瞬间丢失对象的类型信息。
* 反过来，如果为了迁就紧凑对象头而在 JDK 8u 中强行废除偏向锁，又会导致大量依赖单线程无竞争同步的传统 JDK 8 遗留代码（如 `java.util.Vector`、`Hashtable`、`StringBuffer`、老版本日志与连接池组件）出现显著的 CAS 性能回退。

#### （2）第二座大山：传统栈锁（Legacy Stack-Locking）会“整字搬空”对象头，引发跨线程读取 `obj->klass()` 的致命野指针竞态！（`JDK-8291555` 轻量级锁重构）
这是 Project Lilliput 在研发过程中耗时最久、最凶险的技术障壁：
* **JDK 8u 的传统轻量级锁机制（Stack-Locking）**：
  当线程 $T_1$ 对一个未锁定的对象 `obj` 执行 `monitorenter` 加轻量级锁时，它会在线程 $T_1$ 自己的调用栈帧上分配一个 `BasicLock` 槽位，先将 `obj` 原本的 `markOop` 备份到栈上的 `BasicLock::_displaced_header` 中，然后通过一条 CAS 指令**把堆中 `obj->_mark` 的全部 64 个 bit 改写为指向线程 $T_1$ 栈上 `BasicLock` 的内存地址 `[stack_ptr | 00]`**！
* **如果把 `klass` 放进 `markOop`，会发生什么灾难？**
  在传统 12 字节对象头下，`obj->_compressed_klass` 独立存放在 `offset 8` 处，从不被加锁操作触碰。但一旦把 `klass:22` 放进了 `offset 0` 的 `markOop` 中，请推演以下并发时序：
  ```
  线程 T1 (持锁线程)                              线程 T2 (或并发 GC 线程)
  ---------------------------------------------  --------------------------------------------------
  1. monitorenter(obj):
     在 T1 栈上创建 BasicLock，将 obj->_mark
     通过 CAS 改写为指向 T1 栈的指针 [T1_sp | 00]
                                                 2. 对同一个 obj 执行 obj instanceof Foo (或虚方法调用):
                                                    需要读取 obj->klass()!
                                                 3. T2 读取 obj->_mark，发现低 2 位是 00 (已被栈锁)，
                                                    高 22 位根本不是 narrowKlass，而是 T1 的栈地址!
                                                 4. T2 被迫顺着 [T1_sp] 指针去跨线程读取 T1 调用栈上的
                                                    BasicLock::_displaced_header 来获取 klass!
  5. T1 执行 monitorexit(obj) 解锁，
     并立即从当前方法 return，弹栈销毁栈帧，
     随后调用新方法覆写了刚才的栈内存!
                                                 6. T2 解引用 T1_sp 读取 displaced_header:
                                                    ---> 读到已被覆写的垃圾栈内存 (或未映射页)，当场 SIGSEGV!
  ```
* **主线的解决方案（JDK 21 ~ 24 New Lightweight Locking，`UseCompactObjectHeaders` 前置工程）**：
  为了彻底消除“加锁时把 `markWord` 搬到线程栈上”这一历史包袱，Oracle/RedHat 团队在 JDK 21（`JDK-8291555`）中重写了整个 HotSpot 轻量级锁引擎：
  * 引入每个线程私有的锁栈 `JavaThread::_lock_stack`；
  * 当对象加轻量级锁（`fast_locked`）时，**只用 CAS 将 `markWord` 最低 2 位从 `01` 翻转为 `00`，高 62 位（含 `klass:22` 与 `hash:31`）100% 原地保留在堆内对象头中**，同时将 `obj` 引用压入持锁线程的 `_lock_stack`；
  * 当锁膨胀为重量级锁（`10`，`ObjectMonitor`）时，在紧凑对象头模式下甚至不再把 `ObjectMonitor*` 直接塞进 `markWord` 覆盖高位，或者采用全局并发哈希表（`ObjectMonitorTable`）映射对象与 Monitor，确保**在任何时刻、任何锁状态下，任何线程只需一次无锁原子读 `obj->mark().narrow_klass()` 就能直接从对象头高 22 位安全取出 `Klass*`**！
  * 要把这套跨越解释器、C1、C2（`FastLockNode` / `FastUnlockNode`）、去优化（Deoptimization 锁膨胀恢复）与 `ObjectMonitorTable` 的全新同步体系搬回 JDK 8u，无异于将 JDK 8u 的运行时推倒重来。

#### （3）第三座大山：GC 转发指针（Forwarding Pointer）与自转发（Self-Forwarding）冲突
* 在 Young GC / Mixed GC 疏散复制存活对象时，GC 线程会在旧对象的 `markOop` 中写入新对象地址 `[forwardee_ptr | 11]`；在 Full GC 标记-整理（Mark-Sweep-Compact）阶段，也会用 `markOop` 存储转发地址。
* **自转发死锁陷阱**：如果在 Young GC 疏散期间发生 Evacuation Failure（晋升失败，对象只能留在原地自转发），传统做法是把 `obj->_mark` 写成 `[obj_addr | 11]`。但在紧凑对象头下，一旦把 `obj->_mark` 覆写为 `[obj_addr | 11]`，高 22 位的 `klass:22` 就被 `obj_addr` 的高位冲掉了！此时 GC 线程连这个自转发对象的大小 `obj->size()`（必须查 `obj->klass()`）都读不出来了！
* 因此，主线 [`markWord.hpp:50, 60-66, 219-222`](file:///Users/wujiahua/code/jdk/src/hotspot/share/oops/markWord.hpp#L50-L66) 专门从低位抠出了第 3 个 bit `self-fwd:1`：自转发时只原地置位 `self_fwd_bit_in_place`（绝不覆盖高 22 位的 `klass:22`），并大举改造了 Serial、Parallel、G1 的 Full GC 滑动压缩转发器（Sliding Compaction Forwarding）。

#### （4）第四座大山：JDK 1.8 庞大外部生态与诊断工具链对“12B/16B 对象头”的硬编码依赖
这是在工业界生产环境中最不可接受的**外部兼容性破坏**：
1. **第三方高性能库对 `sun.misc.Unsafe` 偏移量的硬编码假设**：
   在 JDK 8 生态中，不计其数的开源框架默认假设“64 位开启压缩指针时，普通对象首个字段偏移为 `12`（未开启压缩类指针为 `16`），基本类型数组首元素偏移为 `16`，且 `offset 8` 存放 32 位 `narrowKlass`”：
   * 诸多 JDK 8 时代的序列化引擎（早期 Kryo、Fastjson、Hessian 变体）、堆内/堆外内存框架（Chronicle-Bytes、老版本 Netty `PlatformDependent`、Apache Spark Tungsten 内存计算引擎）存在直接写死 `12` / `16` 字节偏移、甚至通过 `Unsafe.getInt(obj, 8L)` 直接读取 `narrowKlass` 做极速类型分派的代码。一旦对象头缩为 8 字节，`offset 8` 就变成了用户的第一个业务字段（如 `int userId`），任何此类 `Unsafe` 操作都会立即导致**静默数据篡改（Silent Data Corruption）或进程崩溃**！
   * 内存测量工具库（Twitter `ObjectSizeCalculator`、Ehcache `SizeOf`、Lucene `RamUsageEstimator`、旧版 JOL `Java Object Layout`）全部硬编码了 12B/16B 对象头常数。
2. **外部可观测与尸检工具链全面失效**：
   * 外部挂载的 **Arthas**、**Async-Profiler**、**Eclipse MAT / JProfiler HPROF 解析器**、以及未同步修改的 **Serviceability Agent (`sa-jdi.jar`)** 和 **GDB Python 脚本**，在读取对象类型时全部遵循 `*(uint32_t*)((char*)oop + 8)`。若改变 JDK 8u 的对象头大小，现有生产环境围绕 JDK 8 构建的所有周边诊断工具将全部瘫痪。

---

### 1.2 深度剖析：为什么不向 JDK 8u 照搬 JDK 21 上游原版 Project Loom（`Continuation` + `stackChunkOop`）？

与修改对象头的 Project Lilliput 不同，**协程 / 虚拟线程（Project Loom，JEP 444）不改变普通 Java 对象的对象头布局（`markOop` 与字段偏移量保持不变）**，因此对外部 `Unsafe` 库和内存布局工具几乎没有破坏。
但在探讨向 JDK 8u 引入虚拟线程/协程时，必须严格区分 **“上游 JDK 21 原版 `stackChunkOop` 方案”** 与 **“JDK 8 独立协程栈（Wisp2 / Fiber）方案”** 的天壤之别：

```
+--------------------------------------------------------------------------------------------------+
|                        两种虚拟线程/协程架构在 JDK 8u 中的侵入性对比                              |
+------------------------------------------------+-------------------------------------------------+
|  路线 A: JDK 21 上游原版 Loom (stackChunkOop)   |  路线 B: JDK 8 独立协程栈 (如 Dragonwell Wisp2)  |
+------------------------------------------------+-------------------------------------------------+
| 1. 挂起机制 (Freeze):                           | 1. 挂起机制 (Switch Context):                    |
|    将载体线程栈上的编译帧/解释帧 memcpy 到       |    每个协程拥有独立的 mmap C 栈，挂起时仅用      |
|    Java 堆内的特殊对象 stackChunkOopDesc 中!    |    十几条汇编保存 sp/fp/ra/s0..s11 寄存器!       |
| 2. 唤醒机制 (Thaw):                             | 2. 唤醒机制:                                     |
|    仅将栈顶帧拷回载体栈，篡改返回地址插入        |    恢复目标协程的 sp/fp/ra 寄存器即可继续运行，  |
|    Return Barrier Stub 按需延迟解冻父帧。        |    栈帧永远留在原协程栈地址，绝不发生内存搬移!   |
| 3. 对 GC 的侵入 (毁灭级):                       | 3. 对 GC 的侵入 (近乎为零):                      |
|    GC 必须学会扫描堆对象内部的栈帧位图、修补     |    GC 只需在 STW 期间把挂起的协程栈当成普通      |
|    C2 派生指针 (Derived Pointers) 并配合        |    JavaThread 栈一并扫描，无需任何新 GC 屏障!    |
|    JDK 16+ StackWatermark 并发栈屏障!           |                                                 |
| 4. 对 C2 与 Deopt 的侵入 (极高):                | 4. 对 C2 与 Deopt 的侵入 (零侵入):               |
|    去优化必须支持直接修改躺在 Java 堆里的栈块!   |    C2 编译代码与去优化完全感知不到协程的存在!    |
+------------------------------------------------+-------------------------------------------------+
```

* **结论**：
  上游 JDK 21 的 Project Loom（见主线 [`stackChunkOop.hpp`](file:///Users/wujiahua/code/jdk/src/hotspot/share/oops/stackChunkOop.hpp) 与 [`continuationFreezeThaw.cpp`](file:///Users/wujiahua/code/jdk/src/hotspot/share/runtime/continuationFreezeThaw.cpp)）为了极致的单帧内存密度，把线程调用栈帧变成了受 GC 管理的堆内对象 `stackChunkOopDesc`，这与 JDK 16+ 的 `StackWatermark`、G1/ZGC 栈块屏障、C2 Return Barrier 以及 JDK 19+ 重写的全套 `java.net.Socket` / `java.nio` / `java.util.concurrent` 深度绑定，绝不能往 JDK 8u 硬搬。如果未来有协程需求，唯一符合 JDK 8u 工程边界的路线是类似 Dragonwell 8 `Wisp2` 的非侵入式独立栈协程。

---

## 二、G1 GC（JDK 19 ~ JDK 26，Thomas Schatzl 博客全系列）深度拆解与 Backport 评估

Oracle HotSpot GC 负责人 **Thomas Schatzl**（`https://tschatzl.github.io/`）在 JDK 19 ~ JDK 26 期间主导了 G1 GC 的三大历史性跃迁：**Native 内存大瘦身**、**无同步双卡表写屏障革命**与**尾部延迟尖峰清零**。

### 2.1 主线一：G1 Native 内存大瘦身三部曲（从 8GB 砍至 <600MB）

#### （1）JDK 20 `JDK-8210708`：合并并发标记双位图（Remove One Mark Bitmap，节省 1.56% Java 堆大小的 Native 内存）
* **历史痛点**：G1 的标记位图每 1 bit 对应堆中 8 Bytes，单张位图占 $\frac{1}{64} = 1.56\%$ 堆大小，传统的 `Prev Mark Bitmap` + `Next Mark Bitmap` 双位图固定吃掉 **$3.125\%$ 堆大小**的 Native 内存。之所以长期保留 `Prev` 位图，是因为老年代 Region 在并发标记结束到 Mixed GC 回收前夹杂着死对象（Dead Objects，其 `Klass*` 可能已被卸载），GC 暂停或并发重建 RSet 线性扫描堆时必须查 `Prev` 位图跳过死对象。
* **核心机制（Single Mark Bitmap + 并发 Region Scrubbing）**：
  1. 彻底删除 `Prev` 位图，全局仅保留唯一一张 Mark Bitmap；
  2. 在 `Remark` 暂停完成标记后，新增 **`Concurrent Scrubbing`（并发擦洗）** 阶段：并发线程遍历位图中的未标记死对象区间（Unmarked Intervals），**原地将死对象改写填充为合法的 JVM 填充数组（`FillerArray`，并在 `klass` 字编码标记为死对象填充物）**；
  3. 为解决并发 Scrubbing 期间突发 Young GC 暂停遍历老年代 Region 的竞态，每个 Region 引入 `pb`（**Parsable Bottom**）与 `tars`（**Top-At-Rebuild-Start**）双指针：
     * `[bottom, pb)`：尚未完成擦洗，STW GC 若需扫描此区间仍查唯一位图跳过死对象；
     * `[pb, tars)`：已完成擦洗，所有死对象均已变成合法大小的 `FillerArray`，可直接按 `p += obj->size()` 100% 线性跨步解析；
     * `[tars, top)`：Rebuild 启动后新分配的对象，隐式存活，直接线性遍历。
  4. 一旦 Scrubbing 完毕，整个老年代恢复 100% 线性可解析，立即在 `Cleanup` 后并发清零唯一位图供下一轮标记复用，永久省下 **1.56% 堆大小**的 Native 内存。

#### （2）JDK 20 `JDK-8137022` + JDK 21 `JDK-8225409`：重写自适应并发 Refinement 控制器并移除 Hot Card Cache（再省 0.2% 堆大小 Native 内存）
* **机制**：将并发 Refinement 从“静态队列水位线触发（易导致并发线程惊群唤醒）”改为“基于目标暂停时间 `-XX:MaxGCPauseMillis` 反推允许积压的最大脏卡预算，尽可能推迟 Refinement”。由于脏卡在队列中停留更久，针对同一张卡的重复写操作在写屏障过滤中天然合并（Coalescing），使得原本占 **0.2% 堆大小**的 **Hot Card Cache** 彻底失去存在价值并在 JDK 21 中被完整移除。

#### （3）JDK 24 `JDK-8336086` + JDK 25 `JDK-8343782`：Remembered Set 合并（Young 单一 RSet + Old 候选组共享 CardSet，RSet 峰值内存暴降 62.5%）
* **历史痛点**：当老年代同一张 512B 卡片（Card $C$）包含多个引用分别指向 10 个不同的 Young Region（或同批回收的多个 Old Region）时，由于以往每个 `HeapRegion` 独立维护各自的 RSet，Card $C$ 会被重复插入并存储 10 份，GC 暂停时还要额外查重合并。
* **核心机制**：
  * **JDK 24 (`JDK-8336086`)**：由于所有 Young Region（Eden + Survivor）在每次 GC 中永远 100% 一起被疏散回收，将全堆所有 Young Region 绑定到**全局唯一的一个共享 Young Remembered Set**，彻底消除指向不同年轻代 Region 的跨区同卡重复记录；
  * **JDK 25 (`JDK-8343782`)**：在 `Remark`/`Cleanup` 规划好 Mixed GC 疏散批次后，将预计在同一批 Mixed GC 中一起回收的多个候选 Old Region 编入同一个 [`G1CSetCandidateGroup`](file:///Users/wujiahua/code/jdk/src/hotspot/share/gc/g1/g1CSetCandidateGroup.hpp)，**共享同一个底层 `G1CardSet`**，使 64GB 堆下的 RSet 峰值内存从 **2.0 GB 骤降至 0.75 GB**（20GB 堆 `BigRAMTester` 从 JDK 8 的 **~8 GB** 降至 **<600 MB**）。

---

### 2.2 主线二：写屏障与吞吐量革命（`JDK-8340827` / JEP 522 双卡表 5 色状态机，彻底消灭 `StoreLoad` 与 `DirtyCardQueue`）

传统 G1 应用吞吐量长期落后 Parallel GC 10%~20% 的罪魁祸首，是引用赋值 `x.a = y` 后的 **Post-Write Barrier**。由于应用线程（Mutator）写脏卡片与后台并发 Refinement 线程清理扫描卡片同时操作**同一张 Card Table**，传统 G1 被迫在写屏障内插入昂贵的 **`OrderAccess::storeload()`（RISC-V `fence rw,rw` / x86 `lock addl`）** 全内存屏障以及 **`DirtyCardQueue` 线程局部队列入队逻辑**（高达 ~50 条指令）。

Thomas Schatzl 在 2025 年 2 月发表的《New Write Barriers for G1》（`JDK-8340827` / **JEP 522**，已合入本地主线 [`/Users/wujiahua/code/jdk`](file:///Users/wujiahua/code/jdk)）中，通过**双卡表物理隔离 + 5 色状态机**彻底砍掉了 `StoreLoad` 屏障与 `DirtyCardQueue`：

```cpp
// ==================== 传统 G1 Post-Write Barrier (~50 条指令，含 StoreLoad 与队列) ====================
void g1_traditional_post_barrier(oop* field_addr, oop new_val) {
  if (((uintptr_t)field_addr ^ (uintptr_t)new_val) >> RegionShift == 0) return; // Filter 1: 同 Region
  if (new_val == nullptr) return;                                               // Filter 2: null 引用

  CardValue* card_ptr = &card_table[(uintptr_t)field_addr >> 9];
  if (*card_ptr == g1_young_card_val()) return;                                 // Filter 3: 源在 Young 区

  OrderAccess::storeload(); // <-- 性能杀手 1: 全内存屏障 (RISC-V fence rw,rw)，防止并发清理漏标!

  if (*card_ptr == dirty_card_val()) return;                                    // Filter 4: 已是 Dirty
  *card_ptr = dirty_card_val();

  enqueue_to_dirty_card_queue(card_ptr); // <-- 性能杀手 2: 压入线程局部队列，满时调 Runtime C++ 慢路径!
}

// ==================== 全新 G1 Post-Write Barrier (JDK-8340827 / JEP 522，仅 ~10 条指令) ====================
void g1_new_post_barrier(oop* field_addr, oop new_val, JavaThread* thread) {
  if (((uintptr_t)field_addr ^ (uintptr_t)new_val) >> RegionShift == 0) return; // Filter 1: 同 Region
  if (new_val == nullptr) return;                                               // Filter 2: null 引用

  CardValue* card_ptr = &thread->card_table_base()[(uintptr_t)field_addr >> 9];
  if (*card_ptr == dirty_card_val()) return;                                    // Filter 3: 无屏障直接判 Dirty!

  *card_ptr = dirty_card_val(); // 直接写脏返回! 无 StoreLoad 屏障，无 DirtyCardQueue，无 Runtime 调用!
}
```

* **双卡表无锁切换协议（依赖 JEP 312 Thread-Local Handshake）**：
  1. 维护两张物理卡表（仅增加 0.2% 堆内存）：**Card Table**（仅供 Mutator 写脏，后台线程绝不清理它，因此 Mutator 无需 `StoreLoad` 屏障）与 **Refinement Table**（仅供后台 Refinement 线程清理和扫描）；
  2. 当脏卡达到阈值时，暂停 Refinement 线程，发起一次 **Thread-Local Handshake** 原子对调每个 `JavaThread` 的 `_card_table_base` 指针，再由后台线程扫描换下来的表。
* **5 色卡片状态机（5 Card Colors）**：
  * `clean` (`0xFF`)：干净卡；
  * `dirty` (`0x00`)：Mutator 刚写脏的卡；
  * `already-scanned`：后台已扫描过且含跨区引用，若 Mutator 未再次覆写则后续 Refinement 跳过，若 Mutator 再次写入则会被写屏障重新打回 `dirty`；
  * `to-collection-set`：包含指向下次必回收区域（Young Gen）的引用——**直接用卡片表自身标记替代插入 Young RSet 数据结构**；
  * `from-remset`：GC 暂停开始时将 Old RSet 刷入主卡表并与 Refinement Table 原地合并，彻底消除 GC 暂停期动态查重表。

---

### 2.3 主线三：长尾停顿尖峰（Pause Spikes）与 GCLocker 彻底清零

1. **JDK 22 `JDK-8140326` + JEP 423 (`JDK-8318706`) Region Pinning for G1（消灭 JNI `GCLocker`）**：
   * 前置改造 `JDK-8140326` 允许发生 Evacuation Failure 的 Young Region 保持为 Survivor Region（不再强行晋升为 Old Region），在下一次任意 Young GC 即可立即回收；
   * JEP 423 为每个 Region 引入 `_pinned_object_count` 原子计数，JNI `GetPrimitiveArrayCritical` 仅递增对应 Region 计数而不再锁死全局 `GCLocker`。GC 时通过 Evacuation Failure 路径**仅原地保留被 Pin 的数组，同一 Region 内的其他存活对象照常复制疏散**，彻底消灭 JNI 阻塞 GC 导致的百毫秒级业务停顿与假性 OOM。
2. **JDK 25 `JDK-8351405`：并发标记期统计入向引用计数（Incoming Reference Count，消除末次 Mixed GC 400ms+ 尖峰）**：
   * **根因**：以往在 `Remark` 阶段挑选老年代候选 Region 时，由于尚未重建 RSet，G1 只看每个 Region 的存活字节数（Live Bytes），导致一批“存活对象少但入向引用极多（未来 RSet 极度庞大）”的 Region 混入候选集，并被暂停时间预测器一路推迟积压到**最后一次 Mixed GC** 集中爆发（从 70ms 飙升至 400ms+）。
   * **解决**：在并发标记遍历对象图时顺手累加每个目标 Region 的跨区入向引用计数（Incoming Reference Count），在 `Remark` 期直接结合存活字节数与入向引用数评估回收效率，提前剔除高 RSet 毒瘤 Region 并均匀配比批次，彻底抹平末次 Mixed GC 尖峰。
3. **JDK 20 `JDK-8288966`（单次 GC 暂停内实时放大 PLAB）与 JDK 24 `JDK-8343189`（废除远古 SPARC 预测器初值）**：
   * `JDK-8288966` 允许在单次 GC 暂停内部根据线程 PLAB 分配频次动态倍增 PLAB 大小，消除 64+ 核机器突发晋升时的全局堆锁竞争；
   * `JDK-8343189` 更新了源于 20 年前 SPARC CPU 的过度悲观初始预测常数，解决冷启动初期 Eden 区过小导致的频繁 GC。

---

## 三、C2 编译器（JDK 19 ~ JDK 25）三大史诗级重构深度剖析

### 3.1 JEP 475: Late Barrier Expansion for G1（JDK 24，`JDK-8322295`）

* **主线源码位置**：
  * 平台无关 C2 框架：[`/Users/wujiahua/code/jdk/src/hotspot/share/gc/g1/c2/g1BarrierSetC2.hpp`](file:///Users/wujiahua/code/jdk/src/hotspot/share/gc/g1/c2/g1BarrierSetC2.hpp#L34-L114)、[`g1BarrierSetC2.cpp`](file:///Users/wujiahua/code/jdk/src/hotspot/share/gc/g1/c2/g1BarrierSetC2.cpp#L91-L348)
  * RISC-V 64 后端指令集规则：[`/Users/wujiahua/code/jdk/src/hotspot/cpu/riscv/gc/g1/g1_riscv.ad`](file:///Users/wujiahua/code/jdk/src/hotspot/cpu/riscv/gc/g1/g1_riscv.ad#L37-L280)
* **为什么传统的 Parse 期展开（Early Barrier Expansion）严重拖慢 C2？**
  在 JDK 8 ~ JDK 23 中，C2 在字节码解析（`Parse`）阶段遇到引用字段存储 `obj.f = val` 时，当场向 Ideal Graph 注入 30~40 个 Ideal 节点（3~4 个 `IfNode`、多个 `RegionNode`/`PhiNode`、`MemBarVolatile`、`LoadB`/`StoreB`、`CallLeafNoFP`）。这导致：
  1. C2 编译耗时增加 **10%~20%**，编译期内存消耗剧增；
  2. 大量方法因屏障节点膨胀触碰 `-XX:MaxNodeLimit`（默认 80000）而中断内联甚至放弃 C2 编译；
  3. 满图的屏障控制流切碎了基本块，干扰循环展开（Loop Unrolling）与指令调度。
* **JEP 475 四阶段 Late Expansion 流水线**：
  1. **Parse 期位掩码标记（Zero IR Overhead）**：仅生成单个普通 `StorePNode` / `StoreNNode`，通过 `access.set_barrier_data(...)` 标记 `G1C2BarrierPre = 1`、`G1C2BarrierPost = 2`、`G1C2BarrierPostNotNull = 4`（当 C2 证明写入值非空时直接省去 null 检查）；
  2. **Macro Expansion 期支配屏障消除**：在 [`G1BarrierSetC2::elide_dominated_barriers`](file:///Users/wujiahua/code/jdk/src/hotspot/share/gc/g1/c2/g1BarrierSetC2.cpp#L208-L320) 中消除緊跟在 `AllocateNode` 之后的新对象初始化字段屏障；
  3. **Matcher 指令选择与寄存器分配**：在 [`g1_riscv.ad:180-240`](file:///Users/wujiahua/code/jdk/src/hotspot/cpu/riscv/gc/g1/g1_riscv.ad#L180-L240) 中将带屏障标签的存储节点匹配为单一 `MachNode`（如 `g1StoreP`、`g1StoreN`、`g1EncodePAndStoreN`），通过 `effect(TEMP tmp1, TEMP tmp2, TEMP tmp3, KILL cr)` 由 `PhaseChaitin` 分配临时寄存器；
  4. **Out-of-line Stub 慢路径发射**：主指令流仅内联极短快路径，SATB 入队与 Runtime 调用慢路径通过 [`G1PreBarrierStubC2`](file:///Users/wujiahua/code/jdk/src/hotspot/share/gc/g1/c2/g1BarrierSetC2.hpp#L48-L69) 统一排放到 `nmethod` 末尾的 Stub 区，极大提升主循环 I-Cache 命中率。

---

### 3.2 C2 SLP（SuperWord）自动向量化引擎彻底重构（JDK 21 ~ JDK 25，Emanuel Peter 主导）

* **主线源码位置**：
  * [`/Users/wujiahua/code/jdk/src/hotspot/share/opto/mempointer.hpp`](file:///Users/wujiahua/code/jdk/src/hotspot/share/opto/mempointer.hpp#L1-L240)
  * [`/Users/wujiahua/code/jdk/src/hotspot/share/opto/vectorization.hpp`](file:///Users/wujiahua/code/jdk/src/hotspot/share/opto/vectorization.hpp#L1-L200)
  * [`/Users/wujiahua/code/jdk/src/hotspot/share/opto/vtransform.hpp`](file:///Users/wujiahua/code/jdk/src/hotspot/share/opto/vtransform.hpp#L1-L120)
  * [`/Users/wujiahua/code/jdk/src/hotspot/share/opto/superwordVTransformBuilder.hpp`](file:///Users/wujiahua/code/jdk/src/hotspot/share/opto/superwordVTransformBuilder.hpp#L1-L89)
* **三大架构跃迁**：
  1. **跃迁一：代数规范化线性指针模型 [`MemPointer`](file:///Users/wujiahua/code/jdk/src/hotspot/share/opto/mempointer.hpp#L140-L215) 与 `VPointer`（`JDK-8324751`）**：
     * 取代了过去只能硬匹配固定 `AddP` 语法树深度的 `SWPointer`。`MemPointerParser` 对任意复杂的地址表达式（含多维数组、`Unsafe`、`ByteBuffer`、FFM `MemorySegment`）做有界 BFS 展开，穿过 `AddP`、`AddI/L`、`SubI/L`、`MulI/L`、`LShiftI/L`、`ConvI2L`，将其代数化简归并为唯一的规范线性多项式（Canonical Linear Form）：
       $$\text{pointer} = \text{con} + \sum_{k=1}^{m} \left(\text{scale}_k \times \text{variable}_k\right)$$
     * 全程采用防溢出类型 **`NoOverflowInt`** 计算指针距离与别名关系（`MemPointerAliasing`），彻底根治了历史上的 32 位偏移溢出漏洞。
  2. **跃迁二：独立向量变换图 [`VTransform`](file:///Users/wujiahua/code/jdk/src/hotspot/share/opto/vtransform.hpp#L32-L120) 与盈利性成本模型（Cost Model，`JDK-8332168` / `JDK-8340093`）**：
     * 取代了旧版 `SuperWord::output()` 直接在 C2 Ideal Graph 上原地破坏性改写的脆弱做法。
     * 引入五阶段无损流水线：**Construction**（由 `SuperWordVTransformBuilder` 根据 `PackSet` 构建独立的 `VTransformGraph`，原 C2 图分毫未动）$\rightarrow$ **Optimize**（将非严格顺序的循环内水平归约 `VTransformReductionVectorNode` 外提到循环后，循环内改为高吞吐逐通道累加）$\rightarrow$ **Schedule**（拓扑排序与依赖环检测，若有环则无损 Bailout）$\rightarrow$ **Cost-Model**（对比标量循环成本与向量化循环成本，剔除负优化）$\rightarrow$ **Apply**（一键生成 `VectorNode` 并重建 Memory Graph）。
  3. **跃迁三：运行时投机性别名与对齐检查（Speculative Aliasing Checks，`JDK-8324751`）**：
     * 配合 Loop Auto-Vectorization Predicate / Multiversioning，在循环头前动态生成运行时指针区间不重叠断言（`[low_a, high_a) ∩ [low_b, high_b) == ∅`），解决了无法在编译期静态证明两个数组或两个 `MemorySegment` 不重叠时的向量化难题。

---

### 3.3 `MergeStores` 相邻标量写合并优化（JDK 23，`JDK-8318446`）

* **主线源码位置**：[`/Users/wujiahua/code/jdk/src/hotspot/share/opto/memnode.cpp:3306-3915`](file:///Users/wujiahua/code/jdk/src/hotspot/share/opto/memnode.cpp#L3306-L3915)
* **核心机制**：
  在非循环代码（如序列化框架 Kryo/Fastjson/Protobuf、网络缓冲 `ByteBuf`、`String` 编码拼装）中，经常出现沿内存链连续写入相邻偏移的标量存储序列：
  ```java
  // 案例 1: 将 32 位 int 拆分为小端序 4 字节连续写入
  a[i + 0] = (byte) (v >>  0);
  a[i + 1] = (byte) (v >>  8);
  a[i + 2] = (byte) (v >> 16);
  a[i + 3] = (byte) (v >> 24);

  // 案例 2: 连续写入多个常数字符
  buf[p + 0] = 'H';
  buf[p + 1] = 'T';
  buf[p + 2] = 'T';
  buf[p + 3] = 'P';
  ```
  `MergeStores` 在 `StoreNode::Ideal` 阶段沿 `MemNode::Memory` 链向上回溯，利用 [`MemPointer`](file:///Users/wujiahua/code/jdk/src/hotspot/share/opto/mempointer.hpp) 证明地址相邻且无中间读取干扰后，直接将 2/4/8 条独立的 `StoreB` / `StoreC` / `StoreI` 折叠为**单条 16/32/64 位 `StoreC` / `StoreI` / `StoreL`**（在 RISC-V 上将 4 条 `sb` + 3 条 `srli` 压缩为单条 `sw` 或 `sd` 指令）！

---

## 四、`riscv-port-jdk8u` 已完成状态盘点与后续 Backport 分级矩阵

### 4.1 之前规划的 Stage B（Wave 2.1 ~ Wave 2.4）完成状态精确核对

对照我们在 Phase 7 结束时列出的 Stage B（Wave 2）四项候选清单，经过 Phase 8B 的实战推进与 820/820 全量 `jtreg` 验收，当前各子项的**真实代码落地状态**如下：

| 原始规划子项 | 当前完成状态 | 已落地代码位置与实测详情 | 剩余待办 |
| :--- | :---: | :--- | :--- |
| **Wave 2.1：CodeCache 蹦床存根去重共享** (`JDK-8280152`) | **✅ 100% 已完成** | 已在 [`codeBuffer.hpp:518-555`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/asm/codeBuffer.hpp#L518-L555)、[`codeBuffer.cpp:1015-1071`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/asm/codeBuffer.cpp#L1015-L1071)、[`macroAssembler_riscv.cpp:695-755`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp#L695-L755)、C2 [`output.cpp:1505-1515`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/output.cpp#L1505-L1515) 与 C1 [`c1_Compilation.cpp:315-325`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/c1/c1_Compilation.cpp#L315-L325) 完整实现。同一 `nmethod` 内相同目标共享唯一 Trampoline Stub。 | 无（已全部收官） |
| **Wave 2.2：`Zicond` 条件清零扩展无分支 `CMove` 规则** (`JDK-8339526`) | **✅ 100% 已完成** | 已在 [`macroAssembler_riscv.cpp:4906-5016`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp#L4906-L5016)（`cmov_zicond`, `enc_cmove`）、[`riscv.ad`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv.ad)（`CMoveI/L/P/N`）与无分支 `encode/decode_heap_oop` 中完整实现，并在 QEMU 8.2.2 `+UseZicond` 下修复了 `czero.eqz`/`czero.nez` 极性反转 Bug。 | 无（已全部收官） |
| **Wave 2.3：密码学算子加速桩** (`SHA-1` / `SHA-256` / `SHA-512` / `AES` / `CBC` / `GHASH`) | **✅ 100% 已完成** | **SHA-1 / SHA-256 / SHA-512 单块与多块**已在 [`stubGenerator_riscv.cpp:2700-3127`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp#L2700-L3127) 实现；**RVV Vector Crypto (`Zvkned`/`Zvkg`/`Zvbb`/`Zvbc`) 加速的 `AES` 单块、多块 `CBC` 与 `GHASH` 桩**已在 [`stubGenerator_riscv.cpp:3128-3545`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp#L3128-L3545) 与 [`library_call.cpp:6692-6707`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/library_call.cpp#L6692-L6707) 完整落地，`TestAESMain.java`（ECB/CBC/GCM 对齐与非对齐）100% 通过。 | 无（已全部收官） |
| **Wave 2.4：RVV 1.0 (`riscv_v.ad`) C2 SuperWord 向量化** | **✅ 100% 已完成** | 已在 [`register_riscv.hpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/register_riscv.hpp) 定义 `VectorRegister` (`v0..v31`)，并在 [`riscv.ad`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv.ad) 与新建的 [`riscv_v.ad`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv_v.ad) 中完整实现 64-bit (`vecD`) 与 128-bit (`vecX`) SuperWord 向量化规则，9 项 SuperWord 向量化 `jtreg` 测试 100% 全绿通过。 | 无（已全部收官） |
| **JDK 23/25 `MergeStores` 相邻标量写合并** (`JDK-8318446` + `JDK-8347405`) | **✅ 100% 已完成** | 已在 [`memnode.cpp:2468-3206`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/memnode.cpp#L2468-L3206)、[`compile.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/share/vm/opto/compile.cpp) 完整移植常量合并、小端移位合并与大端 `ReverseBytes` (`rev8`) 合并，通过 [`TestMergeStores.java`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/test/compiler/c2/TestMergeStores.java) 与 `-XX:+PrintOptoAssembly` 验证。 | 无（已全部收官） |
| **Phase 9.5：RVV + `Zvbc` `CRC32`、`copy_memory_v`、`clear_array_v` 与 UTF-16 `String`/`Array` 向量化算子** | **✅ 100% 已完成** | 已在 [`stubRoutines_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubRoutines_riscv.cpp)、[`macroAssembler_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/macroAssembler_riscv.cpp)、[`stubGenerator_riscv.cpp`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/stubGenerator_riscv.cpp)、[`riscv.ad`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv.ad) 与 [`riscv_v.ad`](file:///Users/wujiahua/code/riscv-port-jdk8u/hotspot/src/cpu/riscv/vm/riscv_v.ad) 完整实现 `vector_update_crc32` + `kernel_crc32_vclmul_fold`、`copy_memory_v`、`clear_array_v` 以及 `vstring_compare`/`vstring_equals`/`varray_equals`/`vstring_indexof_con1`/`vencode_iso_array`。 | 无（已全部收官） |

---

### 4.2 面向 `riscv-port-jdk8u` 的高版本特性 Backport 可行性与 ROI 全景分级表

结合本文档的深度分析，我们将 JDK 19 ~ JDK 26 的 C2、GC 与 Runtime 特性划分为三个明确的执行等级：

| 等级 | 特性名称与来源版本 | 核心收益 | 架构侵入性与风险 | 决策与落地状态 |
| :---: | :--- | :--- | :--- | :--- |
| **Tier A**<br>*(黄金区：零外部破坏、高收益、自包含)* | **1. C2 RVV 1.0 `riscv_v.ad` SuperWord 向量化引擎** (Wave 2.4 收官) | 循环数组计算、归约、字节处理获得 **2x ~ 8x** SIMD 加速 | 纯后端新增 `riscv_v.ad` 与 `reg_mask_init` 向量掩码，不改共享对象模型 | **✅ Phase 9 已完成并验证** |
| **Tier A** | **2. C2 `MergeStores` 相邻标量写合并** (JDK 23 `JDK-8318446` + JDK 25 `JDK-8347405`) | 自动将 2/4/8 次连续 `byte`/`short`/`int` 写入合并为单条 `sh`/`sw`/`sd`（含大端 `rev8`），序列化提速 **2x ~ 4x** | 纯 C2 `StoreNode::Ideal` 自包含优化，0 外部感知 | **✅ Phase 9 已完成并验证** |
| **Tier A** | **3. AES / CBC / GHASH 向量密码学 Stubs** (Wave 2.3 收官) | TLS/HTTPS 流量加密与 GCM 认证获得数量级吞吐提升 | 纯 `stubGenerator_riscv.cpp` 与 `assembler_riscv.hpp` 内部实现 | **✅ Phase 9 已完成并验证** |
| **Tier A** | **4. G1 暂停内动态放大 PLAB (`JDK-8288966`) + 现代化预测器初值 (`JDK-8343189`)** | 消除多核突发晋升时的全局锁竞争尖峰，改善冷启动初期 Eden 区过小问题 | 仅修改 G1 分配器与 `G1Analytics` 常数，不到 150 行代码，极低风险 | **⏸️ 暂缓（待后续按需评估）** |
| **Tier B**<br>*(审慎区：中等复杂度)* | **5. G1 并发标记统计 Region 入向引用计数轻量版** (JDK 25 `JDK-8351405` 思想适配) | 在 `Cleanup`/Mixed GC 排序候选老年代 Region 时结合 RSet 规模与存活率，压平末次 Mixed GC 尖峰 | 在 JDK 8u 中可直接读取已维护的 `OtherRegionsTable::occupied()` 参与 `CollectionSetChooser` 排序 | **⏸️ 暂缓（待后续按需评估）** |
| **Tier C**<br>*(禁区：破坏兼容性或强耦合前置重构)* | **6. 64-bit MarkWord 紧凑对象头** (Project Lilliput, JEP 450/519) | 缩减 4B 对象头 | 强依赖废除偏向锁 + 重写 Lightweight Locking + 彻底破坏 JDK 8 `Unsafe` (offset 8/12/16) 与 SA/JOL/MAT/Arthas 生态 | **⛔ 坚决不碰** |
| **Tier C** | **7. 上游原版 Project Loom 虚拟线程** (JEP 444 `stackChunkOop`) | 堆内栈分块虚拟线程 | 强依赖 `StackWatermark`、GC 栈块扫描、C2 Return Barrier 与 `java.base` I/O 重写 | **⛔ 坚决不碰（若有需求仅考虑独立栈 Wisp2 模式）** |
| **Tier C** | **8. G1 双卡表写屏障 (JEP 522) / JEP 475 Late Barrier Expansion / 单标记位图 (`JDK-8210708`)** | 降低写屏障与位图内存开销 | 强依赖 JEP 312 Thread-Local Handshakes、JDK 11+ `BarrierSetC2` 虚函数重构与 JDK 18+ `G1CardSet` | **⛔ 坚决不碰** |
