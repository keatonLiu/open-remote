# UURemote (Qt 6 + C++17 低延迟 P2P 远程桌面)

仿照网易 UU 远程核心架构打造的跨平台服务端 + Windows Qt 6 桌面远控工具。

## 目录结构
- `common/`：二进制 UDP 传输协议（`protocol.h`）、块级 XOR 前向纠错（`fec_xor.h`）、双端口 STUN NAT 检测 + 对称 NAT 预测增强打洞 + 自动 Relay 热切传输层（`udp_transport.*`）
- `engine/`：DXGI Desktop Duplication 采屏（含 GDI 兜底）、Windows Media Foundation 低延迟 H.264 编解码器（零 B 帧、动态码率、即时 IDR）、Windows 键鼠注入、`RemoteHost` / `RemoteViewer`（分片 + FEC + NACK 重传 + 0ms 零缓冲即时渲染）
- `client/`：仿 UU 远程深色卡片风 Qt 6 客户端（支持主被控一体、多实例 `--profile`、独立视频控制窗口、实时显示 P2P/Relay 链路与 RTT/FPS/Mbps/FEC 统计）
- `server/`：跨平台 C++ 高性能信令/STUN/Relay 单二进制服务端（`src/main.cpp`）+ 零依赖 Python3 便携版（`signal_relay_server.py`）+ 阿里云 Linux 一键部署脚本（`deploy_linux.sh`）
- `dist/`：编译打包后的独立可运行目录（`UURemote.exe`、`uuremote_server.exe`、`uuremote_selftest.exe` 及所需 Qt6 DLL）

## 一、部署到北京阿里云 200Mbps 服务器（Linux）
1. 在阿里云安全组放行以下端口：
   - **TCP 21116**（信令）
   - **UDP 21115**（STUN #1）
   - **UDP 21118**（STUN #2，用于检测对称 NAT）
   - **UDP 21117**（高速 UDP Relay 中继）
2. 上传 `common/` 和 `server/` 到服务器后二选一启动：
   - **C++ 高性能版（推荐，轻松跑满 200Mbps）**：
     ```bash
     cd server && bash deploy_linux.sh
     ./build/uuremote_server
     ```
   - **Python3 零依赖便携版**：
     ```bash
     python3 server/signal_relay_server.py
     ```

## 二、本机快速体验与双开自测
1. 启动本地服务端：`dist\uuremote_server.exe`
2. 启动被控端实例：`dist\UURemote.exe --profile host`
3. 启动主控端实例：`dist\UURemote.exe --profile viewer`
4. 在主控端输入被控端的 9 位设备 ID 和临时密码，点击「立即远程连接」，即可看到实时 P2P 直连画面与统计指标。

## 三、重新编译
运行根目录下的 `build.ps1` 即可自动调用 VS2019 MSVC + Ninja + Qt 6.5.3 重新编译并打包到 `dist\`。
