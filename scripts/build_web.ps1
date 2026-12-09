# scripts/build_web.ps1 —— 只构建前端（Vite）并把 webui\dist 同步到交付目录（build\release\dist、build\debug\dist）。
# 用途：只改了前端时不必全量编译 C++；前端产物直接落到 CEF 真加载的 <exeDir>\dist。
# 用法：powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build_web.ps1
#       powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build_web.ps1 -Targets release
#       powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build_web.ps1 -SkipBuild
# 🔴 与 build.ps1 的分工：build.ps1 = 前端 + C++ + 部署（一次全量）；本脚本 = 只管前端那一段。
#    目录契约 / 全量构建用法见 scripts\build.md。

[CmdletBinding()]
param(
    # 要同步的交付目录名（build\<target>\dist）；默认 release 与 debug 都同步。
    [string[]]$Targets = @('release', 'debug'),
    # 跳过 Vite 构建：只把已有的 webui\dist 同步到交付目录。
    [switch]$SkipBuild
)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent

function Step([string]$msg) { Write-Host "[..] $msg" }
function Ok([string]$msg)   { Write-Host "[ok] $msg" }
function Warn([string]$msg) { Write-Host "[!!] $msg" }

# 调 native 命令（npm）统一走这里：PowerShell 5.1 下原生命令写 stderr 会被
# $ErrorActionPreference='Stop' 当成 terminating error（npm 的一条 warn 就能把脚本打断）。
function Invoke-Native([string]$exe, [string[]]$argv) {
    $prev = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try { & $exe @argv 2>&1 | Write-Host } finally { $ErrorActionPreference = $prev }
    return $LASTEXITCODE
}

# 定位真 npm.cmd：Get-Command 可能先命中 where 的 shim（...\shims\npm.cmd）⇒ 那个跑不起来。
function Find-Npm() {
    $npm = (Get-Command npm.cmd -CommandType Application -ErrorAction SilentlyContinue |
            Where-Object { $_.Source -notmatch '\\shims\\npm\.cmd$' } |
            Select-Object -First 1).Source
    if (-not $npm) { $npm = 'C:\Program Files\nodejs\npm.cmd' }
    return $npm
}

# 干掉占用交付目录的实例：CEF 正加载着 dist\index.html ⇒ 不杀会撞「另一个程序正在使用此文件」。
# 🔴 按**路径前缀**杀，不按镜像名全杀 —— 不碰用户正式实例与其它沙箱。
# 参数：outDir = 交付目录绝对路径。返回：被杀掉的进程数。
function Stop-AppUnder([string]$outDir) {
    $n = 0
    foreach ($exeName in @('memoc.exe', 'node.exe')) {
        try {
            Get-CimInstance Win32_Process -Filter "Name='$exeName'" -ErrorAction SilentlyContinue |
                Where-Object { $_.ExecutablePath -and $_.ExecutablePath -like "$outDir*" } |
                ForEach-Object {
                    Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue
                    $script:killed++
                }
        } catch {
            # 进程枚举失败（CIM 不可用等）不该中断构建 —— 复制期的占用错误会自己报出来
        }
    }
    return $n
}

# 把 dist 覆盖式同步到一个交付目录（Vite 换 chunk 名后旧文件会残留 ⇒ 每次重建目标目录）。
# 参数：src = 源 dist 目录；dest = 目标 dist 目录。
function Sync-Dist([string]$src, [string]$dest) {
    if (-not (Test-Path (Join-Path $src 'index.html'))) { throw "源产物不完整：$src\index.html 不存在" }
    if (Test-Path $dest) { Remove-Item $dest -Recurse -Force }
    New-Item -ItemType Directory -Force -Path $dest | Out-Null
    Copy-Item (Join-Path $src '*') $dest -Recurse -Force
    if (-not (Test-Path (Join-Path $dest 'index.html'))) { throw "同步后仍缺 index.html：$dest" }
}

# 目录里最新文件的修改时间（交付新鲜度判据，与一键 L0-a 同一口径）。
function Newest([string]$dir) {
    $f = Get-ChildItem $dir -Recurse -File -ErrorAction SilentlyContinue |
         Sort-Object LastWriteTime -Descending | Select-Object -First 1
    if (-not $f) { return [datetime]::MinValue }
    return $f.LastWriteTime
}

# ---------------------------------------------------------------------------
# 1. 构建前端（Vite React -> webui\dist）
# ---------------------------------------------------------------------------
$webuiDir = Join-Path $root 'webui'
$distSrc  = Join-Path $webuiDir 'dist'
if ($SkipBuild) {
    Warn '跳过 Vite 构建（-SkipBuild）：直接同步已有的 webui\dist'
} else {
    $npm = Find-Npm
    Step "Vite build -> webui\dist (npm: $npm)"
    if ((Invoke-Native $npm @('--prefix', $webuiDir, 'run', 'build')) -ne 0) {
        throw 'webui 前端构建失败（Vite）'
    }
    Ok 'webui 构建完成'
}
if (-not (Test-Path (Join-Path $distSrc 'index.html'))) {
    throw "webui\dist\index.html 不存在：前端产物没出来"
}

# ---------------------------------------------------------------------------
# 2. 同步到交付目录（release / debug）
# ---------------------------------------------------------------------------
foreach ($t in $Targets) {
    $outDir = Join-Path $root "build\$t"
    $dest   = Join-Path $outDir 'dist'
    $script:killed = 0
    if ($script:killed -gt 0) { Warn "已结束占用 $outDir 的进程 $($script:killed) 个" }
    Step "同步 dist -> $dest"
    Sync-Dist $distSrc $dest
    $srcNew = Newest $distSrc
    $dstNew = Newest $dest
    if ($dstNew -lt $srcNew) { throw "交付目录落后于源：$dest" }
    Ok "已同步 $t（最新 $dstNew）"
}

Ok '前端构建 + 交付同步完成'
exit 0
