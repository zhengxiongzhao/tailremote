<div align="center">

<br />

<img src="docs/assets/logo.png" width="88" height="88" alt="TailRemote" />

# TailRemote Public 公网版安装与使用手册

**支持 macOS · Linux (Wayland / Hyprland / Omarchy) · Windows 多平台自建公网中继与远程桌面**

<br />

<table>
  <tr>
    <td align="center">
      <img src="docs/assets/public-macos.png" width="400" alt="TailRemote macOS 公网模式" /><br />
      <sub><b>macOS</b></sub>
    </td>
    <td align="center">
      <img src="docs/assets/public-linux.png" width="400" alt="TailRemote Linux 公网模式" /><br />
      <sub><b>Linux (Wayland / Omarchy)</b></sub>
    </td>
  </tr>
</table>

</div>

<br />

TailRemote 公网模式允许在无 Tailscale 组网的环境下，通过自建中继服务端（`tailremote-server`）分配 9 位数字设备 ID 与访问密码，在任意浏览器或客户端之间建立远程桌面会话。

---

## 一、核心功能概览

| 区域 | 功能说明 |
| --- | --- |
| **本机信息 (This Device)** | 显示本机 9 位数字设备 ID 与访问密码。密码框获得焦点时按钮切换为 **保存**，保存并失焦后切换为 **复制**，一键复制服务器地址、设备 ID 与密码。 |
| **连接远程设备 (Connect to Remote Device)** | 输入远程设备 ID 与访问密码直接发起连接。支持点击 **粘贴** 按钮自动解析剪贴板中的本机信息并填充，再点击 **连接** 打开远程会话。 |
| **我的设备 (My Devices)** | 展示当前服务器在线设备及最近连接过的历史设备，支持一键直连（自动复用已保存密码）、刷新列表与删除记录。 |
| **公网服务器 (Public Server)** | 配置服务器地址、服务端密钥、跳过 TLS 证书校验（适用于自签名证书或纯 IP）以及服务开关。 |

---

## 二、服务端部署 (`tailremote-server`)

服务端为单个 Go 编译的静态二进制文件，建议部署在具备公网 IP 的 Linux 服务器上，并通过 Caddy 或 Nginx 提供 HTTPS 反向代理。

### 1. 编译服务端

```bash
cd public
GOOS=linux GOARCH=amd64 go build -trimpath -ldflags="-s -w" -o tailremote-server ./cmd/tailremote-server
```

### 2. 启动参数与环境变量

| 参数 / 环境变量 | 说明 | 示例 |
| --- | --- | --- |
| `-listen` | 监听地址（配合反向代理时监听回环地址） | `127.0.0.1:17443` |
| `-public-ip` | 写入 WebRTC SDP 的公网 IP（缺省时自动探测） | `<your-public-ip>` |
| `-udp-min` / `-udp-max` | WebRTC 中继 UDP 端口范围 | `31117` / `31120` |
| `-state` | 设备注册状态持久化文件路径 | `/var/lib/tailremote-server/state.json` |
| `TR_SERVER_KEY` | 服务端访问密钥（可选，建议生产环境配置） | `<your-server-key>` |

### 3. systemd 服务示例

创建 `/etc/systemd/system/tailremote-server.service`：

```ini
[Unit]
Description=TailRemote Public Rendezvous & Relay Server
After=network-online.target
Wants=network-online.target

[Service]
Type=simple
Environment="TR_SERVER_KEY=<your-server-key>"
ExecStart=/usr/local/bin/tailremote-server \
  -listen 127.0.0.1:17443 \
  -udp-min 31117 \
  -udp-max 31120 \
  -state /var/lib/tailremote-server/state.json
Restart=always
RestartSec=3

[Install]
WantedBy=multi-user.target
```

启用并启动服务：

```bash
sudo systemctl daemon-reload
sudo systemctl enable --now tailremote-server
```

### 4. 防火墙与反向代理

1. 防火墙放行 HTTPS `443/tcp` 以及中继 UDP 端口范围（例如 `31117-31120/udp`）。
2. 反向代理（Nginx / Caddy）需开启 WebSocket / HTTP Upgrade 支持，并透传 `X-Real-IP` 或 `X-Forwarded-For` 请求头。

---

## 三、客户端安装

### 1. macOS

从源码构建并安装到 `~/Applications/TailRemote.app`：

```bash
cd macos
./install.sh
```

首次运行后请在 **系统设置 → 隐私与安全性** 中授予 **屏幕录制** 与 **辅助功能** 权限。

### 2. Linux (Arch / Omarchy / Hyprland)

使用打包生成的 `.pkg.tar.zst` 安装包：

```bash
sudo pacman -U tailremote-<version>-x86_64.pkg.tar.zst
```

安装或升级完成后，重载并启动用户态服务：

```bash
systemctl --user daemon-reload
systemctl --user enable --now tailremote-host.service
systemctl --user restart tailremote-host.service
```

打开控制面板：

```bash
tailremote panel
```

### 3. Windows

在 Windows 环境使用 PowerShell 编译（需要 Visual Studio CMake、MSVC 与 Go）：

```powershell
cd windows
.\build.ps1
```

编译产物位于构建输出目录下的 `Release\` 文件夹，包含 `TailRemote.exe`、`tailremote.com` 与 `tailremote-agent.exe`。也可运行 `.\release.ps1` 生成安装程序。

---

## 四、使用步骤

### 1. 配置并共享本机

1. 打开 TailRemote 面板，切换到顶部 **公网 / Public** 标签页。
2. 在 **公网服务器** 卡片中填写服务器地址（例如 `https://relay.example.com`）与服务端密钥（如服务端未设置密钥可留空）。
3. 若服务端使用自签名证书或直接使用 IP 地址，请勾选 **跳过 TLS 证书校验**。
4. 点击 **保存并共享**，等待状态变为 **已上线 / Online**，上方 **本机信息** 会显示分配的 9 位设备 ID 与访问密码。

### 2. 修改本机访问密码

1. 点击 **本机信息** 卡片中的密码输入框，右侧按钮会自动变为 **保存**。
2. 修改为自定义密码后点击 **保存**（或按回车键），密码框自动失焦且按钮恢复为 **复制**。

### 3. 连接远程设备

- **方式 A（快捷粘贴）**
  1. 在被控端点击 **复制** 获取本机信息。
  2. 在主控端点击 **连接远程设备** 卡片右下角的 **粘贴** 按钮，自动填入设备 ID、密码与服务器地址（若当前为空）。
  3. 确认无误后点击 **连接**，在弹出的浏览器窗口中即可直接进入远程桌面。
- **方式 B（从设备列表直连）**
  1. 在 **我的设备** 卡片点击 **刷新**。
  2. 找到目标设备并点击 **连接**，已保存密码的设备将自动完成认证并打开远程画面。

---

## 五、常见问题排查

| 现象 | 排查方式 |
| --- | --- |
| Linux 升级后服务状态为 `inactive` | 执行 `systemctl --user daemon-reload && systemctl --user restart tailremote-host.service` |
| 提示 `tailremote-agent` 未启动 | 确认 `tailremote-agent` 与主程序位于同一目录（Linux 位于 `/usr/bin/tailremote-agent`） |
| 浏览器提示证书不受信任 | 在客户端勾选 **跳过 TLS 证书校验**，或为公网服务端配置有效 HTTPS 证书 |
| 远程画面黑屏或无法控制 | 检查 macOS 屏幕录制与辅助功能权限，或确认 Linux 运行在 Wayland / Hyprland 会话下 |
