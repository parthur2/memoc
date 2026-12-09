# scripts/test_memoc_l2.ps1 —— L2「模拟」层的驱动。
# 由 scripts/test_memoc.ps1 调用（-Only L2 走这里），也可单独跑。
# 🔴 为什么拆出来：test_memoc.ps1 加完新闸门后顶破 30KB 单文件红线（AGENTS.md 三·代码规则）
#    ⇒ L2 清单独立成文件（与 L3 层 scripts/test_memoc_l3.ps1 同一套做法）。
#
# 用法：
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\test_memoc_l2.ps1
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
# 🔴 **L2 清单在 test/scripts/test_domains.py**（机器可读的唯一真源）：
#    加测试 = 在真源加一行；本段只做「读表 + 筛选 + 跑」，不写任何「哪个测试归哪个域」的分支。
#    e2e 项：node <file>；selftest 项：esbuild 打包 → node 跑。
#    🔴 jsx 转换：项目里只有 main.jsx import React，jsx 文件都不 import React
#    ⇒ 打包 jsx 必须加 --jsx=automatic，否则运行期 React is not defined；
#    --packages=external：react-dom/server 的 node 版要 require('stream')，
#    ESM bundle 里 require 不了 ⇒ node_modules 依赖交给 Node 原生加载。
$l2Items = @()
$l2Json = & $py (Join-Path $root 'test\scripts\test_domains.py') --l2-items
if ($LASTEXITCODE -ne 0) {
    Write-Host 'FAIL  读 L2 清单失败（test_domains.py --l2-items）⇒ 不知道该跑什么，退出'
    $script:fails += 'L2 清单读取失败'
} else {
    # 🔴 `@(管线)` 会**嵌套**（ConvertFrom-Json 把整个 JSON 数组当一个对象吐出来，
    #    @() 再把它包成单元素数组 ⇒ $it.file 变成「全部 25 个文件名」的数组）。
    #    正解：先让 ConvertFrom-Json 自己吐数组，再 @($已解析变量) —— 那是平的。
    $l2Parsed = $l2Json | ConvertFrom-Json
    $l2Items = @($l2Parsed)
}
# 筛选（-Changed 时按受影响域选；其余全跑）。
$l2Sel = $null
if ($Changed) {
    $selArgs = @('--changed')
    if ($Files) { $selArgs += @('--files', $Files) }
    $map = & $py (Join-Path $root 'test\scripts\test_domains.py') @selArgs | ConvertFrom-Json
    if ($LASTEXITCODE -ne 0) { $l2Sel = $null } else { $l2Sel = @($map.l2) }
}
foreach ($it in $l2Items) {
    # 🔴 用 `$null -ne $l2Sel` 而不是 `$l2Sel -and ...`：**空数组在 PowerShell 里是 falsy**
    #    ⇒ 「没有 L2 条目受影响」（比如只改了文档）会被当成「不筛选」⇒ 反而全跑 25 项。
    #    $l2Sel = $null = 读映射失败 ⇒ 退回全跑；$l2Sel = @() = 确实不受影响 ⇒ 跑 0 项。
    if ($null -ne $l2Sel -and ($l2Sel -notcontains $it.file)) { continue }
    Step "L2 webui/$($it.file)（$($it.desc)）" {
        Push-Location (Join-Path $root 'webui')
        try {
            if ($it.file -like 'selftest-*.mjs') {
                $out = 'tmp\' + ($it.file -replace '^selftest-', '' -replace '\.mjs$', '') + '_selftest.bundle.mjs'
                # 🔴 额外参数必须**逐个**传（数组展开）—— 合成一个字符串再传 ⇒
                #    esbuild 收到 "--jsx=automatic --packages=external" 这一个参数
                #    ⇒ 报 Invalid value "automatic --packages=external"。
                $argv = @($it.file, '--bundle', '--platform=node', '--format=esm')
                if ($it.jsx -eq 1) { $argv += @('--jsx=automatic', '--packages=external') }
                $argv += @('--outfile=' + $out)
                & .\node_modules\.bin\esbuild.cmd @argv
                if ($LASTEXITCODE -eq 0) { & node $out }
            } else {
                & node $it.file
            }
        } finally { Pop-Location }
    }
}
Step 'L2 test_domains.py --audit（清单完整性：漏登记的测试文件 = 死测试，改坏了没人知道）' {
    & $py (Join-Path $root 'test\scripts\test_domains.py') --audit
}
Step 'L2 verify_role_yaml_tools.py（角色 yaml 白名单：列表项缩进 / 工具名 / 工具数）' {
    & $py (Join-Path $root 'test\scripts\verify_role_yaml_tools.py')
}
Step 'L2 verify_agent_prompt_block.py（角色 yaml 的 prompt 块：顶层缩进不得回退 / 不得被截断 / {tools} 必须在 / 占位符都得被支持）' {
    & $py (Join-Path $root 'test\scripts\verify_agent_prompt_block.py')
}
Step 'L2 verify_webui_scope.py（前端源码自由变量自检：漏 import 编译期拦住）' {
    & $py (Join-Path $root 'test\scripts\verify_webui_scope.py')
}
Step 'L2 verify_webui_styles.py（样式层结构自检：孤儿分片 / @use 断链 / 30KB 红线）' {
    & $py (Join-Path $root 'test\scripts\verify_webui_styles.py')
}
Step 'L2 scan_30kb.py（30KB 单文件红线全量复扫：自研代码逐个量大小）' {
    & $py (Join-Path $root 'test\scripts\scan_30kb.py')
}
Step 'L2 scan_cpp_rules.py（AGENTS.md 三·代码规则：文件头≤3行 / 函数注释≤3行 / 函数体≤50行 / 行内注释；src + test/scripts 全量）' {
    & $py (Join-Path $root 'test\scripts\scan_cpp_rules.py')
}
Step 'L2 check_infra_boundary.py（分层依赖：product → internal → infra 单向；infra/internal 不得反向依赖 product）' {
    & $py (Join-Path $root 'scripts\check_infra_boundary.py')
}
Step 'L2 scan_func_len.py（AGENTS.md 三·3.2 函数总跨度<=50行：C++ + JS/TS 全仓，src/test/webui 三处都管）' {
    & $py (Join-Path $root 'test\scripts\scan_func_len.py')
}
Step 'L2 scan_func_len_selftest.py（闸门自身回归：函数形态识别无盲区，防闸门恒绿）' {
    & $py (Join-Path $root 'test\scripts\scan_func_len_selftest.py')
}
Step 'L2 scan_js_rules.py（AGENTS.md 三·代码规则前端侧：文件头≤3行 / 函数注释≤3行 / 行内注释；webui 全量）' {
    & $py (Join-Path $root 'test\scripts\scan_js_rules.py')
}
Step 'L2 scan_cpp_rules_selftest.py（C++ 规则闸门自身回归：R1/R2/R3/R4 检出无盲区，防闸门恒绿）' {
    & $py (Join-Path $root 'test\scripts\scan_cpp_rules_selftest.py')
}
Step 'L2 check_infra_boundary_selftest.py（边界闸门自证：越层必须报红，防闸门恒绿）' {
    & $py (Join-Path $root 'test\scripts\check_infra_boundary_selftest.py')
}
Step 'L2 scan_js_rules_selftest.py（前端规则闸门自身回归：R1/R2/R4 检出无盲区，防闸门恒绿）' {
    & $py (Join-Path $root 'test\scripts\scan_js_rules_selftest.py')
}
Step 'L2 scan_js_props_contract.py（前端 props 契约：app 解构名必须由生产者提供；禁 import 被解构遮蔽）' {
    & $py (Join-Path $root 'test\scripts\scan_js_props_contract.py')
}
Step 'L2 scan_js_props_contract_selftest.py（props 契约闸门自身回归：合成违规 + 事故写法必须报红）' {
    & $py (Join-Path $root 'test\scripts\scan_js_props_contract_selftest.py')
}
Step 'L2 verify_webui_boot.py（真机启动冒烟：React 挂载成功 + 骨架齐全 + 无未捕获异常，白屏当场报红）' {
    & $py (Join-Path $root 'test\scripts\verify_webui_boot.py')
    # rc=2 = INFRA_MISSING（没编 / 没部署）⇒ 跳过，不算失败；但要大声说出来。
    if ($LASTEXITCODE -eq 2) {
        Write-Host 'SKIP  前置缺失（build/release/memoc.exe 或 dist 不存在）—— 先跑 scripts\build.ps1'
        $global:LASTEXITCODE = 0
    }
}
Step 'L2 verify_webui_boot_selftest.py（启动冒烟闸门自身回归：白屏 / 未捕获异常 / 骨架缺件必须报红）' {
    & $py (Join-Path $root 'test\scripts\verify_webui_boot_selftest.py')
}
Step 'L2 verify_render_process_crash.py（真机渲染进程崩溃闸门：杀掉渲染进程 ⇒ 崩溃瞬间与原因必须落盘）' {
    & $py (Join-Path $root 'test\scripts\verify_render_process_crash.py')
    # rc=2 = INFRA_MISSING（没编 / 没部署）⇒ 跳过，不算失败；但要大声说出来。
    if ($LASTEXITCODE -eq 2) {
        Write-Host 'SKIP  前置缺失（build/release/memoc.exe 或 dist 不存在）—— 先跑 scripts\build.ps1'
        $global:LASTEXITCODE = 0
    }
}
Step 'L2 verify_render_process_crash_selftest.py（崩溃闸门自身回归：没回调 / 原因不对 / 看门狗瞎了必须报红）' {
    & $py (Join-Path $root 'test\scripts\verify_render_process_crash_selftest.py')
}
Step 'L2 verify_mem_guard.py（真机内存高水位 ⇒ 页面主动降级：压低降级线 ⇒ 看门狗推事件、页面收到并收起展开内容）' {
    & $py (Join-Path $root 'test\scripts\verify_mem_guard.py')
    # rc=2 = INFRA_MISSING（没编 / 没部署）⇒ 跳过，不算失败；但要大声说出来。
    if ($LASTEXITCODE -eq 2) {
        Write-Host 'SKIP  前置缺失（build/release/memoc.exe 或 dist 不存在）—— 先跑 scripts\build.ps1'
        $global:LASTEXITCODE = 0
    }
}
Step 'L2 verify_crash_dump.py（真机渲染进程真崩 ⇒ crashpad dump 真落盘：目录可观测 + 新增 .dmp + 体积达标）' {
    & $py (Join-Path $root 'test\scripts\verify_crash_dump.py')
    # rc=2 = INFRA_MISSING（没编 / 没部署）⇒ 跳过，不算失败；但要大声说出来。
    if ($LASTEXITCODE -eq 2) {
        Write-Host 'SKIP  前置缺失（build/release/memoc.exe 或 dist 不存在）—— 先跑 scripts\build.ps1'
        $global:LASTEXITCODE = 0
    }
}
Step 'L2 verify_thread_guard_coverage.py（静态契约：后台线程创建点必须受防崩护栏保护 ⇒ 异常不逃出线程、进程不崩）' {
    & $py (Join-Path $root 'test\scripts\verify_thread_guard_coverage.py')
}
Step 'L2 verify_thread_guard_coverage_selftest.py（线程护栏闸门自身回归：有线程无护栏必须抦下，无线程的清单项不判红）' {
    & $py (Join-Path $root 'test\scripts\verify_thread_guard_coverage_selftest.py')
}
Step 'L2 verify_handle_ownership.py（静态契约：句柄必须有归属人 —— CreateThread 的返回值不许丢弃 / TLS 握手失败时 socket 必须有人关）' {
    & $py (Join-Path $root 'test\scripts\verify_handle_ownership.py')
}
Step 'L2 verify_session_teardown.py（静态契约：per-session 状态必须「销毁即回收」—— 统一出口按层清三张进程级表）' {
    & $py (Join-Path $root 'test\scripts\verify_session_teardown.py')
}
Write-Host ''
if ($fails.Count -eq 0) { Write-Host '== L2 层：全部 PASS =='; exit 0 }
Write-Host "== L2 层：FAIL $($fails.Count) 项 =="
$fails | ForEach-Object { Write-Host "  - $_" }
exit $fails.Count
