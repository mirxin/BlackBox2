# syscall 模块逻辑

只做一件事：**把应用 SO 里的 `svc #0` 站点找出来装上观察点**，让其它模块能在
raw syscall 层看到（甚至改写）进程行为。

- 机制层 `syscall_scan`：maps 解析、可执行区间、svc 扫描、Dobby 补丁串行化。
- 策略层 `syscall_hook`：要不要处理某个 syscall 号、加载监听、全量插桩。
- 语义层 `hooks/`：每个 syscall 具体干什么（mprotect 扫描、open 打印……）。
- `BinarySyscallFinder`：AArch64 机器码里识别 `svc #0`（回溯 x8 的 movz/movk/movn）。

## 一、启动：安装

```mermaid
flowchart TD
    A[preload_init] --> B[读 BOX_VM_ALL_EXEC_MEM_SYSCALL_HOOK]
    B --> C[install_raw_syscall_hook]
    C --> D[hooks::install_hooks<br/>登记 mprotect、按需装 libc hook、注册 open 观察者]
    D --> E[挂起加载事件 SuspendGuard]
    E --> F[在 dlopen / android_dlopen_ext 入口装观察点]
    F --> G{当前是 Java 进程?}
    G -- 是 --> H[只记录已加载的应用 SO，不扫描]
    G -- 否 --> I[扫描 main executable 的 svc 站点]
```

## 二、运行：一次 dlopen

```mermaid
flowchart TD
    A[dlopen 入口回调] --> B[取出 caller 返回地址]
    B --> C{是应用 SO 的绝对路径?}
    C -- 否 --> Z[忽略]
    C -- 是 --> D{caller 所在页是文件映射?}
    D -- 否/匿名页 --> E[放进后台队列<br/>每 2ms 问 linker 是否加载完成]
    D -- 是 --> F[在返回点装观察点]
    F --> G[dlopen 返回]
    G --> H[后台线程等 linker 可见]
    E --> H
    H --> I[按 maps 解析真实路径]
    I --> J[取 PT_LOAD|PF_X ∩ maps r+x 的可执行区间]
    J --> K[BinarySyscallFinder 扫 svc #0]
    K --> L[每个站点装 DobbyInstrument]
```

## 三、运行：一次 svc 命中

```mermaid
flowchart TD
    A[应用执行到 svc #0] --> B[回调 on_syscall_instruction]
    B --> C{该 syscall 号被登记?}
    C -- 否 --> Z[立即返回，执行原指令]
    C -- 是 --> D[mprotect? 交给 hooks/mprotect]
    C -- 是 --> E[分发给已注册的观察者<br/>如 hooks/open、crc]
```

## 四、mprotect 转可执行（可选监听）

```mermaid
flowchart TD
    A[mprotect 或 svc #226] --> B{监听开关打开?}
    B -- 否 --> Z[直接放行]
    B -- 是 --> C{PROT_EXEC 且区间已映射<br/>非全可执行、全可读?}
    C -- 否 --> Z
    C -- 是 --> D[扫描目标区间里的 svc #0]
    D --> E[只记录日志，不插桩<br/>页属性还在变，等加载完成再打补丁]
```
