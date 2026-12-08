# Nebulens 客户端打包

本文说明 Nebulens macOS 和 Windows 客户端的可重复构建、验证与发布流程。为兼容 v0.11.0 更新协议，发行文件名暂时保留 `StarProcessor` 前缀；安装后的显示名称、DMG 卷名和 Release 标题使用 `Nebulens`。

## 发行物

| 平台 | 文件 | 架构 | 形式 |
|---|---|---|---|
| macOS | `StarProcessor-v<version>-macOS-<arch>.dmg` | 当前构建机架构 | 自包含 `.app` + Applications 快捷方式 |
| Windows | `StarProcessor-Windows-x64-v<version>.zip` | x64 | 便携目录，包含 EXE、Qt 插件和第三方 DLL |

两个平台都生成对应的 `.sha256` 文件。版本号来自 [`CMakeLists.txt`](../CMakeLists.txt)，
不在打包脚本中重复维护。构建版本是开发版本时，产物仅供本地验证，不代表已经发行。

默认在本机编译、测试、打包。仓库的两个 Actions 打包任务只配置了 `workflow_dispatch`：
推送代码、创建 PR 或推送标签不会触发。仅在用户明确授权时才手动运行。

## macOS

依赖：CMake、Qt 6、LibRaw、libtiff 和供回归测试使用的 Python 3。使用 Homebrew 安装后可生成本机测试包：

```bash
./scripts/package-macos.sh
```

脚本依次执行：

1. 以 Release、macOS 14 deployment target 配置并编译。
2. 启用 `BUILD_TESTING` 和 `BUILD_SAMPLE_TOOLS`，运行该配置的全部 CTest。
3. 用 `macdeployqt` 复制 Qt、LibRaw 和 libtiff，保留 Cocoa 平台、macOS 样式与 JPEG 插件；另复制 `qtbase_zh_CN.qm`，并写入 `qt.conf` 让应用从包内查找插件与翻译。
4. 递归扫描所有 Mach-O 的 `@rpath` 依赖，从 vcpkg/Homebrew 运行库目录补齐非 Qt 传递依赖；随后逐项解析 `@rpath`、`@loader_path` 和 `@executable_path`，禁止缺失文件及残留 Homebrew 或用户目录依赖。
5. 扫描 bundle 内全部 Mach-O，读取依赖真实的最低系统版本并回写 `Info.plist`。
6. 在路径改写全部结束后进行 ad-hoc 深度签名并验证 bundle seal。
7. 在不继承开发环境的情况下执行 `--runtime-check` 和 `--platform-runtime-check`；另进行 GUI 启动截图检查。
8. 把 `LICENSE.txt`、`THIRD_PARTY_NOTICES.md` 和 `BUILD-INFO.txt` 纳入 DMG，生成 SHA-256 文件。

没有图形会话时，设置 `SKIP_LAUNCH_TEST=1` 只跳过截图，不跳过两个运行时自检；
`SKIP_DMG_CREATE=1` 则只生成已部署并签名的 staging 目录。脚本只做 ad-hoc 签名，不做
Developer ID 签名或公证。

> 源码目标是 macOS 14，但实际兼容范围由随包依赖决定。脚本会取所有 Mach-O 最低版本中的最大值，并写入 `LSMinimumSystemVersion` 和 `BUILD-INFO.txt`。依赖高于目标时默认中止；只有本地兼容性验证可用 `ALLOW_HIGHER_DEPLOYMENT_TARGET=1`，不得用于公开发布。构建公开 arm64 包可参考 [macOS 打包配置](../.github/workflows/macos-package.yml) 的 Qt 6.8.3、项目内 `arm64-osx-dynamic` vcpkg triplet 与从源码构建的 LibRaw/libtiff，无需启动在线任务。

## Windows

在 Windows 的 VS 2022 x64 开发者 PowerShell 下，将 `VCPKG_ROOT` 指向 vcpkg，
`CMAKE_PREFIX_PATH` 指向 Qt 的 `msvc2022_64` 安装目录，并确认 Python 3 在 `PATH` 中。
仓库打包配置使用 Qt 6.8.3。可在本机编译并验证：

```powershell
& "$env:VCPKG_ROOT/vcpkg.exe" install libraw:x64-windows tiff:x64-windows
cmake -S . -B build/windows -G "Visual Studio 17 2022" -A x64 `
  "-DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" `
  "-DCMAKE_PREFIX_PATH=$env:CMAKE_PREFIX_PATH" `
  -DVCPKG_TARGET_TRIPLET=x64-windows -DBUILD_TESTING=ON -DBUILD_SAMPLE_TOOLS=ON
cmake --build build/windows --config Release --parallel
$env:PATH = "$env:CMAKE_PREFIX_PATH/bin;$env:VCPKG_ROOT/installed/x64-windows/bin;$env:PATH"
ctest --test-dir build/windows -C Release --output-on-failure
```

本机制作便携包时，按 [Windows 打包配置](../.github/workflows/windows-package.yml)
的部署、运行时自检和压缩步骤操作，将 runner 变量替换为本机路径：

1. 用 `cmake --install build/windows --config Release --prefix <安装暂存目录>` 安装，复制 `bin/StarProcessor.exe` 到全新的包目录 `dist/StarProcessor-Windows-x64-v<version>`。
2. 对该 EXE 用 `windeployqt --release --no-translations --compiler-runtime --include-plugins qjpeg` 部署 Qt；确认 `platforms/qwindows.dll` 存在。按配置写入 `qt.conf`，并把 Qt 的 `qtbase_zh_CN.qm` 复制到包内 `translations/`。
3. 复制 vcpkg 的 `installed/x64-windows/bin` 下 DLL（自定义安装根时以实际路径为准），加入 `LICENSE.txt`、`THIRD_PARTY_NOTICES.md` 和记录版本、平台、Qt 版本与源码提交的 `BUILD-INFO.txt`。
4. 在独立 PowerShell 中去掉 Qt/vcpkg 开发路径及 Qt/QML 环境覆盖，按配置从包目录用 `Start-Process -Wait -PassThru` 依次执行 `--runtime-check` 和 `--platform-runtime-check`。检查两个退出码；后者实际加载 `qwindows.dll`。
5. 用 `Compress-Archive` 把通过检查的目录打成 ZIP，再用 `Get-FileHash -Algorithm SHA256` 生成对应校验文件，格式为“哈希、两个空格、ZIP 文件名”。

Windows 包应在 Windows 上用 MSVC 验证；macOS 的构建不能代替 Windows 验收。

## 发布前核对

- 先运行完整 CTest 再组成最终包，重点检查 [工作台定向测试](../README.md#工作台定向测试) 和双语对话框。Windows 另有 `timelapse_windows_volume`。
- 分别启动两个平台的实际包，确认直达工作台、不经过欢迎页；从顶部下拉菜单切换六种场景，核对阶段变化且已导入素材仍在。检查简体中文与 English 重启后的工作台和文件对话框。用 RAW 跑单图与延时，核对「输出」页报告、落盘路径和文件数，并验证重复处理不会覆盖旧文件、取消不会留下半张成片。离屏和运行时自检不能代替这一步。
- 对照成品文件名、`BUILD-INFO.txt`、实际运行版本与 SHA-256。开发目录不干净时，`BUILD-INFO.txt` 中的提交只标记 HEAD，不能证明产物来自干净源码。

## 发布标签

仅在明确授权正式发行且从干净的发布提交完成两端验收后，才创建并推送与 CMake
版本一致的 `v<version>` 标签，把已验证的 ZIP、DMG 和校验文件上传到对应 Release。
标签本身不触发构建；手动对发行标签运行在线打包任务则会校验标签并尝试上传资产。

两端安装包都准备好后，再按 [`update-distribution.md`](update-distribution.md) 发布更新清单。更新服务器只保留清单指向的当前版本，不作为历史 Release 归档；历史版本仍由 GitHub Releases 承担。
