# memoc

**桌面 AI Agent 客户端** —— 本地优先的桌面智能体工作台。把对话、工具执行、子 Agent 协同与桌面操作收进同一个可执行、可观测、可治理的运行时。

C++20 自研引擎 + CEF 154 界面内核，React 18 / Vite 6 前端，SQLite 本地存储，支持 MCP 外部工具接入。

---

## 这是什么

memoc 不是聊天窗口的简单封装，而是一套把**推理、工具、进程、桌面与数据**全部纳入同一运行时的客户端：

- **对话与协同** —— 多项目多会话工作台，流式思考与工具调用实时渲染，会话级消息队列，子 Agent 串行 / 并行派发与回收
- **工具与执行** —— 文件读写改删移、项目内容检索、联网搜索与网页抓取、命令执行与子进程托管、MCP 外部工具按会话注入
- **治理与可观测** —— 逐轮上下文 / 思考 / 正文 / 工具调用全部落库，日志页按「消息 → 轮次 → 明细」三级结构重建，token 用量与上下文占用可追溯
- **桌面自动化** —— 截屏取证、屏幕 OCR、键鼠操作、窗口管理、UI 元素树读取、浏览器自动化、进程与剪贴板（引擎已独立成库：[computeruse](https://github.com/parthur2/computeruse)）
- **运行时治理** —— 多语言多版本并存与切换、上下文压缩与压缩测试台、模型与端点管理、错误分级与重试策略

---

## 架构

```
┌─ 前端展示层 ────────────────────────────────────────┐
│  React 18 · Vite 6 · TailwindCSS · SCSS             │
│  对话区分轮渲染 / Markdown / mermaid / 工具卡 / 日志页  │
│  只消费后端给出的判定结果，不自行聚合业务状态            │
└──────────────────────────────────────────────────────┘
                      ↕ WebSocket 主通道（CEF 注入桥兜底）
┌─ Agent 引擎 ────────────────────────────────────────┐
│  infra / internal / product 三层                      │
│  角色 YAML 驱动装配：工具白名单 / 提示词 / 结果摘要       │
│  scheduler（调度者）与 worker（执行者）分离             │
└──────────────────────────────────────────────────────┘
┌─ 存储层 ────────────────────────────────────────────┐
│  SQLite：registry.db（工作区 / 项目 / 供应商 / 模型）   │
│          project.db（会话 / 消息 / 轮次 / 工具 / 日志）  │
└──────────────────────────────────────────────────────┘
```

事件通道同一时刻只有一档生效：WebSocket 真连上并订阅完成后由前端触发切换，用同连接上的 `ping/pong` 作为有序屏障；切走后 CEF 桥事件直接丢弃，同一事件不会渲染两次。页面刷新可续接当前轮次。

---

## 目录结构

```
src/
  agent/       Agent 运行时（infra / internal / product 三层）
  midware/     业务编排（配置 / 对话 / 项目 / 运行时 / 技能）
  storage/     存储层（db 连接基建 → 两套库的仓储 → 门面）
  uipc/        前后端协议常量（事件信封 / 模型与界面命令）
  utils/       公共库（下载 / 平台 / WebSocket / 第三方）
  window/      CEF 宿主与窗口行为
  apps/        可执行入口（memoc / agent_cli / ag）
  .memoc/      随包部署的运行时资源（角色 YAML / 运行时目录）
webui/         前端工程（Vite）
cmake/         CMake 构建段（按职责拆分）
external/      第三方源码（ripgrep → 内容检索引擎；computeruse → 桌面自动化引擎）
scripts/       构建 / 部署 / 校验脚本
```

---

## 构建

### 前置依赖

| 依赖 | 说明 |
|---|---|
| Visual Studio Build Tools 2022+ | MSVC v143 工具链 + Windows SDK 10 |
| CMake 3.20+ | 构建编排 |
| Node.js 18+ | 构建前端（Vite） |
| Rust 工具链 | 构建内容检索引擎 `memoc_grep.dll` |
| CEF 154 | 默认读 `cef_154.0.8037.58_windows64/`，也可用环境变量 `CEF_DIR_WIN` 指向 |
| Inno Setup 6 | 仅打包安装包时需要 |

### 一键构建 + 打包安装包

```bat
一键打包安装包.bat
```

依次执行：全量构建 → 杀毒软件预检 → 定位 Inno Setup → 生成 `installer\memoc-Setup.exe`。

### 分步构建

```powershell
# 全量（前端 + C++ + 部署到 build\release）
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build.ps1

# 只编前端
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build_web.ps1

# 只编后端
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build.ps1 -Target memoc
```

`-Target` 可选 `all`（默认，产出 `memoc` / `agent_cli` / `ag`）、`memoc`、`ag`。

### 运行

```bat
一键运行.bat
```

> 请**双击或经 Shell 启动**，不要从终端直接启动 —— 终端启动的 GUI 会被折进「终端」的应用组，任务管理器里看不到独立进程组。

产物在 `build\release\`：`memoc.exe`（主程序）、`agent_cli.exe`（命令行 Agent）、`ag.exe`（轻量壳，读模型库后调 `agent_cli`）。

---

## 三个可执行入口

| 入口 | 说明 |
|---|---|
| `memoc` | 桌面主程序。CEF 界面 + 完整 Agent 能力 |
| `agent_cli` | 命令行 Agent，支持 `--tui` 交互界面与 `--cfg-*` 配置读写 |
| `ag` | 轻量壳，读 `registry.db` 模型库取默认模型后调用 `agent_cli` |

---

## 配置

配置真源是 `registry.db` 的 `base_config` / `agent_config` 两张表（键名形如 `keypath.keyname`），通过 `agent_cli` 读写：

```powershell
# 读一条配置
agent_cli.exe --cfg-get webview cdp_port

# 写一条配置
agent_cli.exe --cfg-set webview cdp_port 9222

# 列全部配置
agent_cli.exe --cfg-list
```

> 出厂默认值以代码为准（`src/midware/config/agent_config_support.cpp`），配置文件本身已退役。

### 启用 CEF 远程调试（CDP）

把 `webview.cdp_port` 设为大于 0 的值即可启用，默认 9222：

```powershell
agent_cli.exe --cfg-set webview cdp_port 9222
```

启用后可用 Playwright 或 DevTools 访问 `http://127.0.0.1:9222/json/version`。

> ⚠️ CDP 会暴露 localhost 的完整控制能力（本地进程可能读取 cookie、执行 JavaScript）。仅在可信的调试机器上启用。

### 无 GPU 环境

```bat
set PROC_SOFTWARE_RENDER=1
```

- **Windows**：渲染进程走 ANGLE 软件渲染（`disable-gpu` + `use-gl=angle`）
- **Linux / headless**：走系统 Mesa 软件 GL（`disable-gpu` + `use-gl=desktop`/llvmpipe）

---

## 数据与日志

| 位置 | 内容 |
|---|---|
| `<exeDir>\.memoc\workspace\` | 存储根：`registry.db` + 各项目 `project.db` |
| `<exeDir>\logs\` | 日志根：LLM 调用日志、DB 降级记录 |

存储根与日志根可用环境变量 `MEMOC_STORAGE_ROOT` / `MEMOC_LOGS_ROOT` 覆盖。

### LLM 调用日志（`logs\llm_*_<sid>.jsonl` / `.log`）

每个会话一组（文件名带会话键 `<sid>`）。四个 `.jsonl` 每行一个 JSON 对象，两个 `.log` 是分段文本块。

| 文件 | 内容 |
|---|---|
| `llm_request_<sid>.jsonl` | 每次请求两行：`phase=request`（请求体）+ `phase=result`（耗时/成败） |
| `llm_trace_<sid>.jsonl` | 每次交换一行的完整快照（请求 + 响应 + 解析结果 + 计时） |
| `llm_response_<sid>.jsonl` | 每个响应事件一行（`type` = `other`/`think`/`content`/`tool_call`） |
| `llm_tool_<sid>.jsonl` | 每次工具调用一行（`action`/`params`/`output`/`ok`/`status`/`duration_ms`；失败时多一个 `error`） |
| `llm_content_<sid>.log` | 每轮一段：`--- think ---` / `--- content ---` / `--- tool_calls ---` |
| `llm_msg_<sid>.log` | 每轮一段：token 占用行 + `--- request ---` + 展开后的 messages |

`llm_trace` 里的关键字段：

- `response_meta`：流末尾固化的 JSON，含 `model` / `finish_reason` / `prompt_tokens` / `completion_tokens` / `total_tokens`
  - `finish_reason`：`stop` / `length` / `content_filter` 等；`length` 通常代表截断
  - `model`：服务端回传的模型名（与请求的 model 不一定一致）
- `parsed_content`：从 SSE 流中提取的人读正文（与元信息分离）
- `parsed_think` / `parsed_toolcalls`：思考文本 / 工具调用渲染文本
- `first_token_ms` / `latency_ms`：首 token 耗时 / 整次请求耗时
- `uuid`：会话键（与文件名后缀一致）

---

## 技术栈

C++20 / CEF(Chromium 154) / React 18 / Vite 6 / TailwindCSS / SCSS / SQLite / WebSocket / MCP / Rust / CMake / Inno Setup

---

## 相关仓库

| 仓库 | 说明 |
|---|---|
| [parthur2/computeruse](https://github.com/parthur2/computeruse) | 桌面自动化引擎，独立 Rust crate（crate 名 `cu`，可执行文件 `memoc_cu`）。截屏 / OCR / 键鼠 / 窗口管理 / UI 元素树 / 浏览器自动化 / 隐藏桌面 / 沙箱档，共 **122** 个动作；既能当独立进程跑（NDJSON over stdio，宿主逐条下发请求），也能当 lib 被别的 Rust 项目依赖。本仓的桌面自动化能力由它提供；OCR 引擎与模型的下载指向（不入库）见该仓的 `assets/onnxruntime/` |

> 本仓 `external/computeruse` 与该仓同源：本仓那份带随包部署与胶水层，公开仓只发纯 Rust crate。

---

## 许可

本项目自有代码按 **[Apache License 2.0](LICENSE)** 授权 —— **免费、可商用**：可自由使用、
修改、再分发，也可以集成进闭源产品。Apache-2.0 只要求保留版权与许可声明、标注改动，
没有 copyleft 传染，也没有商业使用限制。

- 许可全文：[`LICENSE`](LICENSE)（Apache-2.0 官方原文）
- 第三方归属：[`NOTICE`](NOTICE)
- 边界：本仓自有代码（`src/`（不含 `src/utils/third_party/`）、`webui/src/`、`external/`）
  适用 Apache-2.0；vendored 的 FTXUI（MIT）与 SQLite（public domain），以及 CEF、
  ONNX Runtime、PP-OCRv3 OCR 模型、crates.io / npm 依赖等第三方组件**各自适用其原许可**
  （构建期下载与包管理器安装的组件不入库，清单见 `NOTICE`）
