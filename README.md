# SSJJInjector

C++/Win32 单 exe 管理工具。当前版本重点是把工程结构、管理界面、注入控制通道整理好，方便后续继续加功能。

## 当前状态说明

当前“启用透视”采用的是已定位到的 `VisiableComponent` 结果层补丁：

```text
IsVisiable = true
IsNear = true
IsWeaponParticleUnSee = false
```

覆盖位置：

```text
PlayerEntity::AddVisiable
PlayerEntity::ReplaceVisiable
SceneObjectEntity::AddVisiable
SceneObjectEntity::ReplaceVisiable
```

这个方法只是在“玩家/场景对象可见状态”结果层做强制可见。测试后如果没有透墙效果，说明真正控制点大概率不在这里，而是在下面几类位置：

1. `RayTrace / WorldTrace` 视线或遮挡检测链路；
2. 玩家模型材质、深度测试、RenderQueue；
3. 墙体/场景模型渲染和相机裁剪；
4. 单独的角色描边/轮廓/名称 UI 系统。

因此本仓库当前版本可以作为注入框架和管理界面基础，透墙核心方法还需要继续定位。

## 目录结构

```text
src/app/             Win32 管理界面、进程查找、注入、磁盘补丁
src/payload/         注入到游戏进程内的轻量 payload
src/common/          GUI 与 payload 的共享内存协议
dist/SSJJInjector.exe 编译好的单 exe
docs/dev-log.html    开发日志
```

## 功能

- 管理界面：
  - 启用透视
  - 打日志
- 进程查找：自动查找 `SSJJ_BattleClient_Unity.exe`
- 注入：主 exe 内嵌 payload DLL，运行时释放到临时目录并注入
- 控制：GUI 和 payload 通过共享内存通信
- 性能策略：payload 只在开关变化时写补丁，不做逐帧扫描

## 使用

1. 先进游戏/进战斗，让 `SSJJ_BattleClient_Unity.exe` 出现。
2. 运行：

```text
dist/SSJJInjector.exe
```

3. 点“注入”。如果不是管理员，工具会请求管理员重启。
4. 勾选“启用透视”。
5. 如果当前局没变化，退出战斗重新进一局再看。

## 构建

当前开发环境使用 MinGW g++：

```powershell
# 先编译 payload DLL
D:\pearl-tools\msys64\ucrt64\bin\g++.exe -std=c++17 -O2 -shared -static-libgcc -static-libstdc++ -Isrc -o build\SSJJPayload.dll src\payload\Payload.cpp

# 将 payload DLL 重新生成到 src/app/PayloadBytes.cpp 后，再编译主程序
D:\pearl-tools\msys64\ucrt64\bin\g++.exe -std=c++17 -O2 -municode -mwindows -static-libgcc -static-libstdc++ -Isrc -Isrc\app -o dist\SSJJInjector.exe src\app\Win32Main.cpp src\app\Injector.cpp src\app\DiskPatch.cpp src\app\PayloadBytes.cpp -lcomctl32 -ladvapi32 -lpsapi -lshell32
```

也保留了 `CMakeLists.txt`，后续可改成完整 CMake 自动生成 `PayloadBytes.cpp`。

## 后续 TODO

- 继续定位真正透墙链路；
- 增加 JIT native 函数入口补丁；
- 增加玩家材质 `ZTest Always` / `RenderQueue` / 描边方案；
- 增加配置保存；
- 增加补丁状态可视化。
## 2026-07-08 更新

当前确认：`VisiableComponent` 补丁没有产生透墙效果，说明透视点还没找对。

本次新增运行时诊断：

- 勾选“打日志”后，payload 会枚举 Mono 运行时所有已加载程序集；
- 导出候选方法到：

```text
D:\SSJJ-4399\fuzhu\SSJJTool_runtime_candidates.txt
```

- 导出 `Assembly-CSharp` 运行时所有方法到：

```text
D:\SSJJ-4399\fuzhu\SSJJTool_AssemblyCSharp_all_methods.txt
```

这一步用于解决 `Assembly-CSharp.dll` 磁盘加密/混淆导致静态分析不到核心逻辑的问题。后续根据日志继续定位 `RayTrace / WorldTrace / Renderer / Material / ZTest / Outline` 等真正透墙点。
