# memoc —— 桌面 Agent 主程序（C++ / CEF 进程组）

任务管理器“进程”页里，主程序与它的 CEF 辅助进程（gpu-process / utility / renderer /
crashpad-handler）折叠为一个组：**memoc 主程序**。主进程不再自带 worker 副本，
进程树里只有 CEF 自己的辅助进程。

## 快速开始

```bat
一键构建.bat   :: 编译 + 把运行资源部署进 build\
一键运行.bat   :: 经 Shell 启动（等价双击）
```

然后打开任务管理器 → 进程 → 展开 **memoc 主程序**。
窗口内按钮「统一终止子进程树」= TerminateJobObject 一键终止整棵树；
右上角 **radio 单选**切换 Windows 11 毛玻璃背景材质（亚克力 / Mica / 关闭背景），
文字与半透明控件均由 GDI+ 直接绘制在毛玻璃上（原子合成，无频闪）。

## 成功配方（缺一不可，详见 doc\product\process-group-demo.md §2）

1. **经 Shell（双击/explorer）启动** —— 从终端启动的 GUI 会被折进“终端”的应用组
2. **窗口创建前设置 AUMID**（SetCurrentProcessExplicitAppUserModelID）
3. **子进程 exe 在应用目录树内**（CEF 辅助进程直接用同一个 exe + `--type=` 参数分发）
4. **Job Object（KILL_ON_JOB_CLOSE）** —— 父死子亡 + 一键终止（只管生命周期，与分组无关）


## 结构

```
memoc.exe                     主进程（GUI, AUMID, Job）
└─ memoc.exe --type=<辅助类型>  CEF 辅助进程（gpu / utility / renderer / crashpad）
```

版本 v0.5.0（2026-10-07）。目录不是 git 仓库，未做 push。

## 调试配置：`webview.cdp_port`（默认 0 = 关）

在 `config.yaml` 的 `webview` 段显式配置端口即可启用 CEF 远程调试（CDP）：

```yaml
webview:
  cdp_port: 9222        # 默认 0 = 关
```

填入大于 0 的端口即可启用；例如 `9222` 后，可用 Playwright 或 DevTools 访问 `http://127.0.0.1:9222/json/version`。CDP 会暴露 localhost 的完整控制能力（本地进程可能读取 cookie、执行 JavaScript），仅在 trusted 的调试机器上启用，并保持生产配置为 `0`。

### 无 GPU 沙箱（Windows / Linux）

- **Windows 沙箱无 GPU**：`set PROC_SOFTWARE_RENDER=1` 后再启动 `memoc.exe`，渲染进程会走 ANGLE 软件渲染（`disable-gpu` + `use-gl=angle`，CEF 154+ Win 推荐）。
- **Linux 无 GPU / headless**：导出 `PROC_SOFTWARE_RENDER=1` 再启动，走系统 Mesa 软件 GL（`disable-gpu` + `use-gl=desktop`/llvmpipe）。

## LLM 调用日志（`<exeDir>\logs\llm_*_<sid>.jsonl` / `.log`）

每个会话一组（文件名带会话键 `<sid>`）。四个 `.jsonl` **每行一个 JSON 对象**（key 字母序），
两个 `.log` 是分段文本块。

| 文件 | 内容 |
|---|---|
| `llm_request_<sid>.jsonl` | 每次请求两行：`phase=request`（请求体）+ `phase=result`（耗时/成败） |
| `llm_trace_<sid>.jsonl` | 每次交换一行的完整快照（请求 + 响应 + 解析结果 + 计时） |
| `llm_response_<sid>.jsonl` | 每个响应事件一行（`type` = `other`/`think`/`content`/`tool_call`） |
| `llm_tool_<sid>.jsonl` | 每次工具调用一行（`action`/`params`/`output`/`ok`/`status`/`duration_ms`；失败时多一个 `error`） |
| `llm_content_<sid>.log` | 每轮一段：`--- think ---` / `--- content ---` / `--- tool_calls ---` |
| `llm_msg_<sid>.log` | 每轮一段：token 占用行 + `--- request ---` + 展开后的 messages（system/user/assistant/tool） |

`llm_tool` 的 `params` 是**参数值数组**（按调用顺序，如 `["multi.txt","replace"]`），不是参数字符串；
`status` 取 `done`（成功）/ `failed`（失败，失败时 `output` 为空、原因在 `error`）。

`llm_trace` 里的关键字段：

- `response_meta`：流末尾固化的 JSON，含 `model` / `finish_reason` / `prompt_tokens` / `completion_tokens` / `total_tokens` 等
  - `prompt_tokens`：输入 token 数（成本核算）
  - `completion_tokens`：输出 token 数
  - `total_tokens`：合计
  - `finish_reason`：`stop` / `length` / `content_filter` 等；`length` 通常代表截断
  - `model`：服务端回传的模型名（与请求的 model 不一定一致）
- `parsed_content`：从 SSE 流中提取的人读正文（与上面元信息分离）
- `parsed_think` / `parsed_toolcalls`：思考文本 / 工具调用渲染文本
- `first_token_ms` / `latency_ms`：首 token 耗时 / 整次请求耗时
- `uuid`：会话键（与文件名后缀一致）

