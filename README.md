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
| **我的设备 (My Devices)** | 服务器开启共享后，列出除本机外的所有登记设备，标明在线或离线。清除本机记录会删除保存的密码，服务器登记的设备仍会显示。 |
| **公网服务器 (Public Server)** | 配置服务器地址、服务端密钥、跳过 TLS 证书校验（适用于自签名证书或纯 IP）以及服务开关。 |

---

## 二、服务端部署 (`tailremote-server`)

在有公网 IP 的 Linux 服务器上，直接安装 [GitHub Release](https://github.com/zhengxiongzhao/tailremote/releases/latest) 提供的服务端程序。以下示例使用 systemd 管理服务，通过 Caddy 或 Nginx 提供 HTTPS。

### 1. 用 wget 下载最新版（Latest）

**按服务器架构二选一**。不确定时运行 `uname -m`。以下链接始终指向最新正式版，无需填写版本号。请在空目录中下载。

**Linux AMD64（`x86_64`，Intel / AMD）**

```bash
wget https://github.com/zhengxiongzhao/tailremote/releases/latest/download/tailremote-server-linux-amd64
```

**Linux ARM64（`aarch64` / `arm64`）**

```bash
wget https://github.com/zhengxiongzhao/tailremote/releases/latest/download/tailremote-server-linux-arm64
```

**校验文件**：下载 [SHA256SUMS](https://github.com/zhengxiongzhao/tailremote/releases/latest/download/SHA256SUMS)，运行下面的命令。只有所下载的文件显示 `OK` 才继续。

```bash
wget https://github.com/zhengxiongzhao/tailremote/releases/latest/download/SHA256SUMS
sha256sum --check --ignore-missing SHA256SUMS
```

**安装**：只运行对应架构的一条命令。两个版本的安装路径均为 `/usr/local/bin/tailremote-server`。

| 服务器架构 | 安装命令 |
| --- | --- |
| AMD64 | `sudo install -m 0755 tailremote-server-linux-amd64 /usr/local/bin/tailremote-server` |
| ARM64 | `sudo install -m 0755 tailremote-server-linux-arm64 /usr/local/bin/tailremote-server` |

首次部署时，创建存放设备注册信息的目录：

```bash
sudo install -d -m 0700 /var/lib/tailremote-server
```

### 2. 启动参数与环境变量

| 参数 / 环境变量 | 说明 | 示例 |
| --- | --- | --- |
| `-listen` | 监听地址（配合反向代理时监听回环地址） | `127.0.0.1:17443` |
| `-public-ip` | 写入 WebRTC SDP 的公网 IP（缺省时自动探测） | `<your-public-ip>` |
| `-udp-min` / `-udp-max` | WebRTC 中继 UDP 端口范围 | `31117` / `31120` |
| `-state` | 设备注册状态持久化文件路径 | `/var/lib/tailremote-server/state.json` |
| `TR_SERVER_KEY` | 设备注册和查询「我的设备」使用的共享密钥 | `<your-server-key>` |
| `TR_ADMIN_KEY` | 管理设备的独立密钥，请勿分发给客户端 | `<your-admin-key>` |
| `TR_SHARE_DEVICES` / `-share-devices` | 是否向持有共享密钥的客户端列出设备，默认关闭 | `true` 或 `false` |

**设备列表共享**（需使用包含此开关的新版 Release，`v2.5.1-public.1` 尚不支持）。修改 systemd 环境变量后，执行 `sudo systemctl daemon-reload` 和 `sudo systemctl restart tailremote-server`，然后在客户端刷新「我的设备」。

- `false` 时，使用正确共享密钥请求 `GET /_api/peers` 返回 `{"devices":[]}`，本机连接历史也不会补入列表。仍可用 ID 和密码连接。
- `true` 时，客户端显示除自己外的全部登记设备，标注在线或离线。请仅在信任所有持有共享密钥的用户时开启。
- `GET /_api/devices` 供管理员盘点设备。新版未配置 `TR_ADMIN_KEY` 时禁用管理接口。请为管理员单独设置密钥。

### 3. systemd 服务示例

创建 `/etc/systemd/system/tailremote-server.service`，将两个密钥占位符替换为不同的随机值。只将 `TR_SERVER_KEY` 填入客户端。

```ini
[Unit]
Description=TailRemote Public Rendezvous & Relay Server
After=network-online.target
Wants=network-online.target

[Service]
Type=simple
Environment="TR_SERVER_KEY=<your-server-key>"
Environment="TR_ADMIN_KEY=<your-admin-key>"
Environment="TR_SHARE_DEVICES=false"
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
sudo systemctl is-active tailremote-server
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

在另一台电脑上配置同一台服务器时，点击 **公网服务器** 卡片中的 **复制**，再到另一台电脑的同一卡片点击 **粘贴**。核对地址后点击 **保存并共享**。也可以只粘贴服务器地址，此时会清空原密钥。

复制内容包含服务器地址和明文共享密钥。请只通过可信渠道传递，用完后清空剪贴板。本机访问密码和跳过 TLS 校验的设置不会一同复制。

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
