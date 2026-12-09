# scripts/test_memoc.md —— 「一键测试」的分层清单（配套 `scripts/test_memoc.ps1`）

> 驱动逻辑在 `scripts/test_memoc.ps1`（**L0 + 分层调度**）、`scripts/test_memoc_l1.ps1`（**L1 单元层**）、
> `scripts/test_memoc_l2.ps1`（**L2 模拟层**）与 `scripts/test_memoc_l3.ps1`（**L3 真实层**）；
> 本文件是**每层跑什么、验什么的清单**。
> 拆成几个文件的原因：驱动脚本加完新闸门后顶过 30KB 单文件红线（AGENTS.md 三·代码规则）
> ⇒ 清单（说明）归文档，驱动（代码）留脚本（与 `build.ps1` ↔ `build.md` 同一套做法）。
> 🔴 L3 段后来也拆出去了：加完 L3-aa / L3-ab 后 `test_memoc.ps1` 顶破 30KB
> ⇒ L3 清单独立成 `test_memoc_l3.ps1`（由 `test_memoc.ps1` 的 `-Only L3` / `-Live` 调用）。
> 🔴 L1 / L2 也随后拆出去了：加完「角色 yaml 白名单」闸门后又顶破 30KB（工作区 30.8KB）
> ⇒ L1 / L2 各自独立成 `test_memoc_l1.ps1` / `test_memoc_l2.ps1`，
> 主脚本只留 L0 与**分层调度**（哈希表 splat 传参，子脚本退出码 = 该层失败项数）。
>
> 🔴 **机器可读的清单真源 = `test/scripts/test_domains.py`**（`DOMAINS` / `L2_ITEMS` / `GATES`）：
>    两个驱动脚本都从它读清单，不各自维护一份 ⇒ 不会出现「脚本改了、清单没跟上」。
>    本文件是**给人看的说明**（验什么、为什么这么设计），真源是那份 JSON/Python 数据。

---

 ---------------------------------------------------------------------------
 口径：ovms 分层（单元 → 模拟 → 真实），逐条打印 "PASS <name>" / "FAIL <name>"，末行汇总。
   L0 交付新鲜度：确保「跑的就是改的」，拦住"看起来没实现"的假象
     L0-a webui/dist 不旧于 build/release/dist —— CEF 实际加载后者，增量构建只更新前者时功能会缺席
     L0-b 问构建系统「这个 exe 是不是当次的」（MSBuild 判 up-to-date）—— C++ 改了没重建 → 全绿假象
         （messageId 收口等 C++ 改动必查）。🔴 不用「exe mtime vs src 最新 mtime」判：exe mtime 是
         **最后一次真实链接**的时刻（up-to-date 时不重链 ⇒ 时间戳不动），且 src/apps/agent_cli*
         不进 memoc.exe ⇒ 改 apps 会误报「memoc 没重建」，而真没重建时也会被一起忽略 ⇒ 闸门失灵
     L0-c 交付 exe == cmake 产物（SHA256）—— 拦住「编出来了但没部署到交付目录」
     L0-d 运行时内置种子部署幂等（test\scripts\seed_deploy_test.ps1）—— 交付目录里已有「同一份源」
         解出来的内容 ⇒ 跳过解压/复制（不删目录）；源变了 / 标记丢了 / 载荷缺了 ⇒ 必须重新落地
   L1 单元（C++ 原生 harness，链接 agent_storage.lib）
     L1-00 audit_test_targets.py（**每个测试目标都接进了一键入口**的审计：防「改了功能、测试没跟上」
         ⇒ 编译不过 ⇒ 一键层红着没人看；未接进的必须显式登记豁免原因）
     L1-a section_parse_test（<section tp=*> 解析核心，tasksteps 注入）
         + round_event_test（LLM chunk → 业务事件映射；幽灵 RoundStart 回归）
         + changelist_test（file_changes 落库口径：按文件唯一 + +/- 行数）
     L1-b storage 套件 19 个 target（新 storage：bootstrap / 落库 / 历史 / midware 桥接）
     L1-b2 midware_store（存储适配层 midware_storage_*.cpp：会话级联真删 / 落库 / 翻页 / sweep）
     L1-c2 ws_frame + ws_stream（WS 帧编解码/握手/信封 + per-sid 环形缓冲：断线续传的底座）
     L1-c3 ws_proto（WS 通道**真实 socket** 协议：握手/token/Origin 白名单/订阅/seq/续传/gap/退订/心跳/关闭）
     L1-d text_trunc + p0_log（UTF-8 截断内核 / Log 有界格式化）
    L1-d2b yaml_mini_test（**yaml 解析器**：🔴 列表项缩进错位时**不丢数据 + 不吞后续文档 + 报诊断**；
         正常 yaml 零误报）—— 守住「静默吞掉整个文档」这类最隐蔽的缺陷
     L1-e proc_tools（内置子程序工具 + shell 退出码语义）
     L1-f tool_diff（逐行 diff 内核 diffLineOps/groupLineHunks + 工具说明强制策略 applyToolDescPolicy）
     L1-f2 tool_text_test（正文协议文本 → 工具调用：XML/JSON 两种形态的解析口径）
     L1-f3 teardown_order_test（静态析构顺序回归：Infra/Agent 退出期不得二次释放）
     L1-g grep_tools（内置内容检索工具 grep_search：Rust 引擎 DLL 加载 / 命中与相对路径 /
         literal / include / 翻页 / 上下文行 / 越权拦截 / 缺参 / 非法正则）
     L1-h web_tools（内置网络工具 web_search：schema 合法 / URL 组装与 freshness 映射 /
         rss·json·html 三种解析 / 正文抽取 / SSRF 内网拦截 / 错误 marker /
         🔴 **mode=request**：本地 echo 服务器验 method/headers/body 真发出去 +
         危险方法与危险头被拒 + 内网仍被拦）
     L1-i builtin_tools（**全部 27 个工具**的总闸门：16 内置 + 11 产品层调度的工具名全集
         不重不漏 / 每条定义合规（名字·说明·schema·properties·required）/ 卡头字段路径有效 /
         生产说明策略全过 / 注册表可达且 builtin 分组正确 / 内置工具不受会话闸限制而产品层受限制 /
         file_read·file_write·shell·sleep·file_dir·agent_cancel·file_delete·file_move 的行为；
         其中 file_dir 真跑 cmd /c dir 与输出**逐字比对**（单层 / 递归 /s / 通配符三种形态）/
         🔴 **file_delete 软删除**（进回收站·保留原相对路径·索引·同名加序号让位·restore 还原·
         越界与回收站自身被拒）/ **file_move**（移动改名·目录连树搬走·目标存在默认报错·
         overwrite 覆盖）/ **file_read 类型识别**（md/svg 直读·二进制与图片明确报错））
     L1-i file_edit（内置工具 file_edit：默认只改第一处 / replace_all 全改 / 回执报真实匹配处数 /
         失败诊断 meta / 信封 hint 不误报「文件不存在」）
     L1-i text_replace（文本替换内核：不重叠计数 / 全部替换 / 替换串为空或含 needle 时不死循环）
   L2 模拟（前端，纯 Node，无需真浏览器/LLM）
     L2 webui/e2e/agentbar.test.mjs（对话页右上角「Agent 工具栏」真 DOM：主 Agent 红 +
           子 Agent 蓝方框 + 15px 圆角发光边 + **running 才画流动光带（停下即静止）** +
           选中态填充高亮 + 圈号序号 + 点方框切换）
     L2 webui/e2e/agentconv.test.mjs（点子 Agent ⇒ 对话区**实时切到它的对话记录**：
           默认主 Agent / 点子 Agent 换成它的轮次与正文 / 运行中无内容显示「正在运行…」/
           点主 Agent 切回 —— 子 Agent 复用 ConvTimeline 的 bare 模式 ⇒ 渲染逐字同源）
     L2 webui/selftest-subagents.mjs（**子 Agent 归属判定 + 恢复路径的实时流定位**：
           刷新后正在跑的子 Agent 不丢（右上角方框）+ 历史路径不丢弃认不到父调用的子 Agent +
           **工具卡按数据取子 Agent**（agent_resume 续跑时也拿得到它挂着的子 Agent）+
           源码契约（恢复路径把定位键灌进 spec / agent_resume 把 tc.id 传下去 /
           前端工具卡不再拿 spawns_subagent 标志当门）—— **红绿对照已做**：改回去重跑会转红）
     L2 webui/e2e/tasksteps.test.mjs（前端解析同口径 + 5 态 icon/cls + splitSections/stripSections + 挂载点契约）
     L2 webui/e2e/convhist.test.mjs（「对话历史索引条」静态契约：常驻 25px / 无边框无背景 /
            撑满 ae-body / 只列用户消息 / 横杠刻度 18-22-25px + 平滑过渡 / 竖向居中
            —— 真实 hover 宽度与点击行为另由 L3-s verify_convhist.py 把关）
     L2 webui/e2e/pbdrawer.test.mjs（项目浏览**窄档抽屉** 真 DOM + mock 后端通道：
           面板可用宽 < 500px ⇒ pb-tree 变右侧浮层（absolute + translateX 收起）/
           预览区不被挤压 / 鼠标移右缘滑出 / **选中打开文件后自动收起** / 变宽恢复常驻右列）
    L2 webui/e2e/projbrowser.test.mjs（「项目浏览」VSCode 风格文件树 + **面板内部分左右区**
    L2 webui/e2e/statusbar.test.mjs（顶栏 Z1 静态契约 + **真 DOM**：无「中断本轮」按钮 /
           无 conv·project 药丸 / ae-meta 的「每秒 x token」有值才显示、无值不显示
           —— 真实链路上链另由 L3-u verify_statusbar.py 把关）
    L2 webui/e2e/auxpanels.test.mjs（右侧辅助面板 **真 DOM**：JSON 形态工具调用折叠成工具块
           （不再平铺进气泡）/ 工具卡显示失败原因（out 空只有 err 时也有话说）/
           工具调用页签按 round 升序分组且复用对话区工具卡（可展开收缩）/
           警告·错误每行有标题 + 点击展开内容）
    L2 webui/e2e/railaux.test.mjs（最右 Z7 图标轨道 **真 DOM**：外框宽 45px（--z7-w 真源）+
           按钮 34px 且中心 == 轨道内容盒中心（左右居中、不溢出）+ 选中态左侧高亮条贴轨道左内边缘；
           辅助区默认页签 = 任务步骤（steps 高亮 + .steps-pane 挂载 + .pb 不挂载））
            （右侧树 220px / 左侧 pb-vh+pb-view 预览）+ 预览分发（代码/图片/markdown/文本）
            + 目录判定口径（d 是布尔）+ v1.33.0 六项需求（图片工具条与全屏 / mermaid /
            多语言高亮 / 统一字号 / 文本可看 / 全项目搜索）静态契约）
            —— 真实渲染另由 L3-t verify_projbrowser.py 把关
   L2 webui selftest-markdown.mjs（对话区 Markdown 解析 + 渲染层：块型 / 行内 / 未闭合标记不吞内容 /
       表格（GFM 口径：表头+分隔+数据行 / 对齐 / 竖线例外）+ 渲染层真出 <table>
       + v1.33.0 高亮与 mermaid 围栏）
       + selftest-toollog.mjs（历史工具行：真实列 → feed 行 / ±行数 / 回灌语义 / 运行中→结果覆盖）
       + selftest-railexpand.mjs（左栏项目组展开/收缩记忆：解析 / 序列化 / 默认规则 / 往返）
       + selftest-roundblocks.mjs（对话区「每个 round 一个段落」：按轮建块 / 正文思考逐轮拆 /
         工具卡按轮取，不再堆在最后一条消息下；含 live 标记：哪一轮在思考）
       + selftest-thinkticker.mjs（思考块「满行跑马灯」：打字机窗口推进 / 满行清空从左侧重来 /
         动态静态图标 / 满行 flex 容器契约）
     L2 verify_role_yaml_tools.py（**角色 yaml 白名单闸门**：worker / scheduler 的工具列表项
       缩进必须是 2 空格 + 工具名合法 + 工具数与契约一致（27 / 16）。
       🔴 为什么要有：yaml_mini 的列表解析**缩进错了会静默截断**（不报错、后面的工具直接消失）
       ⇒ 模型那边表现为「工具凭空不见了」，外部必须有闸门守住）
     L2 verify_agent_prompt_block.py（**角色 yaml 的 prompt 块完整性闸门**：顶层缩进不得回退 /
       prompt 块不得被截断 / 声明了 allowed_tools 就必须有 {tools} / 占位符都得被 prompt.cpp 支持。
       🔴 为什么要有：块标量遇到缩进回退到 0 的行**当场结束**，后面的 {tools} 与
       {resultsummary_block} 静默消失（2026-11-03 worker.yaml:118 少两个空格 ⇒ 子 Agent 的
       system 段只剩 2474 字符、永远不知道能并行、也不知道该写完成标记））
    L2 verify_webui_scope.py（前端源码模块级自由变量自检：漏 import / 漏声明在编译期拦住）
     L2 verify_webui_styles.py（样式层结构自检：孤儿分片 / @use 断链 / 30KB 红线）
     L2 selftest-queue.mjs（**队列前端契约**：六个 queue_* 桥封装的命令名与载荷口径 / 返回归一 /
         错误传播 / resolveQueueTarget 队列定位 / MessageQueuePanel 渲染层）
   L3 真实（隔离沙箱 / 真 LLM）
     L3-a verify_runtime_delivery.py（副本沙箱真实产出：system 里「项目/工作目录：」== 会话选中项目 path；
            roundlist.usermsg「任务：」首段为 user）—— 只读落库/请求日志，**默认跑，不需 LLM**
     L3-f verify_rail_expand.py（左栏项目组展开/收缩状态跨重启保留：真鼠标点 chevron + 真起停进程 +
            落库 ui.rail_expanded）—— **默认跑，不需 LLM**
     L3-g verify_release_exe.py（build\release\memoc.exe 是不是刚编译的那份：SHA256 核对 +
            真把 app 跑起来验「新键 ui.rail_expanded 在回包里」）—— **默认跑，不需 LLM**
     L3-h verify_history_rounds.py（历史回放：助手正文还原成**逐轮正文**（不是只剩末轮）/ 轮内
            user→assistant 顺序 / 旧版「标题劫持」遗留轮剔除）—— **默认跑，不需 LLM**
     L3-i verify_history_rounds_realdata.py（真实 project.db **只读快照**进沙箱复验：长任务会话
            的助手正文是不是只剩末轮；真实库不存在则 SKIP）—— **默认跑，不需 LLM**
     L3-j verify_session_purge.py（删会话 / 清空未指定项目 ⇒ 6 张表真删：真实库只读快照进沙箱，
            走真 bridge 命令后直接查表）—— **默认跑，不需 LLM**
     L3-k verify_round_blocks.py（对话区「每个 round 一个段落」的轮号键：轮块与工具行同源 +
            轮号是**会话累计轮号**不是 roundlist.id 全局自增）—— **默认跑，不需 LLM**
     L3-l verify_grep_e2e.py（内置 grep_search 端到端：mock LLM 发工具调用 → 真 agent_cli 执行
            → 真命中回传）—— **默认跑，不需 LLM**
     L3-m verify_web_e2e.py（内置 web_search 端到端：mock LLM 发工具调用 → 真 agent_cli 出网
            → 搜索结果与网页正文回传）—— **默认跑，不需 LLM**
     L3-n verify_cli_config.py（配置写入通道：真 agent_cli 的 --cfg-* 写 registry.db
            → **直接查库**核对落盘行）—— **默认跑，不需 LLM**
     L3-o verify_web_desktop.py（桌面端 web_search：沙箱里真 memoc.exe + mock LLM
            → 真出网打 mock 搜索后端 → 结果回传 + 落库）—— **默认跑，不需 LLM**
     L3-p verify_md_table.py（桌面端 Markdown 表格：沙箱里真 memoc.exe + mock LLM 回一段
            含表格的正文 → 对话区渲染成 <table>（表头/数据行/对齐类/前后段落不丢））—— **默认跑，不需 LLM**
     L3-q verify_round_cards.py（桌面端分轮渲染：mock LLM 回三轮（前两轮带工具调用）→ 对话区
            真出 3 个轮块、工具卡各归各位、**没有**「更早轮次」孤儿块；再重开会话验历史回放
            同口径）—— **默认跑，不需 LLM**
     L3-r verify_tasksteps_panel.py（「任务步骤」面板：mock LLM 回带 <section tp=tasksteps> 的正文
            → 面板显示**步骤清单**（标题 + 状态）而非工具调用流水；再重开会话验历史回放同口径）
            —— **默认跑，不需 LLM**
     L3-s verify_convhist.py（「对话历史索引条」：沙箱真 memoc.exe + 真实库只读快照 + CDP **真鼠标事件**
            ⇒ 常驻 25px / 无边框无背景 / 只列用户消息 / 刻度默认 18px、hover 25px、邻居 22px
              / 点刻度真跳到那条提问 + 落点高亮）—— **默认跑，不需 LLM**
     L3-t verify_projbrowser.py（「项目浏览」左右分区：右侧树 220px + 左侧 pb-vh/pb-view 预览；
            沙箱真 memoc.exe + 真鼠标 ⇒ 树真能展开 / 代码带行号 + **真高亮** / markdown 真渲染 +
            **mermaid 真出 svg** / 图片真加载（file:/// 绝对 URL，naturalWidth>0）
            + **图片工具条与全屏（工具行在屏幕中下方且居中）** / **文本文件可看** /
            **二进制如实提示** / **搜整个项目（没展开过的目录也命中）** /
            **查看区字号 ≥13.5px 且真落 base_config**）—— **默认跑，不需 LLM**
    L3-u verify_statusbar.py（顶栏 Z1：沙箱真 memoc.exe + mock LLM + 真人路径 ⇒ 顶栏无「中断本轮」
           按钮 / 无 conv·project 药丸；且 tok/s **整链上链**：协议层 content 事件带 tps
           → 运行模型态 tps>0 → 界面 .ae-meta 出现「N tok/s」）—— **默认跑，不需 LLM**
    L3-v verify_round_usage.py（roundlist.usage(token 用量明细 JSON) + 工具失败原因落库
           + 失败日志进 oplogs(error 级) + idx_oplog_conv_type 索引 + 老库补列
           —— mock LLM 带 usage 段 → 真 agent_cli 跑一轮（工具故意失败））—— **默认跑，不需 LLM**
    L3-z verify_ws_multi_session.py（**WS 事件通道真机闸门**：沙箱真 memoc.exe + mock 慢速 LLM
           + CDP 真人路径 ⇒ ①前端 WS 真连上且**事件通道切到 ws** ②会话 A 跑着的时候建出会话 B
           并同时发消息 ⇒ mock 收到 **2 条请求且时间窗重叠**（真并发，不是串行）
           ③**相互切换**互不串台 ④**断开**（真关掉那一条 WS）⇒ 退回 CEF 桥（界面不哑）
           ⑤**重连**后切回 ws、订阅还在 ⑥重连后照常收流式回复
           ⑦**抓到线上帧**按 sid / (sid,round) 分组核对：seq 单调、chunk 序号连续、
           正文 == 各自 mock 回复（**跨会话串台当场抓住**））—— **默认跑，不需 LLM**
     L3-aa verify_queue_bridge.py（**队列 6 个桥命令 + 会话模型 mid 往返**：沙箱真 app + CDP 调
           queue_add/list/update/delete/set_flag/take ⇒ 入队不插队 / 窥探不删行 / 改文案不改 sort /
           直查 project.db 的队列表与 conversationlist.config 核对 model_id 是 JSON 数字）—— **默认跑，不需 LLM**
     L3-ab verify_queue_consume.py（**队列消费闭环**：沙箱真 app + mock LLM 跑一轮 ⇒ 被消费的队列行已删 /
           本轮没消费的仍在 / insert_msg 落 roundlist.insert_msg / 补充信息真进了发给 LLM 的上下文）—— **默认跑，不需 LLM**
    L3-at verify_window_maximize.py（**窗口最大化 + 标题区双击**：沙箱真 app + **真 Win32 真鼠标输入**
           ⇒ ①最大化**正好铺满工作区**（不溢出边框厚度 / 不盖任务栏）②CEF 子窗跟满客户区
           ③还原回原尺寸 ④**标题区真双击**切最大化 / 再双击还原 ⑤**单击不误触发**）—— **默认跑，不需 LLM**
    L3-au verify_computeruse.py（**桌面自动化 sidecar + computer_* 工具族**：**真起 memoc_cu.exe 走 NDJSON**
           ⇒ ①list_screens 真枚举出显示器 ②wait 真阻塞 ③未知动作必报失败 ④run_script 真跑脚本
           ⑤交付目录已部署 sidecar；再**问编译产物要真名单**核对两个 agent yaml 白名单双向一致
           ⑥**H 段**：stdout 每行都是合法 JSON（协议帧纯净）+ 宿主那条通道一问一答、顺序对应
           （跑 sidecar_channel_selftest））—— **默认跑，不需 LLM**
    L3-aw verify_computeruse_self_guard_real_llm.py（**自身防护闸 · 真 LLM 模拟人操作**：沙箱真 app
           + CDP 真点输入框 + 真逐字敲 + 真按 Enter + 真 LLM ⇒ 模型去要受保护窗口时**明确失败**
           （回包带 [protected_process]、被拒 pid = 宿主自己）+ 模型如实回报 + 宿主安然无恙
           ）— **需 -Live**（占用户桌面，单轮 3–5 分钟；且用户自己开着的 memoc 须先关掉）
     L3-b verify_tasksteps_ui.py（真 LLM：落库 / 辅助区页签与步骤卡 / 项目浏览高度 / 正文隐去 / 次轮注入）— 需 -Live
     L3-c smoke_persist_4tables.py（真 LLM 两轮：四表全行全列 + messageId 收口 + oplogs 每项目 3000 裁剪）— 需 -Live
     L3-d verify_gui_human_ops.py（桌面端「完整模拟人操作」：真点击/逐字打字/第1轮 Enter+第2轮点发送按钮/
            回复真渲染/四表落库/重开会话还原历史）— 需 -Live
     L3-e verify_toolcard_ui.py（真 LLM：对话区工具卡片 / ±行数 chip / 鼠标点展开收缩 / 逐行 diff /
            Markdown 正文渲染 / agent.tool.desc 种子落库）— 需 -Live

 退出码 = 失败项数（0 = 全绿）。

 用法：
   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\test_memoc.ps1           # L0 + L1 + L2 + L3-a
   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\test_memoc.ps1 -Live     # 全跑（含真 LLM）
   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\test_memoc.ps1 -Only L1  # 只跑某层（L0/L1/L2/L3）
   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\test_memoc_l3.ps1        # 只跑 L3 真实层
   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\test_memoc.ps1 -Changed # 只跑「本次改动受影响」的测试
   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\test_memoc.ps1 -Changed -Files 'webui/src/lib/roundBlocks.js'
   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\test_memoc_l3.ps1 -Gates 'q,ac'   # 只跑指定闸门

---

## 按域选测（`-Changed`）：「改了什么」⇒「该跑什么」

**为什么要它**：全量 = L1(38 项) + L2(25 项) + L3(29 闸门) = **92 个测试单元**，
其中 L3 一层就要十几分钟（每个闸门都要复制 `build/release` + 起进程 + CDP 驱动）。
但改一处小功能通常只影响其中一两个域 ⇒ 全量跑是纯浪费。

**真源**：`test/scripts/test_domains.py`（机器可读，**唯一真源**）：
`DOMAINS`（域 → 触发它的源路径 + 该域要跑哪些测试）、`L2_ITEMS`（L2 全部可跑条目）、
`GATES`（L3 全部闸门）。驱动脚本只做「读表 + 筛选」，**不写任何「哪个测试归哪个域」的分支**
⇒ 加测试 = 在真源加一行；加域 = 在真源加一块。

| 域 | 覆盖什么 | 触发源（示例） | L2 | L3 |
|---|---|---|---|---|
| `chat_round` | 对话区分轮渲染 / 工具卡归属 / 收口等待 | `webui/src/components/zone/col/*`、`lib/roundBlocks.js` | 9 | 6 |
| `aux_log` | 右侧辅助区 + 日志页 + 顶栏 | `zone/aux/*`、`zone/top/*` | 5 | 2 |
| `project_browser` | 项目浏览（树 / 预览 / 窄档抽屉） | `zone/project/*`、`lib/pbFiles.js` | 2 | 1 |
| `window_shell` | AppBar 拖动 / 项目选择器 IPC 契约 / 窗口最大化与标题区双击 | `zone/shell/*`、`zone/overlays/*`、`src/window/**` | 2 | 1 |
| `computer_use` | 桌面自动化（computer_* 工具族 / memoc_cu.exe sidecar） | `builtin/computer_use/*`、`external/computeruse/**`、两个 agent yaml | 0 | 1 |
| `queue` | 会话级用户消息队列 | `lib/bridge_queue.js`、`src/midware/**/queue*` | 1 | 2 |
| `markdown` | 对话区 Markdown 渲染 | `zone/shared/Markdown.jsx`、`lib/sectionParse.js` | 2 | 2 |
| `history_index` | 历史索引条 / 左栏展开记忆 | `zone/rail/*`、`lib/railExpand.js` | 2 | 3 |
| `transport` | 事件通道（WS / HTTP-SSE / 多会话并发） | `lib/wsTransport.js`、`src/midware/**/ws_*` | 1 | 1 |
| `storage` | 落库 / 历史 / 轮次 / 用量 | `src/storage/**` | 0 | 3 |
| `tools_backend` | 内置工具（grep / web / proc / diff） | `src/tools/**`、`src/agent/**` | 0 | 5 |
| `settings_model` | 设置页与模型标识（mid 口径） | `webui/src/components/settings/*` | 1 | 0 |
| `shell_core` | 对话主链路（发消息 / 落库 / 压缩） | `src/midware/chat/*` | 1 | 0 |

**三条硬规则**：

1. **L1 是「全有或全无」**：改了 `src/**` 或 C++ 测试文件才跑（实测 260 秒，主体是 20 个 storage
   target 的重编译）；前端 / 文档类改动跑 L1 是纯浪费 ⇒ `-Changed` 时自动跳过 L1。
2. **共享底座一票否决**：`sandbox_lib.py` / `mock_llm_lib.py` / `tasksteps_lib.py` /
   `gui_type.py` / `gui_long_cdp.py` / `proc_tools_asserts.py` 被所有 L3 闸门 import
   ⇒ 改任一个 ⇒ 触发**全部 12 个域**。
3. **宁多跑不可漏跑**：映射读不出来 / 映射里的脚本不在闸门表里 ⇒ **退回全跑**，不静默跳过。

**清单完整性审计**：`test/scripts/test_domains.py --audit`（已接进 L2 段，每次一键都会跑）——
查 5 件事：①L2 条目指向的文件存在 ②`webui` 下每个**可独立运行**的测试文件都在 L2 清单里
（`projbrowser_v133/v134` 是被 `projbrowser.test.mjs` import 的**子模块**，不算条目）
③L3 闸门指向的脚本存在 ④域里引用的 L2/L3 条目都在清单里 ⑤每个条目都被至少一个域引用
（不然「改了它不触发任何测试」= 死测试）。

---

## 退出码与用法

- 退出码 = 失败项数（0 = 全绿）
- 默认跑：L0 + L1 + L2 + L3-a..z（**不需真 LLM**）
- `-Live`：连真 LLM 的那几层一起跑（L3-b/c/d/e）
- `-Only L0|L1|L2|L3`：只跑某一层
- `-Changed`：只跑「本次改动受影响」的测试（按 git 改动选域）
- `-Files 'a,b'`：显式指定改动文件（优先于 git status；工作树脏时也能确定性地选测）
- `-Gates 'q,ac'`：只跑指定 L3 闸门（只在 `test_memoc_l3.ps1` 上）
