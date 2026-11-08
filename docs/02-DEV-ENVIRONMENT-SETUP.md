# 02 - Docker 交叉开发与调试环境搭建指南 (Dev Environment Setup)

本文档旨在供 **人类开发者** 与 **AI Coding Agent** 快速在 Apple Silicon Mac（Darwin aarch64）上拉起全套开箱即用的 JDK 8u RISC-V 交叉编译、运行与指令级单步调试流水线。

> [!IMPORTANT]
> **AI Coding Agent 容器调用铁律（防 `command not found: docker` 与 `No such container` 错误）**：
> 1. **非交互式 Zsh `PATH` 注入**：macOS 非交互式 Shell 默认不包含 Docker 路径，每次调用 `run_command` 必须前置：
>    `export PATH="$HOME/.docker/bin:/Applications/Docker.app/Contents/Resources/bin:$PATH"`
> 2. **无常驻命名容器（严禁盲目 `docker exec riscv-jdk8u-dev`）**：本项目采用无状态一次性容器模式（镜像名：**`jdk8u-riscv-builder:latest`**），不存在名为 `riscv-jdk8u-dev` 的常驻容器！所有容器内命令统一通过以下标准范式或 [`docker/make.sh`](file:///Users/wujiahua/code/riscv-port-jdk8u/docker/make.sh)、[`docker/qemu-java.sh`](file:///Users/wujiahua/code/riscv-port-jdk8u/docker/qemu-java.sh) 执行：
>    ```bash
>    export PATH="$HOME/.docker/bin:/Applications/Docker.app/Contents/Resources/bin:$PATH"
>    docker run --rm -v /Users/wujiahua/code/riscv-port-jdk8u:/workspace jdk8u-riscv-builder:latest bash -c "cd /workspace && ..."
>    ```

---

## 一、环境拓扑与架构设计

```mermaid
flowchart LR
    subgraph macOS_Host["Mac 宿主机 (Apple Silicon arm64)"]
        LocalRepo["本地源码仓库<br/>/Users/wujiahua/code/riscv-port-jdk8u"]
        RefJDK["主线参考源码 (只读)<br/>/Users/wujiahua/code/jdk"]
        VSCode["IDE / 本地编辑器"]
    end

    subgraph Docker_Container["Docker 容器 (Ubuntu 20.04 arm64 原生运行)"]
        MountCode["/workspace (读写挂载)"]
        MountRef["/reference_jdk (只读挂载)"]
        GCC["GCC 9.4 交叉编译器<br/>riscv64-linux-gnu-gcc/g++"]
        BootJDK["Boot JDK 8<br/>openjdk-8-jdk-arm64"]
        QEMU["QEMU 用户态仿真器<br/>qemu-riscv64-static"]
        GDB["多架构调试器<br/>gdb-multiarch"]
    end

    LocalRepo <-->|"挂载卷 Volume"| MountCode
    RefJDK <-->|"挂载卷 Volume"| MountRef
    MountCode --> GCC
    GCC -->|"生成 riscv64 ELF"| QEMU
    GDB <-->|"端口 1234 GDB 协议"| QEMU
```

* **原生性能**：构建容器本身为 `linux/arm64`，直接在 Apple Silicon 物理核心上原生执行，编译吞吐极高（几十秒内完成 HotSpot 全量编译），完全避免了在 macOS 宿主层直接模拟 x86 或 RISC-V 编译器的巨幅性能损耗。
* **隔离与便携**：所有 Linux 系统级构建依赖（bison, flex, x11, alsa, cups, gawk）全部封印在容器镜像内，宿主机 Mac 仅需安装 Docker Desktop 或 OrbStack。

---

## 二、工具箱脚本清单（全部位于 `docker/` 目录）

项目在 [`docker/`](file:///Users/wujiahua/code/riscv-port-jdk8u/docker) 提供了全流程开箱即用脚本（均已具备 `+x` 权限）：

| 脚本路径 | 作用说明 | 典型执行示例 |
| :--- | :--- | :--- |
| [`docker/build-image.sh`](file:///Users/wujiahua/code/riscv-port-jdk8u/docker/build-image.sh) | 构建或重新构建 `jdk8u-riscv-builder:latest` 基础镜像 | `./docker/build-image.sh` |
| [`docker/shell.sh`](file:///Users/wujiahua/code/riscv-port-jdk8u/docker/shell.sh) | 以交互式 Bash 终端进入容器环境，挂载源码与参考库 | `./docker/shell.sh` |
| [`docker/configure.sh`](file:///Users/wujiahua/code/riscv-port-jdk8u/docker/configure.sh) | 执行 RISC-V 目标配置，生成 Makefile | `./docker/configure.sh slowdebug` |
| [`docker/make.sh`](file:///Users/wujiahua/code/riscv-port-jdk8u/docker/make.sh) | 在容器中并发执行编译 | `./docker/make.sh hotspot` 或 `images` |
| [`docker/qemu-java.sh`](file:///Users/wujiahua/code/riscv-port-jdk8u/docker/qemu-java.sh) | 通过 QEMU 用户态仿真直接运行编译生成的 `java` | `./docker/qemu-java.sh -version` |
| [`docker/qemu-gdb.sh`](file:///Users/wujiahua/code/riscv-port-jdk8u/docker/qemu-gdb.sh) | 启动 QEMU GDBServer 并自动附加 `gdb-multiarch` | `./docker/qemu-gdb.sh -version` |

---

## 三、新人 / AI Coding Agent 快速上手指南（四步走）

如果你是一位刚接触该项目的工程师，或者协助开发的环境搭建 Agent，只需在项目根目录按顺序执行以下指令：

### 第 1 步：确认 Docker 引擎可用
在 Mac 宿主终端执行：
```bash
docker version
```
确保客户端与服务端正常连通（架构显示为 `linux/arm64`）。若提示 `command not found: docker`，请确认已启动 Docker Desktop 或 OrbStack，并将 `$HOME/.docker/bin` 加入 `PATH`。

### 第 2 步：构建 Docker 开发镜像（内置三级智能网络与 AI Agent 协同策略）
```bash
bash ./docker/build-image.sh
```
为了兼顾不同开发者的网络环境（直连、公司代理、国内镜像），镜像构建脚本内置了**三级智能网络路由策略（3-Tier Network Strategy）**：

```mermaid
flowchart TD
    Start(["开始构建 ./docker/build-image.sh"]) --> T1{"Tier 1: 探测 Ubuntu 官方源<br/>(curl ports.ubuntu.com)"}
    T1 --"直连畅通 (2秒超时内)"--> Official["直接使用官方源构建<br/>(无需代理, 无需镜像)"]
    T1 --"直连超时/阻断"--> T2_Check{"Tier 2: 探测本地代理<br/>(Clash Verge 7897 / Clash 7890<br/>或环境变量 HTTP_PROXY)"}
    
    T2_Check --"检测到代理并测试可用"--> ProxyOfficial["通过宿主代理直连官方源<br/>(Mac 自动映射 host.docker.internal)"]
    T2_Check --"未检测到代理"--> Interactive{"是否交互式终端/AI对话?"}
    
    Interactive --"用户输入有效代理"--> ProxyOfficial
    Interactive --"用户跳过 / 非交互环境"--> T3["Tier 3: 自动兜底国内镜像<br/>(启用中科大 USTC 镜像源加速)"]
    
    Official --> Done(["执行 docker build 完成镜像"])
    ProxyOfficial --> Done
    T3 --> Done
```

* **Tier 1 (首选直连)**：首先探测能否直连官方源 `ports.ubuntu.com`。若直连顺畅，以 100% 纯净官方源完成构建；
* **Tier 2 (代理穿透)**：若直连受阻，脚本会自动嗅探宿主机代理端口（Mac 常见 Clash Verge 7897、Clash 7890 等，并自动映射为容器内可达的 `host.docker.internal:<port>`）。若在交互式终端下未嗅探到，会主动提示用户输入代理；
* **Tier 3 (镜像兜底)**：若开发者无代理或直接回车跳过，脚本自动平滑回退至国内高可用镜像源（中科大 USTC 镜像），确保环境构建绝不中断；
* **产出镜像**：`jdk8u-riscv-builder:latest`。

#### AI Coding Agent 新人引导规范（Network Onboarding SOP）
当同事拉起一个全新的 AI Coding Agent（如 Claude Code / Antigravity / Cline 等）协助搭建环境时，Agent 应遵循以下标准化工作流：
1. **自动执行构建**：直接执行 `bash ./docker/build-image.sh`；
2. **感知网络状态**：
   * 若输出 `[Tier 1 命中]`，Agent 无需打扰用户，继续执行配置；
   * 若输出 `[Tier 2 命中]`，已自动复用用户的本地代理（如 Clash Verge 7897），无需人工干预；
   * 若直连与自动探测均失败，且环境处于无代理状态，Agent 可主动向同事询问：*“检测到直连官方源超时，请问本地是否有 HTTP 代理（如 Clash Verge 端口）？若有可提供给我；若无，我将为您自动启用国内中科大镜像完成极速构建。”*
   * 若同事提供了代理（如 `http://127.0.0.1:7897`），Agent 可通过环境变量传参执行：`PROXY=http://127.0.0.1:7897 bash ./docker/build-image.sh`；若同事未提供或没有代理，Agent 直接让脚本回退到 Tier 3 镜像兜底，确保构建闭环。

### 第 3 步：运行初次 Configure
```bash
bash ./docker/configure.sh slowdebug
```
* 配置成功后，会生成 `build/linux-riscv64-normal-server-slowdebug/` 目录以及 `spec.gmk`、`hotspot-spec.gmk`；
* 核心参数校验点：
  * `OpenJDK target: OS: linux, CPU architecture: riscv, address length: 64`
  * `C Compiler: Version 9.4.0 (at /usr/bin/riscv64-linux-gnu-gcc)`
  * `Boot JDK: openjdk version "1.8.0_452"`

### 第 4 步：编译与执行验证
```bash
# 仅编译 HotSpot 核心虚拟机
bash ./docker/make.sh hotspot

# 验证 QEMU 执行
bash ./docker/qemu-java.sh -version
```

---

## 四、调试工作流：GDB 多架构单步汇编调试

当我们在实现汇编发射或模板解释器时，需要观察 RISC-V 虚拟 CPU 的通用寄存器（`x0~x31`）状态与 PC 指针：

1. **直接启动调试脚本**：
   ```bash
   bash ./docker/qemu-gdb.sh -version
   ```
2. **底层原理**：
   * 脚本在后台启动 `qemu-riscv64-static -g 1234 -cpu rv64,c=true,v=true`；
   * 自动在容器前台唤起 `gdb-multiarch`；
   * 自动执行以下 GDB 初始化指令：
     ```gdb
     set architecture riscv:rv64
     target remote localhost:1234
     set sysroot /usr/riscv64-linux-gnu
     ```
3. **常用调试命令**：
   ```gdb
   b StubGenerator_generate_initial
   b MacroAssembler::align
   layout asm
   layout regs
   stepi
   info registers
   ```

---

## 五、Autoconf 规则修改注意事项

当修改了 [`common/autoconf/`](file:///Users/wujiahua/code/riscv-port-jdk8u/common/autoconf) 下的 `.m4` 文件（例如 `platform.m4`）后，必须重新生成 `generated-configure.sh`：
```bash
# 进入容器终端
bash ./docker/shell.sh

# 在容器内执行重生成
bash common/autoconf/autogen.sh
```
`autogen.sh` 会调用容器内的 `autoconf 2.69` 重新生成顶层的配置脚本。

---

## 六、多宿主支持：Mac 本地开发 vs 远程 x86_64 / arm64 Linux 物理服务器开发

由于当前团队尚无 RISC-V 物理开发板或服务器，所有开发工作均依赖交叉编译与 QEMU 指令仿真。为了支持不同同事的开发习惯，本项目工具链经过特别设计，**100% 同时支持 Mac 本地环境与远程 Linux 物理机器**：

```mermaid
flowchart TD
    subgraph Dev_Surfaces["开发场景矩阵 (均无需 RISC-V 物理芯片)"]
        SceneA["场景 A: Apple Silicon Mac (本地开发)<br/>• 宿主架构: aarch64 (Darwin)<br/>• 容器引擎: Docker Desktop / OrbStack<br/>• 运行: 原生 aarch64 Linux 容器"]
        SceneB["场景 B: 远程 x86_64 Linux 物理服务器<br/>• 宿主架构: x86_64 (Intel Xeon / AMD EPYC)<br/>• 开发者连接: VSCode Remote-SSH / CLion<br/>• 运行: 原生 x86_64 容器 + riscv64 交叉工具链"]
        SceneC["场景 C: 远程 aarch64 Linux 物理服务器<br/>• 宿主架构: aarch64 (Kunpeng / Ampere / Graviton)<br/>• 开发者连接: VSCode Remote-SSH<br/>• 运行: 原生 aarch64 容器 + riscv64 交叉工具链"]
    end

    subgraph Uniform_Output["同一编译与执行标准 (完全一致)"]
        Build["./docker/build-image.sh<br/>(自动适配 host 架构，生成统一镜像)"]
        Conf["./docker/configure.sh<br/>(自动探测 Boot JDK 路径)"]
        Make["./docker/make.sh hotspot<br/>(编译产出完全一致的 riscv64 ELF)"]
        Emulate["./docker/qemu-java.sh<br/>(通过 qemu-riscv64-static 仿真运行)"]
    end

    SceneA --> Uniform_Output
    SceneB --> Uniform_Output
    SceneC --> Uniform_Output
```

### 6.1 远程 Linux 物理服务器开发操作指引
如果同事通过 SSH 登录到公司内网的 x86_64 或 aarch64 物理服务器进行开发：
1. **依赖准备**：目标服务器上只需安装 Docker 服务，无需安装任何交叉编译器或 QEMU（全部封装在容器镜像中）；
2. **源码拉取与构建镜像**：
   ```bash
   git clone <repo_url> riscv-port-jdk8u
   cd riscv-port-jdk8u
   bash ./docker/build-image.sh
   ```
   *构建脚本中的 Dockerfile 会自动检测当前宿主机是 `amd64` 还是 `arm64`，并自动挂载正确的 Ubuntu 归档与 Ports 源，产出 `jdk8u-riscv-builder:latest`*；
3. **日常构建与调试**：
   远程操作与 Mac 本地完全一致：
   * `./docker/configure.sh`（自动兼容 `/usr/lib/jvm/java-8-openjdk-amd64` 与 `arm64`）；
   * `./docker/make.sh hotspot`；
   * `./docker/qemu-java.sh -version`（在远程 Linux 服务器上通过 `qemu-riscv64-static` 用户态仿真运行）；
   * `./docker/qemu-gdb.sh`（暴露 1234 端口，可直接通过 VSCode 的 `launch.json` 远程附加调试）。

### 6.2 代理穿透原理与各环境配置指南（Proxy Networking）
在没有国内镜像、直连官方源的环境下，很多开发者本地开启了代理工具（如 Clash Verge 7897 端口、Clash 7890 端口等）。但在 Docker 容器中直接使用 `127.0.0.1:7897` 会失败，因为**容器内部的 `127.0.0.1` 指向容器自身，而非 Mac / Linux 宿主机**。

本项目已通过自动化机制彻底化解该网络阻碍：
* **Mac 本地环境（Docker Desktop / OrbStack）**：
  * 宿主机的回环地址在容器中映射为虚拟域名 **`host.docker.internal`**；
  * [`docker/build-image.sh`](file:///Users/wujiahua/code/riscv-port-jdk8u/docker/build-image.sh) 会通过 `nc -z` 自动扫描 Mac 本地常见代理端口（7897、7890、1087 等），一旦检测到开启，自动注入 `--build-arg HTTP_PROXY=http://host.docker.internal:7897`，实现零配置秒级拉取官方源；
* **远程 Linux 物理服务器环境**：
  * 开发者在 Bash 终端中执行 `export http_proxy=http://127.0.0.1:<port>` 或使用公司内网代理；
  * `docker/build-image.sh` 会自动读取宿主机的环境变量 `$http_proxy` 与 `$https_proxy` 并注入构建，确保无论在任何网络拓扑下，均能稳定直连官方源。

---

## 七、混合工具链演进：Ubuntu 20.04 (GCC 9.4) + Ubuntu 24.04 (QEMU 8.2.2) 与二进制包装器架构

随着 Phase 7 / Phase 8 引入 RISC-V 现代扩展指令集（**`Zba` / `Zbb` / `Zbs` Bitmanip v1.0**、**`Zicond` 条件置零 v1.0**、**`RVV 1.0` 向量扩展** 以及 Linux **`riscv_hwprobe` (syscall 258)**），工具链与测试基础设施经历了关键的架构升级：

### 7.1 为什么采用“Ubuntu 20.04 编译底座 + Ubuntu 24.04 (`noble`) QEMU 8.2.2”混合架构？

| 维度 | 纯 Ubuntu 20.04 (`focal`) | 纯 Ubuntu 24.04 (`noble`) | **本项目混合架构（Focal 底座 + Noble `qemu-user-static`）** |
| :--- | :--- | :--- | :--- |
| **交叉编译器** | `gcc-9-riscv64-linux-gnu` (9.4.0) | `gcc-13-riscv64-linux-gnu` (13.2.0) | **`gcc-9-riscv64-linux-gnu` (9.4.0)** |
| **目标 Glibc Sysroot** | `glibc 2.31`（高兼容性基线） | `glibc 2.39`（无法在旧系统运行） | **`glibc 2.31` (`/usr/riscv64-linux-gnu`)** |
| **JDK 8u C++98 兼容性** | 原生零报错支持 | GCC 13 对旧式 C89/C++98 语法大量报错 | **原生零报错支持** |
| **QEMU 版本** | `QEMU 4.2.1` (2019 年发布) | `QEMU 8.2.2` (2024 年发布) | **`QEMU 8.2.2` (`1:8.2.2+ds-0ubuntu1`)** |
| **RISC-V 新指令支持** | 仅支持 `rv64imafdc`，执行 `Zba`/`Zbb`/`Zbs`/`Zicond`/`RVV 1.0` 直接抛 `SIGILL` | 完整支持 `Zba`/`Zbb`/`Zbs`/`Zicond`/`RVV 1.0` 与 `riscv_hwprobe` | **完整支持 `Zba`/`Zbb`/`Zbs`/`Zicond`/`RVV 1.0` 与 `riscv_hwprobe`** |

* **实现原理**：
  * `qemu-user-static`（`/usr/bin/qemu-riscv64-static`）是 **100% 静态链接（Statically Linked）** 的独立 `aarch64` ELF 可执行文件，不依赖容器内任何动态库。
  * 在 [`docker/Dockerfile`](file:///Users/wujiahua/code/riscv-port-jdk8u/docker/Dockerfile#L70-L78) 中，完成 Ubuntu 20.04 交叉编译链与目标库安装后，单独从 Ubuntu 24.04 (`noble`) 源拉取并安装 `qemu-user-static`（`1:8.2.2+ds-0ubuntu1`），并将其同步到 [`docker/bin/qemu-riscv64-static`](file:///Users/wujiahua/code/riscv-port-jdk8u/docker/bin/qemu-riscv64-static)。

### 7.2 为什么需要 `qemu-riscv64-wrapper`？（第一性原理拆解跨架构执行的四大底层死穴）

初次看到 [`docker/run-jtreg.sh`](file:///Users/wujiahua/code/riscv-port-jdk8u/docker/run-jtreg.sh#L56-L72) 把编译出来的 RISC-V `bin/java` 重命名为 `bin/java.bin`，再把一个 33 行 C 代码编译出的 [`qemu-riscv64-wrapper`](file:///Users/wujiahua/code/riscv-port-jdk8u/docker/bin/qemu-riscv64-wrapper.c) 放在 `bin/java` 的位置，直觉上一定会觉得：**“这看起来像个 Hack，为什么不能直接运行 RISC-V 的 `bin/java`？”**

要彻底看懂这个设计，只需顺着 Linux 内核执行跨架构程序的链路，看清**如果什么都不包、直接裸跑 RISC-V `bin/java` 会撞上的 4 个底层死穴**：

---

#### 【死穴 1】Docker Desktop 宿主机内核 `binfmt_misc` 的 `F (fix_binary)` 锁死机制
* 当你在 Apple Silicon Mac (`arm64` 芯片) 的 Docker 容器里直接执行 `./bin/java`（一个 `riscv64` ELF 二进制）时，宿主机 CPU 并不认识 RISC-V 指令。
* 它之所以能运行，是因为 Docker Desktop 在启动底层 Linux 虚拟机时，向内核注册了 `/proc/sys/fs/binfmt_misc/riscv64` 规则：
  ```text
  enabled
  interpreter /usr/bin/qemu-riscv64-static
  flags: POCF
  magic 7f454c460201010000000000000000000200f300
  ```
* **致命陷阱在于 `flags: POCF` 中的 `F`（`fix_binary`）标志**：
  Linux 内核规定，一旦 `binfmt_misc` 注册时带了 `F` 标志，**内核会在 Docker Desktop 启动的那一刻打开虚拟机内置的旧版 `qemu-riscv64-static` 文件句柄并死死缓存在内核内存里**。
* 这意味着：哪怕你在容器里用 `apt-get` 把 `/usr/bin/qemu-riscv64-static` 升级到了最新的 `8.2.2`，只要你直接裸跑 `./bin/java` 触发内核默认拦截，内核依然会用它自己缓存的旧版 QEMU 去执行，除非你显式在用户态调用新版的 `/workspace/docker/bin/qemu-riscv64-static`！

---

#### 【死穴 2】内核 `binfmt_misc` 无法传命令行参数，且 Java `ProcessBuilder` 会清空环境变量
* 内核 `binfmt_misc` 只能机械地把可执行文件路径传给 QEMU，**不支持在内核注册表里配置 `-cpu rv64,zba=true,zbb=true,zbs=true,zicond=true,v=true,vlen=256,vext_spec=v1.0` 等命令行参数**。
* 也许你会想：“QEMU 不是支持 `QEMU_CPU` 和 `QEMU_LD_PREFIX` 环境变量吗？”
  在手动跑单条命令时确实可以；但在跑 `jtreg` 全量测试时，**大量测试会通过 Java 的 `ProcessBuilder` / `Runtime.exec()` 派生子进程（子 `java`、`javac`、`jstack`、`jmap`），并且很多测试会调用 `pb.environment().clear()` 清空或构造干净的环境变量表**！
* 一旦环境变量被清空，子进程就会瞬间丢失 `QEMU_CPU` 和 `QEMU_LD_PREFIX`，导致子 JVM 退回到错误的 CPU 配置或找不到动态库而崩溃。

---

#### 【死穴 3】Ubuntu 版 QEMU 内置默认前缀 `/usr/riscv64-linux-gnu` 引发的 `/bin/sh` 劫持陷阱
* Ubuntu 官方编译的 `qemu-riscv64-static` 在二进制内部硬编码了默认 `-L` 路径前缀：
  ```text
  QEMU_LD_PREFIX = /usr/riscv64-linux-gnu
  ```
* 在 QEMU 用户态源码（`util/path.c` 的 `path()` 函数）中有一条拦截规则：**每当被仿真的 RISC-V 程序（如 `java`）通过系统调用访问任何绝对路径 `/foo/bar` 时，QEMU 会先检查 `<L前缀>/foo/bar` 是否存在；只要存在，就强制重定向过去！**
* 容器中安装了交叉编译工具链 `binutils-riscv64-linux-gnu`，它恰好在容器里创建了 **`/usr/riscv64-linux-gnu/bin`** 目录（里面只有 `ar`、`as`、`ld`、`strip`，**没有 `sh`**）。
* 结果：如果不显式覆盖 `-L`，当 RISC-V `java` 调用 `Runtime.getRuntime().exec("/bin/sh -c ...")` 时，QEMU 看到 `/usr/riscv64-linux-gnu/bin` 目录存在，就会把 `/bin` 重定向进该目录，直接导致 `/bin/sh` 找不到（报错 `Cannot run program "/bin/sh": error=2, No such file or directory`）！
* **解法**：我们创建一个极简目录 `/workspace/build/riscv64-sysroot`，里面**只放一个软链接 `lib -> /usr/riscv64-linux-gnu/lib`，绝对不放 `bin` 目录**，并通过 `-L /workspace/build/riscv64-sysroot` 传给 QEMU：
  1. 当 RISC-V `java` 加载 `/lib/ld-linux-riscv64-lp64d.so.1` 和 `libc.so.6` 时，命中 `riscv64-sysroot/lib`；
  2. 当 RISC-V `java` 调用 `/bin/sh` 时，因为 `riscv64-sysroot/bin` 不存在，QEMU 自动放行访问容器原生的 `/bin/sh`！

---

#### 【死穴 4】为什么不能用两行 Shell 脚本（`#!/bin/sh`）包一层 `bin/java`？
* 既然只需要给 `qemu-riscv64-static` 传 `-L` 和 `-cpu` 参数，为什么不把 `bin/java` 写成一个简单的 Shell 脚本，而非要写 33 行 C 代码编译成二进制？
* **原因在于 Linux 内核对 `#!` 脚本的限制与 OpenJDK 启动器的自定位机制（[`jdk/src/solaris/bin/java_md_solinux.c`](file:///Users/wujiahua/code/riscv-port-jdk8u/jdk/src/solaris/bin/java_md_solinux.c)）**：
  1. Linux 内核的 `#!`（Shebang）机制不支持嵌套脚本作为解释器，且许多底层系统调用/工具会校验 `bin/java` 必须是真实的 ELF 二进制头（`\x7fELF`）；
  2. OpenJDK 启动器启动时会读取 `/proc/self/exe` 和 `argv[0]` 来反推 JDK 根目录（寻找 `../jre/lib/riscv64/server/libjvm.so`）。如果用 Shell 脚本包装，`/proc/self/exe` 会变成 `/bin/dash`，或者 `argv[0]` 变成 `java.bin`，导致 JDK 报 `Error: could not find libjava.so` 或导致 `jps` / `jtreg` 进程名校验失败。

---

#### 【最终方案】33 行 C 极简原生转发器 [`docker/bin/qemu-riscv64-wrapper.c`](file:///Users/wujiahua/code/riscv-port-jdk8u/docker/bin/qemu-riscv64-wrapper.c) 逐行解析

为了同时绕开以上 4 个死穴，我们将原本的 RISC-V 二进制重命名为 `<工具名>.bin`（如 `java.bin`、`javac.bin`、`jstack.bin`），并在原位置放上编译好的宿主机原生 `aarch64` 二进制 `qemu-riscv64-wrapper`：

```
调用方 (jtreg / bash / Java ProcessBuilder)
  │
  │ 执行: /workspace/.../bin/java -version
  ▼
[ bin/java ]  (实为 33 行 C 编译的宿主机原生 aarch64 ELF: qemu-riscv64-wrapper)
  │
  │ 1. readlink("/proc/self/exe") 拿到自身路径: "/workspace/.../bin/java"
  │ 2. 末尾拼接 ".bin" 得到真实 RISC-V 二进制路径: "/workspace/.../bin/java.bin"
  │ 3. execve() 原地替换为容器内新版 QEMU 8.2.2，并固定传入 -L、-cpu 与 -0:
  ▼
[ /workspace/docker/bin/qemu-riscv64-static (QEMU 8.2.2) ]
  │ 参数:
  │   -L /workspace/build/riscv64-sysroot
  │   -cpu rv64,zba=true,zbb=true,zbs=true,zicond=true,v=true,vlen=256,vext_spec=v1.0
  │   -0 /workspace/.../bin/java          <-- 保持客户机看到的 argv[0] 原封不动
  │   /workspace/.../bin/java.bin         <-- 真正被仿真的 RISC-V 64 ELF
  │   -version                            <-- 原始业务参数透传
```

[`docker/bin/qemu-riscv64-wrapper.c`](file:///Users/wujiahua/code/riscv-port-jdk8u/docker/bin/qemu-riscv64-wrapper.c) 完整源码（共 33 行）及逐行注释如下：

```c
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>

int main(int argc, char **argv, char **envp) {
    char exe[PATH_MAX];
    // 1. 获取当前被调用的包装器自身绝对路径（例如 ".../j2sdk-image/bin/java"）
    ssize_t len = readlink("/proc/self/exe", exe, sizeof(exe) - 5);
    if (len <= 0) return 127;
    exe[len] = '\0';
    // 2. 在路径末尾拼上 ".bin"，指向同目录下真正的 RISC-V ELF 二进制（".../bin/java.bin"）
    memcpy(exe + len, ".bin", 5);

    // 3. 构造传给 qemu-riscv64-static 8.2.2 的参数数组
    char **new_argv = malloc((argc + 8) * sizeof(char *));
    if (!new_argv) return 127;
    int k = 0;
    const char *cpu_env = getenv("QEMU_CPU");
    new_argv[k++] = "/workspace/docker/bin/qemu-riscv64-static"; // 显式调用容器内 QEMU 8.2.2（绕开死穴 1）
    new_argv[k++] = "-L";
    new_argv[k++] = "/workspace/build/riscv64-sysroot";          // 干净 sysroot，仅含 lib 软链接（绕开死穴 3）
    new_argv[k++] = "-cpu";
    // 默认开启 Zba/Zbb/Zbs/Zicond/RVV 1.0，即便子进程清空环境变量也不会丢失（绕开死穴 2）
    new_argv[k++] = (cpu_env && cpu_env[0]) ? (char *)cpu_env : "rv64,zba=true,zbb=true,zbs=true,zicond=true,v=true,vlen=256,vext_spec=v1.0";
    if (argc > 0 && argv[0]) {
        new_argv[k++] = "-0";
        new_argv[k++] = argv[0];                                 // 保持 argv[0] 为 ".../bin/java"（绕开死穴 4）
    }
    new_argv[k++] = exe;                                         // 真正的 RISC-V 目标程序 ".../bin/java.bin"
    for (int i = 1; i < argc; i++) {
        new_argv[k++] = argv[i];                                 // 原封不动透传所有命令行参数
    }
    new_argv[k] = NULL;
    // 4. 原地替换进程映像，PID 不变，无额外父子进程开销
    execve(new_argv[0], new_argv, envp);
    return 127;
}
```

### 7.3 `docker/run-jtreg.sh` 跨架构测试流水线规范

[`docker/run-jtreg.sh`](file:///Users/wujiahua/code/riscv-port-jdk8u/docker/run-jtreg.sh) 封装了工业级跨架构 `jtreg` 执行闭环：
1. **双 JDK 协同（Dual-JDK Architecture）**：
   * `-compilejdk:/usr/lib/jvm/java-8-openjdk-arm64`：使用容器原生 `arm64` OpenJDK 8 编译测试类，提速 10 倍以上；
   * `-testjdk:/workspace/build/<conf>/images/j2sdk-image`：使用被测 RISC-V 64 镜像（通过 `qemu-riscv64-wrapper` 驱动 QEMU 8.2.2）执行测试。
2. **`-vmoption` 与 `-javaoption` 严格区分**：
   * `-vmoption:<opt>` 会同时传给原生 `arm64` 的 `COMPILE_JDK` 与被测的 `riscv64` `TEST_JDK`（仅用于 `-Xmx512m` 等通用参数）；
   * **凡是 RISC-V 架构专属参数（如 `-XX:+UseZicond`、`-XX:+UseRVV`、`-XX:+UseZba`），必须使用 `-javaoption:<opt>`**，避免原生 `arm64` `javac` AgentVM 因不识别 RISC-V 参数而启动失败。
3. **干净的 Guest Sysroot 隔离**：
   * `/workspace/build/riscv64-sysroot` 仅包含指向 `/usr/riscv64-linux-gnu/lib` 的符号链接，绝不包含 `/bin` 或 `/usr/bin`，防止 QEMU `-L` 劫持子进程对 `/bin/sh` 等原生工具的调用。



