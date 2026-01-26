# BlackBox 应用启动流程 (App Launch)

本文档描述 BlackBox 中启动一个已安装虚拟应用 APK 的完整流程。

## 概述

当客户端调用 `BlackBoxCore.launchApk(packageName, userId)` 时，BlackBox 会执行以下步骤：

1. 通过 `BPackageManager` 获取该应用的启动 Intent。
2. 通过 `BActivityManager` 启动该 Intent。
3. 在服务端 `BActivityManagerService` 中处理启动逻辑，创建虚拟 Activity 记录。
4. 生成一个“影子” Intent 并启动宿主中的 StubActivity。
5. 宿主 Activity 通过 `AppInstrumentation` 回调到虚拟应用的 Activity 生命周期。

## 流程图

```mermaid
graph TD
    A[客户端调用 launchApk] --> B[BlackBoxCore.launchApk]
    B --> C[BPackageManager.getLaunchIntentForPackage]
    C --> D[BPackageManagerService.queryIntentActivities]
    D --> E{是否找到启动 Activity?}
    E -->|是| F[返回启动 Intent]
    E -->|否| G[返回 null, 启动失败]
    F --> H[BActivityManager.startActivity]
    H --> I[BActivityManagerService.startActivity]
    I --> J[ActivityStack.startActivityLocked]
    J --> K{新任务 or 现有任务?}
    K -->|新任务| L[创建新 ActivityRecord]
    K -->|现有任务| M[复用现有任务]
    L --> N[生成影子 Intent]
    M --> N
    N --> O["调用 BlackBoxCore.getInstance().getContext().startActivity(shadow)"]
    O --> P[宿主启动 StubActivity]
    P --> Q[AppInstrumentation 接管]
    Q --> R[调用虚拟 Activity 的 onCreate/onResume]
    R --> S[虚拟应用界面显示]
```

## 详细步骤

### 1. 获取启动 Intent

```java
// BlackBoxCore.java
public boolean launchApk(String packageName, int userId) {
    Intent launchIntentForPackage = getBPackageManager().getLaunchIntentForPackage(packageName, userId);
    if (launchIntentForPackage == null) {
        return false;
    }
    startActivity(launchIntentForPackage, userId);
    return true;
}
```

`BPackageManager.getLaunchIntentForPackage` 内部会先尝试查找 `CATEGORY_INFO` 的 Activity，若没有则查找 `CATEGORY_LAUNCHER`。查询通过 Binder 调用服务端的 `BPackageManagerService.queryIntentActivities` 完成。

### 2. 启动 Activity

获取到 Intent 后，调用 `BlackBoxCore.startActivity` → `BActivityManager.startActivity` → `IBActivityManagerService.startActivity`。

服务端实现 (`BActivityManagerService.startActivity`)：

```java
public void startActivity(Intent intent, int userId) {
    UserSpace userSpace = getOrCreateSpaceLocked(userId);
    synchronized (userSpace.mStack) {
        userSpace.mStack.startActivityLocked(userId, intent, null, null, null, -1, -1, null);
    }
}
```

### 3. ActivityStack 处理

`ActivityStack.startActivityLocked` 负责解析 Intent，得到目标 ActivityInfo，然后根据启动模式决定是新任务还是现有任务。

- 如果是新任务，调用 `startActivityInNewTaskLocked`。
- 否则调用 `startActivityInSourceTask`。

两者最终都会调用 `startActivityProcess` 生成一个“影子” Intent，该 Intent 指向宿主中的一个 StubActivity，并将原始 Intent 作为 extra 携带。

### 4. 启动宿主 Activity

生成影子 Intent 后，通过 `BlackBoxCore.getInstance().getContext().startActivity(shadow)` 在宿主进程中启动一个真实的 Android Activity（StubActivity）。这个 StubActivity 是 BlackBox 预先注册在宿主 Manifest 中的透明 Activity。

### 5. 接管虚拟 Activity 生命周期

宿主 StubActivity 启动后，BlackBox 的 `AppInstrumentation`（已通过 Hook 设置）会拦截其生命周期回调，并转发给虚拟应用的 Activity。

具体地，`AppInstrumentation.callActivityOnCreate` 会进行 Context 修复、Activity 修复，并调用虚拟 Activity 的 `onCreate` 方法。虚拟应用的界面最终通过 Hook 的 WindowManager 显示在宿主中。

## 关键组件

- **BlackBoxCore**: 入口单例，提供 `launchApk` 等 API。
- **BPackageManager**: 客户端包管理器，负责获取启动 Intent。
- **BPackageManagerService**: 服务端包管理器，维护虚拟应用的信息。
- **BActivityManager**: 客户端 Activity 管理器，转发启动请求。
- **BActivityManagerService**: 服务端 Activity 管理器，管理虚拟 Activity 栈。
- **ActivityStack**: 虚拟 Activity 栈，处理启动逻辑。
- **StubActivity**: 宿主中注册的透明 Activity，作为虚拟 Activity 的载体。
- **AppInstrumentation**: Hook 了的 Instrumentation，负责将宿主 Activity 生命周期转发给虚拟 Activity。

## 注意事项

- 启动流程涉及多次 Binder 跨进程调用（客户端 → 服务端 → 宿主）。
- 虚拟应用的 Activity 并没有真正的 Android 组件记录，而是通过 Hook 和代理实现。
- 每个虚拟用户（userId）有独立的 UserSpace 和 ActivityStack。

## 参考代码

- `BlackBoxCore.launchApk`
- `BPackageManager.getLaunchIntentForPackage`
- `BActivityManagerService.startActivity`
- `ActivityStack.startActivityLocked`
- `AppInstrumentation.callActivityOnCreate`
