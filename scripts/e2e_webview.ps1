<#
N3 e2e_webview.ps1 - webview 端到端集成

参数：
  -Subset {fast|full|repro}   默认 fast
  -CdpPort 9222               与三只 verify_*.py 对齐
  -MemocExe [abs path]        默认 build\release\memoc.exe
  -MockPort 18095             与 verify_cancel_inflight.py 对齐
  -TimeoutSec 60              单 verify_*.py 上限
  -ReproSid [sid]             repro 子集专用

退出码：0=PASS / 1=FAIL / 2=INFRA_MISSING

PowerShell 5+ 兼容；UTF-8 with BOM；CRLF 行尾。

注意：文档块内任何尖括号都会触发 tokenizer 的解析陷阱。
本脚本文档块刻意把所有尖括号字面量替换为方括号以策安全。
#>
[CmdletBinding()]
param(
    [ValidateSet('fast','full','repro')]
    [string]$Subset = 'fast',
    [int]$CdpPort = 9222,
    [int]$MockPort = 18095,
    [int]$TimeoutSec = 60,
    [string]$ReproSid,
    [string]$MemocExe
)

# MemocExe 默认值：用户未传则用 $PSScriptRoot 推导（保证 -File 入口下 $PSScriptRoot 已就绪）
if ([string]::IsNullOrEmpty($MemocExe)) {
    $MemocExe = Join-Path (Split-Path $PSScriptRoot -Parent) 'build\release\memoc.exe'
}

$ErrorActionPreference = 'Continue'
Set-StrictMode -Version 2.0

# ==================== 颜色转义 ====================
$ESC = [char]27
function C([string]$code, [string]$txt) { return "$ESC[$code$txt$ESC[0m" }
$CR_OK   = C '32' ([char]0x2713)   # 绿勾
$CR_FAIL = C '31' ([char]0x2717)   # 红叉
$CR_SKIP = C '33' '-'              # 黄横线
$CR_IM   = C '41;37' 'INFRA_MISSING'

# ==================== 路径与上下文 ====================
$Root       = Split-Path $PSScriptRoot -Parent
$ExeDir     = Split-Path $MemocExe -Parent
# 🔴 运行时配置文件 = <exeDir>\.memoc\config.yaml（目录名常量 = agent::kRuntimeConfigDirName，
#   见 src\utils\support\settings.h；部署见 scripts\build.ps1 §5.0）。
#   Patch-Cfg 依赖该路径的 Test-Path；若不命中，webview.cdp_port 不会被注入，
#   三个 verify_*.py 全部连不上 CDP。
$CfgPath    = Join-Path $ExeDir '.memoc\config.yaml'
$CfgBakE2E  = Join-Path $ExeDir ('.memoc\config.yaml.bak_e2e_' + [DateTimeOffset]::UtcNow.ToUnixTimeSeconds())
$ReportDir  = Join-Path $ExeDir '_e2e_reports'
$ReportPath = Join-Path $ReportDir ('e2e_' + [DateTimeOffset]::UtcNow.ToUnixTimeSeconds() + '.json')
$TestDir    = Join-Path $Root '_test'

$startedMs  = [DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds()
$hostName   = $env:COMPUTERNAME
if (-not $hostName) { $hostName = [System.Net.Dns]::GetHostName() }

# ==================== 状态对象 ====================
$script:Steps = New-Object System.Collections.Generic.List[object]
$script:StepsWrapped = $script:Steps.ToArray()  # PS 5 兼容快照（避免 List 转 array 时 ArgumentException）
$script:MemocProcs = New-Object System.Collections.Generic.List[int]
$script:CfgPatched = $false

function Add-Step {
    param([string]$Name, [string]$Status, [hashtable]$Extra = @{})
    $rec = [ordered]@{ idx = $script:Steps.Count; name = $Name; status = $Status }
    foreach ($k in $Extra.Keys) { $rec[$k] = $Extra[$k] }
    $rec.elapsed_ms = if ($Extra.ContainsKey('elapsed_ms')) { $Extra['elapsed_ms'] } else { 0 }
    $script:Steps.Add([pscustomobject]$rec) | Out-Null
    $script:StepsWrapped = $script:Steps.ToArray()  # 同步快照
}

function Write-Summary {
    $arr = $script:StepsWrapped
    $pass = @($arr | Where-Object { $_.status -eq 'PASS' }).Count
    $fail = @($arr | Where-Object { $_.status -eq 'FAIL' }).Count
    $skip = @($arr | Where-Object { $_.status -eq 'SKIP' }).Count
    $im   = @($arr | Where-Object { $_.status -eq 'INFRA_MISSING' }).Count
    $tot  = $arr.Count
    Write-Host ''
    Write-Host ('[{0:yyyy-MM-dd HH:mm:ss}] [N3 e2e] subset={1} host={2}' -f [DateTime]::Now, $Subset, $hostName)
    foreach ($s in $script:Steps) {
        switch ($s.status) {
            'PASS'           { $sym = $CR_OK;   $tail = "$($s.elapsed_ms)ms" }
            'FAIL'           { $sym = $CR_FAIL; $tail = "$($s.elapsed_ms)ms" }
            'SKIP'           { $sym = $CR_SKIP; $tail = if ($s.PSObject.Properties.Match('reason').Count) { "SKIP ($($s.reason))" } else { 'SKIP' } }
            'INFRA_MISSING'  { $sym = $CR_IM;   $tail = "$($s.elapsed_ms)ms" }
            default          { $sym = '?';       $tail = $s.status }
        }
        $detail = ''
        foreach ($p in 'reason','count','lines','status','cleared','t_done_ms') {
            if ($s.PSObject.Properties.Match($p).Count -and $null -ne $s.$p) {
                $detail += " $p=$($s.$p)"
            }
        }
        Write-Host (' {0} {1,-22} {2}{3}' -f $sym, $s.name, $tail, $detail)
    }
    $totMs = [DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds() - $startedMs
    $finalSym = if ($fail -gt 0 -or $im -gt 0) { $CR_FAIL } else { $CR_OK }
    $label = if ($fail -gt 0) { '[FAIL]' } elseif ($im -gt 0) { '[INFRA_MISSING]' } else { '[PASS]' }
    Write-Host (' {0} {1} pass={2} fail={3} skip={4} infra_missing={5} total={6} ({7:N1}s)' -f $finalSym, $label, $pass, $fail, $skip, $im, $tot, ($totMs / 1000.0))
}

# ==================== 退出码判定 ====================
function Get-FinalCode {
    $arr = $script:StepsWrapped
    foreach ($s in $arr) {
        if ($s.status -eq 'FAIL') { return 1 }
    }
    foreach ($s in $arr) {
        if ($s.status -eq 'INFRA_MISSING') { return 2 }
    }
    return 0
}

# ==================== JSON 报告落盘 ====================
function Write-Report {
    param([string]$FinalResult)
    $arr = $script:StepsWrapped
    $pass = @($arr | Where-Object { $_.status -eq 'PASS' }).Count
    $fail = @($arr | Where-Object { $_.status -eq 'FAIL' }).Count
    $skip = @($arr | Where-Object { $_.status -eq 'SKIP' }).Count
    $im   = @($arr | Where-Object { $_.status -eq 'INFRA_MISSING' }).Count
    $tot  = $arr.Count
    $finishedMs = [DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds()

    $memocPid = 0
    if ($script:MemocProcs.Count -gt 0) { $memocPid = $script:MemocProcs[0] }

    $report = [ordered]@{
        schema              = 1
        started_at_ms       = $startedMs
        finished_at_ms      = $finishedMs
        subset              = $Subset
        host                = $hostName
        memoc_pid           = $memocPid
        cdp_port            = $CdpPort
        mock_port           = $MockPort
        result              = $FinalResult
        repro_sid           = if ($ReproSid) { $ReproSid } else { '' }
        steps               = $script:Steps
        summary             = [ordered]@{ pass = $pass; fail = $fail; skip = $skip; infra_missing = $im; total = $tot }
    }
    try {
        if (-not (Test-Path $ReportDir)) { New-Item -ItemType Directory -Path $ReportDir -Force | Out-Null }
        ($report | ConvertTo-Json -Depth 8) | Set-Content -Path $ReportPath -Encoding UTF8
        Write-Host (C '36' "    [N3 e2e] report: $ReportPath")
    } catch {
        Write-Host (C '31' "    [N3 e2e] report write failed: $($_.Exception.Message)")
    }
}

# ==================== patch_cfg 双兜底 ====================
function Patch-Cfg {
    param([bool]$On)
    try {
        if ($On) {
            if (-not (Test-Path $CfgPath)) {
                # 🔴 绝不静默 return：配置真源找不到时 e2e 会「三步全连不上 CDP」，
                #   而现象与「程序没跑」完全一样，属于最难归因的一类假结论。
                Write-Host (C '31' "    [cfg] 配置真源不存在：$CfgPath → cdp_port 无法注入（e2e 将无法连 CDP）")
                return
            }
            if (-not (Test-Path $CfgBakE2E)) {
                Copy-Item -Path $CfgPath -Destination $CfgBakE2E -Force
            }
            $txt = Get-Content -Path $CfgPath -Raw -Encoding UTF8
            if ($txt -match 'cdp_port\s*:') { $script:CfgPatched = $true; return }
            $patched = $txt -replace 'history_max_turns:\s*50', "history_max_turns: 50`n  cdp_port: $CdpPort"
            if ($patched -eq $txt) {
                # 锚点没命中 ⇒ 什么也没改，不当成「打了补丁」。
                Write-Host (C '31' "    [cfg] 锚点 'history_max_turns: 50' 未命中 → cdp_port 未注入")
                return
            }
            # 必须写**不带 BOM** 的 UTF-8：Set-Content -Encoding UTF8 在 PS 5.1 下会加 BOM，
            # 而程序侧的 yaml_mini 是按纯文本解析的（BOM 会被当成首键的一部分）。
            [System.IO.File]::WriteAllText($CfgPath, $patched, (New-Object System.Text.UTF8Encoding($false)))
            $script:CfgPatched = $true
        } else {
            if (Test-Path $CfgBakE2E) {
                Copy-Item -Path $CfgBakE2E -Destination $CfgPath -Force
                Remove-Item -Path $CfgBakE2E -Force
            }
        }
    } catch {
        Write-Host (C '31' "    [cfg] patch failed: $($_.Exception.Message)")
    }
}

# ==================== cleanup 三件套 ====================
function Invoke-Cleanup {
    Write-Host (C '36' '    cleanup: terminate memoc + restore config.yaml')
    try {
        Get-Process memoc -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
        $script:MemocProcs.Clear()
    } catch {}
    try { Patch-Cfg -On:$false } catch {}
    if (Test-Path $CfgBakE2E) {
        try {
            Copy-Item -Path $CfgBakE2E -Destination $CfgPath -Force
            Remove-Item -Path $CfgBakE2E -Force
        } catch {}
    }
}

# cleanup 三件套在 finally 块里跑。

# ==================== Subprocess 调度 verify_*.py ====================
function Invoke-Verify {
    param(
        [string]$Label,
        [string]$ScriptName
    )
    $t0 = [DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds()
    $py = Join-Path $TestDir $ScriptName
    if (-not (Test-Path $py)) {
        Add-Step -Name $Label -Status 'FAIL' -Extra @{ elapsed_ms = 0; reason = "missing: $py" }
        return 1
    }

    Write-Host (C '90' "    [verify start] $Label")
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = 'python'
    $psi.Arguments = ('"' + $py + '"')
    $psi.UseShellExecute = $false
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError  = $true
    $psi.WorkingDirectory = $TestDir
    $psi.Environment['MEMOC_CDP_PORT']  = [string]$CdpPort
    $psi.Environment['MEMOC_MOCK_PORT'] = [string]$MockPort
    if ($ReproSid) { $psi.Environment['MEMOC_REPRO_SID'] = $ReproSid }
    $psi.Environment['PATH'] = $ExeDir + [System.IO.Path]::PathSeparator + $psi.Environment['PATH']

    $p = New-Object System.Diagnostics.Process
    $p.StartInfo = $psi
    try {
        $null = $p.Start()
        $out = $p.StandardOutput.ReadToEnd()
        $err = $p.StandardError.ReadToEnd()
        $p.WaitForExit()
        $rc = $p.ExitCode
        $status = switch ($rc) {
            0 { 'PASS' }
            1 { 'FAIL' }
            2 { 'INFRA_MISSING' }
            default { 'FAIL' }
        }
        if ($out) {
            $outTail = @($out -split "`r?`n") | Where-Object { $_ } | Select-Object -Last 6
            Write-Host (C '90' "    [verify stdout tail]`n$([string]::Join("`n", $outTail))")
        }
        if ($err) {
            $errTail = @($err -split "`r?`n") | Where-Object { $_ } | Select-Object -Last 6
            Write-Host (C '90' "    [verify stderr tail]`n$([string]::Join("`n", $errTail))")
        }

        Add-Step -Name $Label -Status $status -Extra @{ elapsed_ms = ([DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds() - $t0); exit_code = $rc }
        return $rc
    } catch {
        Write-Host (C '31' "    [verify launch failed] $($_.Exception.Message)")
        Add-Step -Name $Label -Status 'FAIL' -Extra @{ elapsed_ms = ([DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds() - $t0); reason = $_.Exception.Message }
        return 1
    }
}

# ==================== Subset 调度表 ====================
function Invoke-Subset {
    $steps = switch ($Subset) {
        'fast' {
            @(
                @{ L = 'verify_cancel_inflight'; S = 'verify_cancel_inflight.py' },
                @{ L = 'verify_history_persist'; S = 'verify_history_persist.py' }
            )
        }
        'full' {
            @(
                @{ L = 'verify_cancel_inflight'; S = 'verify_cancel_inflight.py' },
                @{ L = 'verify_history_persist'; S = 'verify_history_persist.py' }
            )
        }
        'repro' {
            if (-not $ReproSid) {
                Write-Host (C '31' '    repro subset requires -ReproSid [sid]'); exit 1
            }
            @(
                @{ L = 'verify_cancel_inflight'; S = 'verify_cancel_inflight.py' }
            )
        }
        default { @() }
    }

    Patch-Cfg -On:$true
    if ($script:CfgPatched) {
        Write-Host (C '36' "    [cfg] patched webview.cdp_port=$CdpPort (bak: $CfgBakE2E)")
    }

    $failFast = $true
    foreach ($entry in $steps) {
        $rc = Invoke-Verify -Label $entry.L -ScriptName $entry.S
        if ($rc -ne 0 -and $failFast) { break }
    }
}

# ==================== 主流程 ====================
try {
    if (-not (Test-Path $MemocExe)) {
        Write-Host (C '31' "    missing exe: $MemocExe")
        Add-Step -Name 'memoc_present' -Status 'INFRA_MISSING' -Extra @{ elapsed_ms = 0; reason = "missing exe: $MemocExe" }
        Write-Summary
        Write-Report -FinalResult 'INFRA_MISSING'
        exit 2
    }
    Invoke-Subset
} catch {
    Write-Host (C '31' "    uncaught: $($_.Exception.Message)")
    Add-Step -Name 'uncaught' -Status 'FAIL' -Extra @{ elapsed_ms = 0; reason = $_.Exception.Message }
} finally {
    Invoke-Cleanup
    $code = Get-FinalCode
    $final = switch ($code) { 0 { 'PASS' } 1 { 'FAIL' } 2 { 'INFRA_MISSING' } default { 'FAIL' } }
    Write-Summary
    Write-Report -FinalResult $final
    exit $code
}
