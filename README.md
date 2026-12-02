# 端口转发（C++ 桌面版）

原生 Windows C++ 端口转发工具，无第三方运行库。提供主运行界面、配置维护界面，以及右下角托盘运行状态。

## 文件

| 文件 | 用途 |
| --- | --- |
| `bin\PortForwarder.exe` | 编译好的程序 |
| `proxy.config.json` | 端口映射与访问控制配置 |
| `build.bat` / `build.ps1` | 编译脚本 |
| `src\` | C++ 源码 |

## 快速开始

1. 双击 `build.bat`，或执行：

   ```powershell
   powershell -ExecutionPolicy Bypass -File .\build.ps1
   ```

   需要安装 Visual Studio（含 C++ 桌面开发工作负载）和 CMake。脚本默认使用 VS 2026，失败时回退 VS 2022。
2. 双击 `bin\PortForwarder.exe`，或运行 `run.bat`。
3. 程序默认读取 `proxy.config.json`，并按 `autoStart` 自动开始转发。

配置查找顺序：

1. 命令行 `--config <路径>`
2. 程序目录 `proxy.config.json`
3. 程序目录上一级、上两级
4. 当前工作目录
5. 都没有时，在程序目录生成默认配置

## 界面

- **主界面**：启动/停止、运行状态、当前连接、累计连接、运行日志。
- **配置维护**：监听地址、允许来源、连接日志开关、启动时自动转发、端口映射增删改。
- **托盘**：绿色=全部运行，橙色=部分端口启动失败，红色=已停止；悬停显示规则数和连接数。
- **关闭窗口**：隐藏到托盘，不退出；托盘菜单可重新打开、启停或退出。
- **单实例**：重复启动只会唤起已运行窗口。

运行中会锁定配置编辑，先停止转发再修改。点击“启动转发”时会自动保存当前配置；也可以先点“保存配置”。

## 配置文件

```json
{
  "bind": "0.0.0.0",
  "allow": ["192.168.1.0/24"],
  "quiet": false,
  "autoStart": true,
  "routes": [
    { "listen": 17899, "targetHost": "127.0.0.1", "targetPort": 53683, "note": "deepseek" },
    { "listen": 17898, "targetHost": "127.0.0.1", "targetPort": 1445, "note": "glm" }
  ]
}
```

| 字段 | 说明 |
| --- | --- |
| `bind` | 监听地址，IPv4，例如 `0.0.0.0` 或 `192.168.1.20` |
| `allow` | 允许来源。空数组=不限制；支持 `localhost`、IPv4、CIDR，例如 `192.168.1.0/24` |
| `quiet` | `true` 时不记录逐条连接日志，错误和拒绝日志仍保留 |
| `autoStart` | 程序启动后是否自动开始转发，默认 `true` |
| `routes` | 端口映射数组，至少一条 |
| `listen` | 对外监听端口，1-65535，不能重复 |
| `targetHost` | 目标地址，IPv4 或主机名，默认 `127.0.0.1` |
| `targetPort` | 目标端口，1-65535 |
| `note` | 备注，可省略 |

兼容读取旧格式的 `"target": 端口` 写法；保存时会写成 `targetHost` + `targetPort`。

## 行为说明

- TCP 原样透传，不解析 HTTP，支持 SSE 流式响应。
- 停止转发会断开所有活动连接。
- 目标不可达时尽力返回 HTTP 502；来源不在 `allow` 内会拒绝并断开连接（尽力返回 HTTP 403）。
- 目标端口填写错误、端口被占用、来源被拒绝都会写入运行日志。
- 程序不修改 Windows 防火墙。首次监听局域网地址时，系统可能弹窗，选择“专用网络”允许即可。
- 关闭程序不会删除配置；托盘退出前如有未保存修改会提示。

## 构建

```powershell
# 命令行构建
powershell -ExecutionPolicy Bypass -File .\build.ps1

# 或直接使用 CMake
cmake -S . -B build -G "Visual Studio 18 2026" -A x64
cmake --build build --config Release
```

输出：`bin\PortForwarder.exe`。

源码结构：

| 文件 | 职责 |
| --- | --- |
| `src\main.cpp` | 程序入口、单实例、DPI 初始化 |
| `src\main_window.cpp` | 主界面、配置编辑对话框、托盘、绘制 |
| `src\forwarder.cpp` | TCP 监听、连接、双向转发、允许来源判断 |
| `src\config.cpp` | 配置读取、校验、保存、路径查找 |
| `src\json.cpp` | 无依赖 JSON 解析与转义 |
| `src\util.cpp` | UTF-8/UTF-16、文件、错误文本等工具 |

## 限制

- 仅支持 TCP 和 IPv4；目标地址暂不支持 IPv6 字面量。
- 不做 TLS 终止、HTTP 改写或 UDP 转发。
- 配置修改需要先停止转发，不支持运行中热加载。
- 日志显示在界面内，不写入文件。
- 开机自启需要自行把快捷方式放入启动目录，或用任务计划程序启动 `PortForwarder.exe`。

## 安全提醒

不要把转发端口映射到公网。建议：

- 用 `allow` 限定可信局域网网段；
- 只监听需要的地址；
- 确认目标服务自身仍有鉴权；
- 不需要时停止转发或退出程序。
