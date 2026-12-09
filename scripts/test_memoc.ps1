# scripts/test_memoc.ps1 —— memoc 项目通用「一键测试」（四层递进：交付 → 单元 → 模拟 → 真实）
# ---------------------------------------------------------------------------
# 口径：ovms 分层（单元 → 模拟 → 真实），逐条打印 "PASS <name>" / "FAIL <name>"，末行汇总。
# 退出码 = 失败项数（0 = 全绿）。
#
# 🔴 **每层的测试清单在配套文档 scripts/test_memoc.md**（本文件只留驱动逻辑）。
#    拆开的原因：本文件加完新闸门后顶过 30KB 单文件红线（AGENTS.md 三·代码规则）；
#    清单是「说明」不是「代码」⇒ 归文档，驱动留在脚本（与 build.ps1 ↔ build.md 同一套做法）。
#
# 用法：
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\test_memoc.ps1           # L0 + L1 + L2 + L3-a
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\test_memoc.ps1 -Live     # 全跑（含真 LLM）
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\test_memoc.ps1 -Only L1  # 只跑某层（L0/L1/L2/L3）
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\test_memoc.ps1 -Changed # 只跑「本次改动受影响」的测试
param(
    [switch]$Live,
    [switch]$Changed,
    [ValidateSet('', 'L0', 'L1', 'L2', 'L3')][string]$Only = '',
    [string]$Files = ''
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
Set-Location $root
$py = 'C:/Users/yaoli/.workbuddy/binaries/python/versions/3.13.12/python.exe'

$fails = @()
function Step([string]$title, [scriptblock]$body) {
    Write-Host ''
    Write-Host "==== $title ===="
    & $body
    if ($LASTEXITCODE -ne 0) { $script:fails += $title }
}
function Want([string]$layer) { return ($Only -eq '' -or $Only -eq $layer) }
# 目录里最新文件的 mtime（用于交付新鲜度比对）
function Newest([string]$dir) {
    (Get-ChildItem $dir -Recurse -File | Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1).LastWriteTimeUtc
}
# 单元 harness 都链 agent_storage.lib 等**预编译静态库**，改了 storage 源码后必须先重建这些库。
# 🔴 只重建 agent_storage 不够：product/model 层是另外 4 个库（storage_model_project /
#    storage_model_bridge / storage_product_project / storage_product_bridge），
#    不重建 ⇒ 单元测试链的是旧库 ⇒ 改了代码测试照样全绿（假绿）。
function RebuildStorage() {
    & cmake --build (Join-Path $root 'build\release\cmake') --config Release --target `
        agent_storage storage_model_project storage_model_bridge storage_product_project storage_product_bridge -- -m
}

# ---- L0 交付新鲜度（CEF 只认 build/release/dist；C++ 改动必重建）----
if (Want 'L0') {
    Step 'L0-a 交付目录最新（build/release/dist 不旧于 webui/dist）' {
        $src = Join-Path $root 'webui\dist'
        $out = Join-Path $root 'build\release\dist'
        if (-not (Test-Path (Join-Path $out 'index.html'))) {
            Write-Host "FAIL  交付目录缺失：$out\index.html（先跑 scripts\build.ps1 全量构建）"
            $global:LASTEXITCODE = 1
            return
        }
        $s = Newest $src
        $o = Newest $out
        Write-Host ("  源 webui/dist 最新 = {0}" -f $s.ToString('u'))
        Write-Host ("  交付 build/release/dist 最新 = {0}" -f $o.ToString('u'))
        if ($o -lt $s) {
            Write-Host 'FAIL  交付目录落后于源（前端改了但没同步交付 → 界面会「看起来没实现」）'
            $global:LASTEXITCODE = 1
        } else {
            Write-Host 'PASS  交付目录不旧于源'
            $global:LASTEXITCODE = 0
        }
    }
    Step 'L0-b C++ 已重建（问构建系统：这个 exe 是不是当次的）' {
        # 🔴 判据不能用「exe 的 mtime vs 整个 src 最新的 mtime」，两个坑：
        #    ① exe 的 mtime = **最后一次真实链接**的时刻（MSBuild 判定 up-to-date 时不重链 ⇒
        #      时间戳不动）—— scripts/build.md 已写明「单看时间戳会误判成没编译/还是旧的」；
        #    ② src/apps/agent_cli*.cpp 只进 agent_cli.exe、**不进** memoc.exe ⇒
        #      改 apps 却报「memoc 没重建」是误报；而真没重建时也会被一起忽略 ⇒ 闸门失灵。
        #    正解 = **问构建系统**：让 MSBuild 自己判 up-to-date（依赖图它最清楚，含头文件）。
        #    up-to-date ⇒ 不重链 ⇒ exe mtime 不变 ⇒ PASS；
        #    真旧 ⇒ 重链 ⇒ mtime 变 ⇒ 报 FAIL（本次已重建，交付目录那份还需重新部署）。
        $bad = 0
        foreach ($t in @('memoc', 'agent_cli', 'ag')) {
            $exe = Join-Path $root "build\release\cmake\Release\$t.exe"
            if (-not (Test-Path $exe)) { Write-Host "  skip $t（该配置没编过）"; continue }
            $before = (Get-Item $exe).LastWriteTimeUtc
            & cmake --build (Join-Path $root 'build\release\cmake') --config Release --target $t -- -m | Out-Null
            $rc = $LASTEXITCODE
            if ($rc -ne 0) {
                Write-Host "FAIL  $t.exe 构建失败（rc=$rc）"
                $bad++
                continue
            }
            $after = (Get-Item $exe).LastWriteTimeUtc
            if ($after -ne $before) {
                Write-Host "FAIL  $t.exe 之前是旧的（本次已重建）⇒ 交付目录那份也是旧的，跑 scripts\build.ps1 重新部署"
                $bad++
            } else {
                Write-Host "PASS  $t.exe 是当次的（构建系统判定 up-to-date）"
            }
        }
        if ($bad -gt 0) { $global:LASTEXITCODE = 1 } else { $global:LASTEXITCODE = 0 }
    }
    Step 'L0-c 交付 exe == cmake 产物（防「编译了但没部署出去」）' {
        # 🔴 L0-b 只判「cmake 产物是不是当次的」—— 查不出「cmake 编出来了、但交付目录里还是旧文件」
        #    （部署复制被占用/路径写错时，build 脚本曾一律报 [ok] 交付 ⇒ 看不出来）。
        #    这里逐配置比对交付 exe 与 cmake 产物的 SHA256。
        $bad = 0
        foreach ($pair in @(@('release', 'Release'), @('debug', 'Debug'))) {
            $cfg = $pair[0]; $cc = $pair[1]
            $src = Join-Path $root "build\$cfg\cmake\$cc\memoc.exe"
            $dst = Join-Path $root "build\$cfg\memoc.exe"
            if (-not (Test-Path $src)) { Write-Host "  skip $cfg（该配置没编过）"; continue }
            if (-not (Test-Path $dst)) {
                Write-Host "FAIL  $cfg：交付 exe 不存在（$dst）"
                $bad++
                continue
            }
            $a = (Get-FileHash $src -Algorithm SHA256).Hash
            $b = (Get-FileHash $dst -Algorithm SHA256).Hash
            if ($a -ne $b) {
                Write-Host "FAIL  $cfg：交付 exe 与 cmake 产物不一致（交付=$($b.Substring(0,12)) 产物=$($a.Substring(0,12))）"
                $bad++
            } else {
                Write-Host "PASS  $cfg：交付 exe == cmake 产物（$($a.Substring(0,12))）"
            }
        }
        if ($bad -gt 0) { $global:LASTEXITCODE = 1 } else { $global:LASTEXITCODE = 0 }
    }
    Step 'L0-d 运行时内置种子部署幂等（交付目录已有同一份源解出来的内容 ⇒ 跳过解压/复制）' {
        # 🔴 判据在 scripts\runtime_seed.ps1 里（源指纹 + 载荷完整性），本步是它的回归闸门：
        #    源变了必须重落地、标记丢了/载荷缺了必须重落地、源没变必须跳过（不删目录）。
        & (Join-Path $PSHOME 'powershell.exe') -NoProfile -ExecutionPolicy Bypass -File (Join-Path $root 'test\scripts\seed_deploy_test.ps1')
        if ($LASTEXITCODE -ne 0) { $global:LASTEXITCODE = 1 } else { $global:LASTEXITCODE = 0 }
    }
}

# 各层子脚本的统一参数（🔴 哈希表 splat：按名字传；数组 splat 会把 '-Live' 当成值传错位）。
$layerParams = @{
    Changed = [bool]$Changed
    Root    = $root
    Py      = $py
}
if ($Files) { $layerParams['Files'] = $Files }

# ---- L1 单元（C++）----
# 🔴 清单已拆到 scripts/test_memoc_l1.ps1：拆之前本文件加完新闸门就顶破 30KB 单文件红线
#    （AGENTS.md 三·代码规则）⇒ 驱动逻辑与清单分文件（与 L3 同一套做法）。
if (Want 'L1') {
    & (Join-Path $PSScriptRoot 'test_memoc_l1.ps1') @layerParams
    $l1f = $LASTEXITCODE
    for ($i = 0; $i -lt $l1f; $i++) { $script:fails += "L1 层失败项 #$($i + 1)" }
}

# ---- L2 模拟（前端）----
# 🔴 清单已拆到 scripts/test_memoc_l2.ps1：拆之前本文件加完新闸门就顶破 30KB 单文件红线
#    （AGENTS.md 三·代码规则）⇒ 驱动逻辑与清单分文件（与 L3 同一套做法）。
if (Want 'L2') {
    & (Join-Path $PSScriptRoot 'test_memoc_l2.ps1') @layerParams
    $l2f = $LASTEXITCODE
    for ($i = 0; $i -lt $l2f; $i++) { $script:fails += "L2 层失败项 #$($i + 1)" }
}


# ---- L3 真实（隔离沙箱 / 真 LLM）----
# 🔴 L3 清单已拆到 scripts/test_memoc_l3.ps1：拆之前本文件 29.7KB，加完新闸门就顶破 30KB 单文件红线
#    （AGENTS.md 三·代码规则）⇒ 驱动逻辑与清单分文件（与 build.ps1 ↔ build.md 同一套做法）。
if (Want 'L3') {
    # 🔴 **必须用哈希表 splat，不能用数组 splat**。
    #    数组 splat 是**按位置**传参：'-Live' / '-Only' 这种带横线的字符串
    #    **不会被当成参数名**，而是直接当成下一个位置参数的值 ⇒
    #    实测 $Root 收到 'L3' ⇒ 报 "Set-Location: Cannot find path 'D:\ai\ai\memoc\L3'"。
    #    哈希表 splat 才是按名字传（探针实测：数组 → Root='L3'；哈希表 → Root='D:\ai\ai\memoc'）。
    #    switch 传 $false 是安全的（探针实测 Live=False / Changed=False 绑定正确）。
    $l3Params = @{
        Live    = [bool]$Live
        Changed = [bool]$Changed
        Root    = $root
        Py      = $py
    }
    # 只在 $Only 非空时才带它（带空串会让 L3 侧的「只跑 L3」判定失真）。
    if ($Only) { $l3Params['Only'] = $Only }
    if ($Files) { $l3Params['Files'] = $Files }
    & (Join-Path $PSScriptRoot 'test_memoc_l3.ps1') @l3Params
    $l3f = $LASTEXITCODE
    for ($i = 0; $i -lt $l3f; $i++) { $script:fails += "L3 真实层失败项 #$($i + 1)" }
}

Write-Host ''
if ($fails.Count -eq 0) { Write-Host '== memoc 一键汇总：全部 PASS =='; exit 0 }
Write-Host "== memoc 一键汇总：FAIL $($fails.Count) 项 =="
$fails | ForEach-Object { Write-Host "  - $_" }
exit $fails.Count