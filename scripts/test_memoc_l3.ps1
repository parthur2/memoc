# scripts/test_memoc_l3.ps1 —— L3「真实」层（隔离沙箱 / 真 LLM 端到端）的驱动。
# 由 scripts/test_memoc.ps1 调用（-Only L3 / -Live / -Changed 都走这里），也可单独跑。
# 🔴 为什么拆出来：test_memoc.ps1 加完新闸门后顶破 30KB 单文件红线（AGENTS.md 三·代码规则）
#    ⇒ L3 清单独立成文件（与 build.ps1 ↔ build.md、test_memoc.ps1 ↔ test_memoc.md 同一套做法）。
#
# 🔴 **闸门清单不在本文件里**（在 test/scripts/test_domains.py，机器可读的唯一真源）：
#    加闸门 = 在真源加一行 ⇒ 不会出现「脚本改了、清单没跟上」。
#    筛选入口：-Gates 'a,b,c'（闸门名，逗号分隔）或 -Changed（按 git 改动自动选）。
#    域 ↔ 闸门的映射真源 = test/scripts/test_domains.py（参数驱动，不在脚本里写分支）。
#
# 用法：
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\test_memoc_l3.ps1
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\test_memoc_l3.ps1 -Live   # 含真 LLM
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\test_memoc_l3.ps1 -Gates 'q,ac'  # 只跑指定闸门
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\test_memoc_l3.ps1 -Changed      # 按改动自动选
param(
    [switch]$Live,
    [switch]$Changed,
    [string]$Only = '',
    [string]$Gates = '',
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

# ---------------------------------------------------------------------------
# 闸门表：读真源（test/scripts/test_domains.py --gates）
#   name = 筛选用的短名（-Gates 'q,ac' 里的 q / ac）；script = 相对仓库根的路径；
#   live = 1 表示真 LLM 闸门（默认不跑，只有 -Live 才跑）。
#   🔴 清单不在本文件里：加闸门 = 在真源加一行 ⇒ 不会出现「脚本改了、清单没跟上」。
# ---------------------------------------------------------------------------
$GateTable = @()
$gateJson = & $Py (Join-Path $Root 'test\scripts\test_domains.py') --gates
if ($LASTEXITCODE -ne 0) {
    Write-Host 'FAIL  读 L3 闸门表失败（test_domains.py --gates）⇒ 无法确定要跑什么，退出'
    exit 1
}
# 🔴 `@(管线)` 会嵌套（整个 JSON 数组被当成一个对象）⇒ 先让 ConvertFrom-Json 吐数组，再 @($变量)。
$gateParsed = $gateJson | ConvertFrom-Json
$GateTable = @($gateParsed)
Write-Host ("[gate] 从真源读到 {0} 个闸门（真 LLM {1} 个）" -f `
    $GateTable.Count, @($GateTable | Where-Object { $_.live -eq 1 }).Count)

# ---- 闸门筛选：-Gates 显式指定 / -Changed 按 git 改动自动选 / 都不给 = 全跑 ----
$sel = $null
if ($Gates) {
    $sel = @($Gates -split ',' | ForEach-Object { $_.Trim() } | Where-Object { $_ })
} elseif ($Changed) {
    # 域 ↔ 闸门映射真源在 test/scripts/test_domains.py（脚本里不写「哪个域带哪些闸门」的分支）。
    $selArgs = @('--changed')
    if ($Files) { $selArgs += @('--files', $Files) }
    $json = & $Py (Join-Path $Root 'test\scripts\test_domains.py') @selArgs
    if ($LASTEXITCODE -ne 0) {
        Write-Host 'FAIL  读改动映射失败 ⇒ 退回全跑 L3（宁多跑，不可漏跑）'
        $sel = $null
    } else {
        $map = $json | ConvertFrom-Json
        # 🔴 域映射给的是**脚本文件名**（verify_round_cards.py），闸门表里是**短名**（q）。
        #    直接拿文件名去比短名 ⇒ 一个都选不中 ⇒ 静默「全绿」但其实一个闸门都没跑。
        #    ⇒ 这里按文件名反查短名；反查不到就退回全跑（宁多跑，不可漏跑）。
        $names = @()
        $missing = @()
        foreach ($f in @($map.l3)) {
            $fn = [IO.Path]::GetFileName([string]$f)
            $hit = @($GateTable | Where-Object { [IO.Path]::GetFileName([string]$_.script) -eq $fn })
            if ($hit.Count -eq 0) { $missing += $fn } else { $names += [string]$hit[0].name }
        }
        if ($missing.Count -gt 0) {
            Write-Host ("FAIL  域映射里的脚本不在闸门表内：{0} ⇒ 退回全跑 L3（宁多跑，不可漏跑）" -f ($missing -join ', '))
            $sel = $null
        } else {
            $sel = @($names | Select-Object -Unique)
        }
        Write-Host ("[changed] 受影响域 {0} 个 ⇒ 选中的 L3 闸门 {1} 个：{2}" -f `
            @($map.domains).Count, @($sel).Count, ($sel -join ', '))
        if (@($sel).Count -eq 0) {
            Write-Host '[changed] 没有闸门受影响 ⇒ L3 跳过（前端/文档类改动通常如此）'
        }
    }
}

# 真 LLM 闸门：默认跳过（-Live 才跑）；「只跑 L3」时也跑（沿用旧口径）。
$runLive = [bool]$Live -or ($Only -eq 'L3')
$liveSkipped = $false
foreach ($g in $GateTable) {
    if ($g.live -eq 1 -and -not $runLive) { $liveSkipped = $true; continue }
    # 🔴 用 `$null -ne $sel` 而不是 `$sel -and ...`：**空数组在 PowerShell 里是 falsy** ⇒
    #    「映射选中 0 个闸门」（比如只改了文档）会被当成「不筛选」⇒ 反而全跑 29 个闸门。
    #    $sel = $null = 读映射失败 ⇒ 退回全跑；$sel = @() = 确实没有闸门受影响 ⇒ 跑 0 个。
    if ($null -ne $sel -and ($sel -notcontains $g.name)) { continue }
    $title = "L3-$($g.name) $($g.script) （$($g.desc)）"
    Step $title {
        & $Py $g.script
    }
}
if ($liveSkipped) {
    Write-Host ''
    Write-Host '==== L3-b / L3-c / L3-d / L3-e 真 LLM 检查（已跳过：加 -Live 才跑）===='
}

Write-Host ''
if ($fails.Count -eq 0) { Write-Host '== L3 真实层：全部 PASS =='; exit 0 }
Write-Host "== L3 真实层：FAIL $($fails.Count) 项 =="
$fails | ForEach-Object { Write-Host "  - $_" }
exit $fails.Count
