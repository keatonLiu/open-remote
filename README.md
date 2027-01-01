# OpenRemote

基于 **C++23 + Qt 6** 构建的跨平台超低延迟 P2P 远程桌面工具，支持 **Windows** 与 **macOS (Apple Silicon / Intel Universal)** 客户端及轻量级跨平台信令/STUN/中继服务端。

## 核心特性

- **P2P 优先打洞 + 中继无缝兜底**：
  - 双端口 STUN 自动探测 NAT 类型（锥型 / 线性对称 / 随机对称）；
  - 局域网直连优先 + 公网反射打洞 + 对称 NAT 端口步长预测扇出探测；
  - 自动检测公网 IPv6，与 IPv4 同时打洞，双方都有时即使 IPv4 在运营商 NAT 之后也能直连（服务端不需要 IPv6）；
  - 打洞未通时自动经 UDP Relay 转发，P2P 打通后零感知热切回直连。
- **低延迟视频串流**：
  - **Windows**：原生 D3D11 + DXGI Desktop Duplication 采屏（含 GDI 自动兜底）+ Media Foundation 低延迟 H.264 编解码（0 B 帧、动态码率、即时 IDR）；
  - **macOS**：原生 `ScreenCaptureKit` 流式采屏 + `VideoToolbox` 硬件 H.264 编解码，Annex-B 字节流与 Windows 100% 互通；
  - **弱网抗丢包**：块级 XOR 前向纠错（FEC）+ NACK 缺失分片插队重传 + 0ms 零缓冲即时渲染。
- **常用远控功能**：
  - **隐私屏（防偷窥）**：Windows 基于 `WDA_EXCLUDEFROMCAPTURE`、macOS 基于 `SCContentFilter` 排除采集，物理屏幕全黑防偷窥同时远程控制画面清晰可见，断开自动恢复；
  - **多屏幕切换**：自动同步被控端全部物理显示器列表，支持实时热切换与按屏精准鼠标坐标映射；
  - **自动双向剪贴板**：内置防回环去重的文本剪贴板双向自动同步；
  - **收藏设备与连接历史**：支持常用设备星标收藏、自定义备注名、历史连接记录一键直连；
  - **0ms 零延迟本地鼠标指针**：被控端视频流剥离鼠标渲染，独立通道实时同步光标形状至主控端 OS 硬件光标层；支持 Mac↔Win `Command`/`Ctrl` 智能键位映射；
  - **顶部悬浮延时条与控制中心**：全画幅沉浸式远控画布，顶部悬浮条提供多屏标签切换、四格信号与会话计时，点击展开网络延时/帧延时/丢包率/通道 IP/硬解编解码详情浮窗及悬浮控制中心。

## 目录结构

- `common/`：紧凑二进制 UDP 协议（`protocol.h`）、块级 XOR FEC（`fec_xor.h`）、跨平台 P2P/STUN/Relay 传输层（`udp_transport.*`）
- `engine/`：Windows（DXGI / Media Foundation / SendInput / Privacy Screen）与 macOS（ScreenCaptureKit / VideoToolbox / CGEvent / Privacy Screen）原生引擎及 `RemoteHost` / `RemoteViewer` 会话引擎
- `client/`：Qt 6 现代浅色客户端 UI（左侧设备导航与右侧详情主屏、收藏与历史、网络设置、顶部悬浮延时监控浮窗、悬浮控制中心与视频画布）
- `server/`：跨平台 C++ 单二进制信令/STUN/Relay 服务端（`src/main.cpp`）与零依赖 Python 3 便携版（`signal_relay_server.py`）
- `.github/workflows/build-all.yml`：GitHub Actions 自动化构建工作流（Windows x86_64、macOS arm64）

## 安装

在 [Releases](https://github.com/keatonLiu/open-remote/releases/latest) 下载：
- **Windows**：`OpenRemote-Windows-x86_64.msi`，双击安装。只为当前用户安装，不需要管理员权限；默认位置是 `%LOCALAPPDATA%\Programs\OpenRemote`，安装时可以更改。静默安装：`msiexec /i OpenRemote-Windows-x86_64.msi /qn`
- **macOS (Apple Silicon)**：`OpenRemote-macOS-arm64.dmg`

## 部署自建服务端（Linux / Windows）

开放防火墙端口：
- **TCP `21116`**：信令注册与会话撮合
- **UDP `21115` / `21118`**：双端口 STUN NAT 探测
- **UDP `21117`**：UDP 中继转发

启动方式（二选一）：
- **C++ 高性能版（Linux）**：
  ```bash
  g++ -O3 -std=c++23 -pthread -Icommon server/src/main.cpp -o openremote_server
  ./openremote_server --signal-port 21116 --stun1 21115 --stun2 21118 --relay-port 21117
  ```
- **Python 3 便携版**：
  ```bash
  python3 server/signal_relay_server.py --signal-port 21116 --stun1 21115 --stun2 21118 --relay-port 21117
  ```

## 本地构建

### Windows (MSVC + Qt 6 + Ninja)
```powershell
.\build.ps1
```
编译与独立运行时产物输出至 `dist/`；加上 `-Msi` 还会在 `dist_win/` 生成安装包。支持多实例参数测试：
```powershell
.\dist\OpenRemote.exe --profile host
.\dist\OpenRemote.exe --profile viewer
```

### macOS (Xcode Command Line Tools + Qt 6)
```bash
chmod +x build_macos.sh
./build_macos.sh
```
默认构建原生 `.app` 与 `.dmg` 至 `dist_macos/`；指定 `OSX_ARCHS="arm64;x86_64"` 可构建 Apple Silicon + Intel 通用版 `.dmg`。
首次安装未公证构建时可执行：
```bash
xattr -cr /Applications/OpenRemote.app
```
若需作为被控端，请在 **系统设置 → 隐私与安全性** 中授予 **屏幕录制** 与 **辅助功能** 权限。

## 许可协议 (License)

本项目采用 [PolyForm Noncommercial License 1.0.0](LICENSE) 开源协议：

- **允许**：个人学习、技术研究、兴趣项目及非商业机构在非商业目的下使用、修改或 Fork 本项目；
- **严禁商业用途**：未经版权方（`keatonLiu`）书面商业授权，**禁止将本项目或其任何 Fork、修改版、衍生作品用于任何商业用途**（包括但不限于商业产品集成、收费/订阅制 SaaS 或远控服务、企业商业化部署及任何形式的商业二次分发）。

> Required Notice: Copyright (c) 2026 keatonLiu (https://github.com/keatonLiu/open-remote)
