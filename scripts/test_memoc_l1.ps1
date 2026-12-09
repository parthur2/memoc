# scripts/test_memoc_l1.ps1 —— L1「单元」层的驱动。
# 由 scripts/test_memoc.ps1 调用（-Only L1 走这里），也可单独跑。
# 🔴 为什么拆出来：test_memoc.ps1 加完新闸门后顶破 30KB 单文件红线（AGENTS.md 三·代码规则）
#    ⇒ L1 清单独立成文件（与 L3 层 scripts/test_memoc_l3.ps1 同一套做法）。
#
# 用法：
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\test_memoc_l1.ps1
param(
    [switch]$Changed,
    [string]$Files = '',
    [string]$Root = '',
    [string]$Py = 'C:/Users/yaoli/.workbuddy/binaries/python/versions/3.13.12/python.exe'
)
$ErrorActionPreference = 'Stop'
if (-not $Root) { $Root = Split-Path $PSScriptRoot -Parent }
Set-Location $Root

$fails = @()
function Step([string]$title, [scriptblock]$body) {
    Write-Host ''
    Write-Host "==== $title ===="
    & $body
    if ($LASTEXITCODE -ne 0) { $script:fails += $title }
}

# 单元 harness 都链 agent_storage.lib 等**预编译静态库**，改了 storage 源码后必须先重建这些库。
# 🔴 只重建 agent_storage 不够：product/model 层是另外 4 个库（storage_model_project /
#    storage_model_bridge / storage_product_project / storage_product_bridge），
#    不重建 ⇒ 单元测试链的是旧库 ⇒ 改了代码测试照样全绿（假绿）。
function RebuildStorage() {
    & cmake --build (Join-Path $Root 'build\release\cmake') --config Release --target `
        agent_storage storage_model_project storage_model_bridge storage_product_project storage_product_bridge -- -m
}
$l1Needed = $true
# 🔴 -Changed 模式下：只有**改了 C++/存储层**才跑 L1（前端/文档类改动跑 L1 是纯浪费 ——
#    实测 L1 = 260 秒，主体是 20 个 storage target 的重编译）。
if ($Changed) {
    $selArgs = @('--changed')
    if ($Files) { $selArgs += @('--files', $Files) }
    $map = & $py (Join-Path $root 'test\scripts\test_domains.py') @selArgs | ConvertFrom-Json
    $l1Needed = [bool]$map.l1_needed
    if (-not $l1Needed) {
        Write-Host ''
        Write-Host '==== L1 跳过（本次改动不涉及 C++/存储层）===='
    }
}
if ($l1Needed) {
Step 'L1-00 audit_test_targets.py（每个测试目标都接进了一键入口：防「改了功能、测试没跟上」的死测试）' {
    & $py test/scripts/audit_test_targets.py
}
Step 'L1-a section_parse_test + round_event_test（协议块解析核心 / chunk→事件映射·幽灵 RoundStart 回归）' {
    & $py tmp/p1_build.py --src test/scripts/section_parse --build-dir build/section_parse_test `
        --log-dir test/scripts/section_parse/_logs --no-c-compiler --targets section_parse_test
    if ($LASTEXITCODE -eq 0) { & (Join-Path $root 'build\section_parse_test\Release\section_parse_test.exe') }
    & $py tmp/p1_build.py --src test/scripts/round_event --build-dir build/round_event_test `
        --log-dir test/scripts/round_event/_logs --no-c-compiler --targets round_event_test
    if ($LASTEXITCODE -eq 0) { & (Join-Path $root 'build\round_event_test\Release\round_event_test.exe') }
    & $py tmp/p1_build.py --src test/scripts/changelist --build-dir build/changelist_test `
        --log-dir test/scripts/changelist/_logs --no-c-compiler --targets changelist_test
    if ($LASTEXITCODE -eq 0) { & (Join-Path $root 'build\changelist_test\Release\changelist_test.exe') }
}
    Step 'L1-a1b protocol_tag_filter_test（协议标签流式过滤：跨 chunk 安全的标签剥除）' {
        & $py tmp/p1_build.py --src test/scripts/section_parse --build-dir build/section_parse_test `
            --log-dir test/scripts/section_parse/_logs --no-c-compiler --targets protocol_tag_filter_test
        if ($LASTEXITCODE -eq 0) { & (Join-Path $root 'build\section_parse_test\Release\protocol_tag_filter_test.exe') }
    }
Step 'L1-a2 tool_envelope_test（工具结果信封：两形态 / 参数脱敏 / 头尾截断 / 失败 hint / 正文转义）' {
    & $py tmp/p1_build.py --src test/scripts/tool_envelope --build-dir build/tool_envelope_test `
        --log-dir test/scripts/tool_envelope/_logs --no-c-compiler --targets tool_envelope_test
    if ($LASTEXITCODE -eq 0) { & (Join-Path $root 'build\tool_envelope_test\Release\tool_envelope_test.exe') }
}
Step 'L1-a3 compress_test（上下文压缩：按轮分块 / 摘要替代整轮 / 旧摘要与新轮一起再压 / 用户消息不压 / 阈值判定）' {
    & $py tmp/p1_build.py --src test/scripts/compress --build-dir build/compress_test `
        --log-dir test/scripts/compress/_logs --no-c-compiler --targets compress_test
    if ($LASTEXITCODE -eq 0) { & (Join-Path $root 'build\compress_test\Release\compress_test.exe') }
}
Step 'L1-a3a tab_state_test（内置浏览器 tab 生命周期状态机：关掉「还在创建」的 tab 不提前删条目 / 同一 id 复用时上一代回调必须销毁）' {
    & $py tmp/p1_build.py --src test/scripts/web_browser_tabs --build-dir build/web_browser_tabs_test `
        --log-dir test/scripts/web_browser_tabs/_logs --no-c-compiler --targets tab_state_test
    if ($LASTEXITCODE -eq 0) { & (Join-Path $root 'build\web_browser_tabs_test\Release\tab_state_test.exe') }
}
Step 'L1-a3b tool_arg_repair_test（工具参数回喂前校验/修复：服务端截断 arguments ⇒ 正文兜底 / 置空兜底 / 同名序号对号 / 剥除非法 tool_call / 格式类 400 分类）' {
    & $py tmp/p1_build.py --src test/scripts/agent --build-dir build/agent_test `
        --log-dir test/scripts/agent/_logs --no-c-compiler --targets tool_arg_repair_test
    if ($LASTEXITCODE -eq 0) { & (Join-Path $root 'build\agent_test\Release\tool_arg_repair_test.exe') }
}
    Step 'L1-a3c sub_agent_tools + sub_agent_history + sub_agent_registry + sub_agent_resume（子 Agent 工具/历史/注册表/重开准入）' {
        & $py tmp/p1_build.py --src test/scripts/agent --build-dir build/agent_test `
            --log-dir test/scripts/agent/_logs --no-c-compiler --targets sub_agent_tools_test,sub_agent_history_test,sub_agent_registry_test,sub_agent_resume_test
        if ($LASTEXITCODE -eq 0) {
            foreach ($t in @('sub_agent_tools_test','sub_agent_history_test','sub_agent_registry_test','sub_agent_resume_test')) {
                & (Join-Path $root "build\agent_test\Release\$t.exe")
                if ($LASTEXITCODE -ne 0) { $global:LASTEXITCODE = 1 }
            }
        }
    }
    Step 'L1-a3d sub_agent_tool_args + sub_agent_tool_outputs + sub_agent_tool_defs（子 Agent 工具入参/出参/定义）' {
        & $py tmp/p1_build.py --src test/scripts/agent --build-dir build/agent_test `
            --log-dir test/scripts/agent/_logs --no-c-compiler --targets sub_agent_tool_args_test,sub_agent_tool_outputs_test,sub_agent_tool_defs_test
        if ($LASTEXITCODE -eq 0) {
            foreach ($t in @('sub_agent_tool_args_test','sub_agent_tool_outputs_test','sub_agent_tool_defs_test')) {
                & (Join-Path $root "build\agent_test\Release\$t.exe")
                if ($LASTEXITCODE -ne 0) { $global:LASTEXITCODE = 1 }
            }
        }
    }
Step 'L1-a4 verify_compress.py（上下文压缩端到端：mock LLM + 真 agent_cli ⇒ 压缩真触发 / 被压的轮整轮消失 / 当前需求仍在请求里 / compressed_ctx 落库 / 压缩事件发出）' {
    & $py test/scripts/verify_compress.py
}
Step 'L1-a5 uipc_emit_test（事件发射器按 sid 分槽：清掉 A 的槽不影响 B ⇒ 并发会话不互掐、finish 不丢）' {
    & $py tmp/p1_build.py --src test/scripts/uipc_emit --build-dir build/uipc_emit_test `
        --log-dir test/scripts/uipc_emit/_logs --no-c-compiler --targets uipc_emit_test
    if ($LASTEXITCODE -eq 0) { & (Join-Path $root 'build\uipc_emit_test\Release\uipc_emit_test.exe') }
}
Step 'L1-a6 subagent_link_test（子 Agent 与父调度调用的关联：查询类工具出参也带 subid 不得被认领 + 真库写入读回 + 真机数据快照不变量）' {
    & $py tmp/p1_build.py --src test/scripts/subagent_link --build-dir build/subagent_link_test `
        --log-dir test/scripts/subagent_link/_logs --no-c-compiler --targets subagent_link_test
    if ($LASTEXITCODE -eq 0) { & (Join-Path $root 'build\subagent_link_test\Release\subagent_link_test.exe') }
}
Step 'L1-a6c subagent_link_fallback_test（父调度调用还在跑（出参空）时按创建时序认领父调用：刷新后子 Agent 不丢）' {
    & $py tmp/p1_build.py --src test/scripts/subagent_link --build-dir build/subagent_link_test `
        --log-dir test/scripts/subagent_link/_logs --no-c-compiler --targets subagent_link_fallback_test
    if ($LASTEXITCODE -eq 0) { & (Join-Path $root 'build\subagent_link_test\Release\subagent_link_fallback_test.exe') }
}
Step 'L1-a6d subagent_link_resume_test（重开路径的父子关联：新子 Agent 挂重开卡，被重开的旧的仍挂原卡）' {
    & $py tmp/p1_build.py --src test/scripts/subagent_link --build-dir build/subagent_link_test `
        --log-dir test/scripts/subagent_link/_logs --no-c-compiler --targets subagent_link_resume_test
    if ($LASTEXITCODE -eq 0) { & (Join-Path $root 'build\subagent_link_test\Release\subagent_link_resume_test.exe') }
}
Step 'L1-a6a sub_agent_sink_test（子 Agent 实时流路由表：RAII 守卫必摘登记 / 旧轮析构不抢新一轮的登记）' {
    & $py tmp/p1_build.py --src test/scripts/sub_agent_sink --build-dir build/sub_agent_sink_test `
        --log-dir test/scripts/sub_agent_sink/_logs --no-c-compiler --targets sub_agent_sink_test
    if ($LASTEXITCODE -eq 0) { & (Join-Path $root 'build\sub_agent_sink_test\Release\sub_agent_sink_test.exe') }
}
Step 'L1-a6b sub_agent_tracker_test（会话级文件改动收集器：取走即释放条目 / 显式释放幂等 / 取走后重用不残留）' {
    & $py tmp/p1_build.py --src test/scripts/sub_agent_tracker --build-dir build/sub_agent_tracker_test `
        --log-dir test/scripts/sub_agent_tracker/_logs --no-c-compiler --targets sub_agent_tracker_test
    if ($LASTEXITCODE -eq 0) { & (Join-Path $root 'build\sub_agent_tracker_test\Release\sub_agent_tracker_test.exe') }
}
Step 'L1-b storage 套件（新 storage 21 个 target：bootstrap / 落库 / 历史 / midware 桥接）' {
    RebuildStorage
    if ($LASTEXITCODE -eq 0) {
        & $py tmp/p1_build.py --src test/scripts/storage --build-dir build/storage_test `
            --log-dir test/scripts/storage/_logs --no-c-compiler `
            --targets event_sink_test,event_to_store_yaml_test,bootstrap_test,config_provider_test,ddl_full_run_test,register_full_test,project_full_test,project_table_store_test,history_loader_test,session_lifecycle_test,round_persister_test,round_persister_with_subid_test,round_subid_test,round_key_space_test,midware_api_test,midware_api_full_test,midware_project_full_test,db_manager_concurrent_test,db_degrade_log_test,error_detail_test,message_get_fields_test,message_queue_test,subagent_schema_test,agentlist_test,schema_rename_migration_test,agentlist_migrate_test,toolcall_subid_test,round_subid_isolation_test
    }
    if ($LASTEXITCODE -eq 0) {
        # 部分 target 按 cwd = exe 目录读 event_to_store.yaml
        Push-Location (Join-Path $root 'build\storage_test\Release')
        foreach ($t in @('event_sink_test','event_to_store_yaml_test','bootstrap_test','config_provider_test','ddl_full_run_test','register_full_test','project_full_test','project_table_store_test','history_loader_test','session_lifecycle_test','round_persister_test','round_persister_with_subid_test','round_subid_test','round_key_space_test','midware_api_test','midware_api_full_test','midware_project_full_test','db_manager_concurrent_test','db_degrade_log_test','error_detail_test','message_get_fields_test','message_queue_test','subagent_schema_test','agentlist_test','schema_rename_migration_test','agentlist_migrate_test','toolcall_subid_test','round_subid_isolation_test')) {
            & (Join-Path $root "build\storage_test\Release\$t.exe")
            if ($LASTEXITCODE -ne 0) { $global:LASTEXITCODE = 1 }
        }
        Pop-Location
    }
}
Step 'L1-b2 midware_store（存储适配层：会话级联真删 / 落库 / 翻页 / sweep 统计）' {
    & $py tmp/p1_build.py --src test/scripts/midware_store --build-dir build/midware_store_test `
        --log-dir test/scripts/midware_store/_logs --no-c-compiler --targets midware_store_test
    if ($LASTEXITCODE -eq 0) { & (Join-Path $root 'build\midware_store_test\Release\midware_store_test.exe') }
}
Step 'L1-c2 ws_frame + ws_stream（WS 帧编解码/握手/信封 + per-sid 环形缓冲：断线续传的底座）' {
    & $py tmp/p1_build.py --src test/scripts/ws_frame --build-dir build/ws_frame_test `
        --log-dir test/scripts/ws_frame/_logs --no-c-compiler --targets ws_frame_test
    if ($LASTEXITCODE -eq 0) { & (Join-Path $root 'build\ws_frame_test\Release\ws_frame_test.exe') }
    & $py tmp/p1_build.py --src test/scripts/ws_stream --build-dir build/ws_stream_test `
        --log-dir test/scripts/ws_stream/_logs --no-c-compiler --targets ws_stream_test
    if ($LASTEXITCODE -eq 0) { & (Join-Path $root 'build\ws_stream_test\Release\ws_stream_test.exe') }
}
Step 'L1-c3 ws_proto（WS 通道真实 socket 协议：握手/订阅/seq/续传/gap/退订/心跳/关闭）' {
    & $py tmp/p1_build.py --src test/scripts/ws_proto --build-dir build/ws_proto_test `
        --log-dir test/scripts/ws_proto/_logs --no-c-compiler --targets ws_proto_test
    if ($LASTEXITCODE -eq 0) { & (Join-Path $root 'build\ws_proto_test\Release\ws_proto_test.exe') }
}
Step 'L1-d text_trunc + p0_log（UTF-8 截断内核 / Log 有界格式化）' {
    & $py tmp/p1_build.py --src test/scripts/text_trunc --build-dir build/text_trunc_test `
        --log-dir test/scripts/text_trunc/_logs --no-c-compiler --targets text_trunc_test
    if ($LASTEXITCODE -eq 0) { & (Join-Path $root 'build\text_trunc_test\Release\text_trunc_test.exe') }
    & $py tmp/p1_build.py --src test/scripts/p0_log --build-dir build/p0_log_test `
        --log-dir test/scripts/p0_log/_logs --no-c-compiler --targets p0_log_test
    if ($LASTEXITCODE -eq 0) { & (Join-Path $root 'build\p0_log_test\Release\p0_log_test.exe') }
}
Step 'L1-d2 yaml_edit_test（yaml 定点改写内核：只改指定键的块正文 / 注释与其它键原样保留 / 与 yaml_mini 同口径）' {
    & $py tmp/p1_build.py --src test/scripts/yaml_edit --build-dir build/yaml_edit_test `
        --log-dir test/scripts/yaml_edit/_logs --no-c-compiler --targets yaml_edit_test
    if ($LASTEXITCODE -eq 0) { & (Join-Path $root 'build\yaml_edit_test\Release\yaml_edit_test.exe') }
}
    Step 'L1-d2b yaml_mini_test（yaml 解析器：列表项缩进错位时不丢数据 + 不吞后续文档 + 报诊断）' {
        & $py tmp/p1_build.py --src test/scripts/yaml_mini --build-dir build/yaml_mini_test `
            --log-dir test/scripts/yaml_mini/_logs --no-c-compiler --targets yaml_mini_test
        if ($LASTEXITCODE -eq 0) { & (Join-Path $root 'build\yaml_mini_test\Release\yaml_mini_test.exe') }
    }
Step 'L1-d3 compress_hot_reload_test（改完 compress.yaml 立刻生效：定点改写 + 注册表重载 + 不动其它参数）' {
    & $py tmp/p1_build.py --src test/scripts/compress_hot_reload --build-dir build/compress_hot_reload_test `
        --log-dir test/scripts/compress_hot_reload/_logs --no-c-compiler --targets compress_hot_reload_test
    if ($LASTEXITCODE -eq 0) { & (Join-Path $root 'build\compress_hot_reload_test\Release\compress_hot_reload_test.exe') }
}
Step 'L1-d4 download_test（全局下载系统：多线程分片 + 断点续传 + 暂停 + download.db 落库与垃圾箱）' {
    & $py tmp/p1_build.py --src test/scripts/download --build-dir build/download_test `
        --log-dir test/scripts/download/_logs --no-c-compiler --targets download_test
    if ($LASTEXITCODE -eq 0) { & (Join-Path $root 'build\download_test\Release\download_test.exe') }
}
Step 'L1-d5 runtime_test（语言与版本：catalog 解析 + 激活态 + 版本合并 + 启用删除清理 + 解压落盘 + 安装入队）' {
    & $py tmp/p1_build.py --src test/scripts/runtime --build-dir build/runtime_test `
        --log-dir test/scripts/runtime/_logs --no-c-compiler --targets runtime_test
    if ($LASTEXITCODE -eq 0) { & (Join-Path $root 'build\runtime_test\Release\runtime_test.exe') }
}
Step 'L1-d6 skill_test（Skill 宿主：技能索引 + frontmatter 解析 + skill 工具 + {skills_block} 渲染）' {
    & $py tmp/p1_build.py --src test/scripts/skill --build-dir build/skill_test `
        --log-dir test/scripts/skill/_logs --no-c-compiler --targets skill_test
    if ($LASTEXITCODE -eq 0) { & (Join-Path $root 'build\skill_test\Release\skill_test.exe') }
}
Step 'L1-e proc_tools（内置子程序工具 + shell 退出码语义）' {
    & $py tmp/p1_build.py --src test/scripts/proc_tools --build-dir build/proc_tools_test `
        --log-dir test/scripts/proc_tools/_logs --no-c-compiler --targets proc_tools_test
    if ($LASTEXITCODE -eq 0) {
        Push-Location (Join-Path $root 'build\proc_tools_test\Release')
        & (Join-Path $root 'build\proc_tools_test\Release\proc_tools_test.exe')
        Pop-Location
    }
}
Step 'L1-f tool_diff（逐行 diff 内核 + 工具说明强制策略）' {
    & $py tmp/p1_build.py --src test/scripts/tool_diff --build-dir build/tool_diff_test `
        --log-dir test/scripts/tool_diff/_logs --no-c-compiler --targets tool_diff_test
    if ($LASTEXITCODE -eq 0) {
        & (Join-Path $root 'build\tool_diff_test\Release\tool_diff_test.exe')
    }
}
Step 'L1-f2 tool_text_test（正文协议文本 → 工具调用：XML/JSON 两种形态的解析口径）' {
    & $py tmp/p1_build.py --src test/scripts/tool_text --build-dir build/tool_text_test `
        --log-dir test/scripts/tool_text/_logs --no-c-compiler --targets tool_text_test
    if ($LASTEXITCODE -eq 0) {
        & (Join-Path $root 'build\tool_text_test\Release\tool_text_test.exe')
    }
}
Step 'L1-f3 teardown_order_test（静态析构顺序回归：Infra/Agent 退出期不得二次释放）' {
    & $py tmp/p1_build.py --src test/scripts/teardown_order --build-dir build/teardown_order_test `
        --log-dir test/scripts/teardown_order/_logs --no-c-compiler --targets teardown_order_test
    if ($LASTEXITCODE -eq 0) {
        & (Join-Path $root 'build\teardown_order_test\Release\teardown_order_test.exe')
    }
}
Step 'L1-g grep_tools（内置内容检索工具 grep_search + 引擎 DLL）' {
    & $py tmp/p1_build.py --src test/scripts/grep_tools --build-dir build/grep_tools_test `
        --log-dir test/scripts/grep_tools/_logs --no-c-compiler --targets grep_tools_test
    if ($LASTEXITCODE -eq 0) {
        & (Join-Path $root 'build\grep_tools_test\Release\grep_tools_test.exe')
    }
}
Step 'L1-g tool_args（工具参数归一：入口统一把「数字字符串」按 schema 转成数字）' {
    & $py tmp/p1_build.py --src test/scripts/tool_args --build-dir build/tool_args_test `
        --log-dir test/scripts/tool_args/_logs --no-c-compiler --targets tool_args_test
    if ($LASTEXITCODE -eq 0) {
        & (Join-Path $root 'build\tool_args_test\Release\tool_args_test.exe')
    }
}
# 🔴 工具层三个闸门（表驱动；target = 目录名 + _test；各闸门验什么见 scripts/test_memoc.md）。
foreach ($bt in @('builtin_tools', 'file_edit', 'text_replace')) {
    $t = "$($bt)_test"
    Step "L1-i $bt" {
        & $py tmp/p1_build.py --src "test/scripts/$bt" --build-dir "build/$t" `
            --log-dir "test/scripts/$bt/_logs" --no-c-compiler --targets $t
        if ($LASTEXITCODE -eq 0) {
            & (Join-Path $root "build\$t\Release\$t.exe")
        }
    }
}
Step 'L1-g2 llm_error_classify（LLM 错误分类与重试判据：本地配置类不重试）' {
    & $py tmp/p1_build.py --src test/scripts/agent --build-dir build/agent_test `
        --log-dir test/scripts/agent/_logs --no-c-compiler --targets llm_error_classify_test
    if ($LASTEXITCODE -eq 0) {
        & (Join-Path $root 'build\agent_test\Release\llm_error_classify_test.exe')
    }
}
Step 'L1-e2 thread_guard（后台线程防崩护栏：线程体抛异常不逃出线程 ⇒ 进程不崩）' {
    & $py tmp/p1_build.py --src test/scripts/thread_guard --build-dir build/thread_guard_test `
        --log-dir test/scripts/thread_guard/_logs --no-c-compiler --targets thread_guard_test
    if ($LASTEXITCODE -eq 0) {
        & (Join-Path $root 'build\thread_guard_test\Release\thread_guard_test.exe')
    }
}
Step 'L1-g3 error_oplog（agent 错误统一入 oplogs：原因分类 + 中断标记 + 定位 ID）' {
    & $py tmp/p1_build.py --src test/scripts/agent --build-dir build/agent_test `
        --log-dir test/scripts/agent/_logs --no-c-compiler --targets error_oplog_test
    if ($LASTEXITCODE -eq 0) {
        & (Join-Path $root 'build\agent_test\Release\error_oplog_test.exe')
    }
}
Step 'L1-h web_tools（内置网络工具 web_search：schema/URL 组装/rss·json·html 解析/SSRF 拦截）' {
    & $py tmp/p1_build.py --src test/scripts/web_tools --build-dir build/web_tools_test `
        --log-dir test/scripts/web_tools/_logs --no-c-compiler --targets web_tools_test
    if ($LASTEXITCODE -eq 0) {
        & (Join-Path $root 'build\web_tools_test\Release\web_tools_test.exe')
    }
}
}
Write-Host ''
if ($fails.Count -eq 0) { Write-Host '== L1 层：全部 PASS =='; exit 0 }
Write-Host "== L1 层：FAIL $($fails.Count) 项 =="
$fails | ForEach-Object { Write-Host "  - $_" }
exit $fails.Count
