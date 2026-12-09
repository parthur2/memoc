# scripts/build.ps1 —— memoc 统一构建入口（Windows x64；PowerShell 5.1+）：前端构建 + MSVC 环境 + cmake 编译 + 部署。
# 唯一构建真源 = 仓库根 CMakeLists.txt + cmake\*.cmake；本脚本不复述任何编译参数 / 源清单。
# 目录契约 / 用法 / Target 语义 / 待办清单见 scripts\build.md；部署段实现见 scripts\build_deploy.ps1。

[CmdletBinding()]
param(
    # 构建配置：Release（默认）/ Debug —— 直接决定 build\<config>\ 目录
    [ValidateSet('Release', 'Debug')]
    [string]$Config = 'Release',
    # 构建目标：all（默认）/ memoc / ag
    [ValidateSet('all', 'memoc', 'ag')]
    [string]$Target = 'all',
    # 强制清空 CMake 构建树后重新 configure
    [switch]$Clean,
    # 跳过 Vite 前端构建（只改 C++ 时提速）
    [switch]$SkipWeb,
    # CMake 生成器（默认与仓库既有构建树一致；受限环境下可改 'Ninja'）
    [string]$Generator = 'Visual Studio 18 2026',
    [string]$CMakeBin = 'cmake.exe',
    # 跳过 MSVC/SDK 环境探测（vcvars64）—— 用于"环境已由外部包装脚本 / CI 准备好"的场景：
    # 安全策略禁止 reg.exe、VS 注册表不完整等受限环境下 vcvars64.bat 会直接失败。
    [switch]$SkipEnvSetup
)

$ErrorActionPreference = 'Stop'

# ============================================================================
# 0. 路径（目录契约见文件头）
# ============================================================================
$root       = Split-Path $PSScriptRoot -Parent
$configKey  = $Config.ToLower()                        # release / debug
$cfgRoot    = Join-Path $root "build\$configKey"       # 交付根 = build\release 或 build\debug
$cmakeBuild = Join-Path $cfgRoot 'cmake'               # 构建树
$outDir     = $cfgRoot                                 # 交付目录
$exe        = Join-Path $outDir 'memoc.exe'
$logDir     = Join-Path $outDir 'logs'                 # 运行时日志目录（程序自己也按 exeDir\logs 写）
# CEF 根目录（与 cmake\memoc_platform.cmake 的 CEF_DIR / 环境变量 CEF_DIR_WIN 同款默认值兜底）
$CEF = if ($env:CEF_DIR_WIN) { $env:CEF_DIR_WIN } else { Join-Path $root 'cef_154.0.8037.58_windows64' }

function Step([string]$msg) { Write-Host "[..] $msg" }
function Ok([string]$msg)   { Write-Host "[ok] $msg" }
function Warn([string]$msg) { Write-Host "[!!] $msg" }

# 调 native 命令（cmake / npm）统一走这里：PowerShell 5.1 下原生命令写 stderr 会被
# $ErrorActionPreference='Stop' 当成 terminating error —— cmake 的 warning（如重复
# configure 时的 unused-cli）、npm 的 warn 都会让脚本半路炸掉。
# 这里临时把 EA 降到 Continue，用 $LASTEXITCODE 判成败。
function Invoke-Native([string]$exe, [string[]]$argv) {
    $prev = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try { & $exe @argv 2>&1 | Write-Host } finally { $ErrorActionPreference = $prev }
    return $LASTEXITCODE
}

# Target -> CMake 目标名（依赖库由 CMake 的 target_link_libraries 自动带上，不在此列举）
# 🔴 2026-10-19：memc -> memoc（target 改名）；mcp_server / agent_tui / memoc-tui 已删。
$targetMap = @{
    'all'   = @('memoc', 'agent_cli', 'ag')
    'memoc' = @('memoc')
    'ag'    = @('agent_cli', 'ag')
}
$cmakeTargets = $targetMap[$Target]

# 哪些 Target 需要前端产物 / memoc 运行时依赖
$needWeb   = ($Target -eq 'all' -or $Target -eq 'memoc')
$needMemoc = ($Target -eq 'all' -or $Target -eq 'memoc')
# ag 目标要部署 agent_cli.exe（CLI 本体）与 ag.exe（壳）。
$needAgentExes = ($Target -in @('all', 'ag'))

New-Item -ItemType Directory -Force -Path $cfgRoot | Out-Null

# ============================================================================
# 1. webui 前端构建（Vite React -> webui\dist；CEF 用 file:// 加载 dist\index.html）
# ============================================================================
if ($needWeb -and -not $SkipWeb) {
    # PowerShell 的 Get-Command 可能先命中 where 的 shim（\\?\D:\...\shims\npm.cmd）而不是真 npm，
    # 那种 shim 在 PATH 里"看得见但执行不了"（子进程拿不到真正的 npm.cmd），所以显式排除 shims。
    $npm = (Get-Command npm.cmd -CommandType Application -ErrorAction SilentlyContinue |
            Where-Object { $_.Source -notmatch '\\shims\\npm\.cmd$' } |
            Select-Object -First 1).Source
    if (-not $npm) { $npm = 'C:\Program Files\nodejs\npm.cmd' }
    Step "Vite build -> webui\dist (npm: $npm)"
    if ((Invoke-Native $npm @('--prefix', (Join-Path $root 'webui'), 'run', 'build')) -ne 0) {
        throw 'webui 前端构建失败（Vite）'
    }
    Ok 'webui 构建完成'
} elseif ($needWeb) {
    Warn '跳过 webui 构建（-SkipWeb）'
} else {
    Step "Target=$Target 不需要前端产物，跳过 Vite"
}

# ============================================================================
# 2. 结束占用进程
#    正在运行的 memoc.exe 会占住交付目录里的 memoc.exe，链接时报 LNK1104；
#    其余三个 exe 也是本脚本的复制目标，先杀掉避免复制失败。
#
#    🔴 两个必须做对的点（2026-10-20 修）：
#    ① **按路径杀，不按镜像名全杀**。原先 `taskkill /F /IM memoc.exe` 会把
#       **用户正在跑的正式实例**、以及**并发跑的测试沙箱**（tmp\sbx_*）一起杀掉
#       —— 本仓已记的教训：「测试脚本不要跨沙箱杀进程」。现在按 ExecutablePath
#       前缀 = 本交付目录过滤，只碰自己这份。
#    ② **要连 node.exe 一起杀**。app 除主程序外还拉起 CEF 的 JS 运行时
#       `node.exe`（交付目录里那份），它是**子进程**：主程序被强杀后它还活着
#       ⇒ 一直锁住 `build\<config>\node.exe` ⇒ 部署时 Copy-Item 撞
#       「另一个程序正在使用此文件」⇒ 构建失败 / 部署到一半。
# ============================================================================
# 🔴 循环变量**不许**叫 $exe —— 顶层 $exe 是「交付 exe 的绝对路径」，被覆盖后
#    部署会把它当成目标文件名（实测：拷到了仓库根的 node.exe，交付目录反而没更新）。
foreach ($exeName in @('memoc.exe', 'ag.exe', 'agent_cli.exe', 'node.exe')) {
    try {
        Get-CimInstance Win32_Process -Filter "Name='$exeName'" -ErrorAction SilentlyContinue |
            Where-Object { $_.ExecutablePath -and $_.ExecutablePath -like "$outDir*" } |
            ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
    } catch {
        # 进程枚举失败（CIM 不可用等）不该中断构建 —— 真正要拦的是部署期的占用，后面还有校验兜底
    }
}
Start-Sleep -Milliseconds 500

# ---------------------------------------------------------------------------
# 2.5 记录「构建前」的 exe 指纹（用来在收尾时回答「本次到底有没有重新链接」）
#     🔴 为什么需要：exe 的修改时间 = **最后一次真实链接**的时刻，不是「最后一次构建」的时刻。
#        MSBuild 判定 up-to-date 时**不重新链接** ⇒ 源码没变，exe 的时间戳就一直不动。
#        这一点单看时间戳会被误读成「没编译」/「还是旧的」⇒ 这里把「链接与否」显式打出来。
# ---------------------------------------------------------------------------
function Get-FileStamp([string]$path) {
    if (Test-Path $path) {
        $f = Get-Item $path
        return "$($f.Length)|$($f.LastWriteTimeUtc.Ticks)|$((Get-FileHash $path -Algorithm SHA256).Hash)"
    }
    return ''
}
$stampBefore = @{
    out   = (Get-FileStamp $exe)
    cmake = (Get-FileStamp (Join-Path $cmakeBuild "$Config\memoc.exe"))
}

# ============================================================================
# 3. MSVC 环境（vcvars64）+ Windows SDK 兜底
# ============================================================================
$vcvars = $null
if ($SkipEnvSetup) {
    Warn '跳过 MSVC/SDK 环境探测（-SkipEnvSetup）：假定调用方已把工具链环境准备好'
} else {
$vcvarsCandidates = @(
    (Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat'),
    (Join-Path ${env:ProgramFiles} 'Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat'),
    (Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat'),
    (Join-Path ${env:ProgramFiles} 'Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat')
)
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (Test-Path $vswhere) {
    $found = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -find 'VC\Auxiliary\Build\vcvars64.bat' 2>$null
    if ($found) { $vcvarsCandidates = @($found[0]) + $vcvarsCandidates }
}
$vcvars = $vcvarsCandidates | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $vcvars) { throw "找不到 vcvars64.bat（已试：$($vcvarsCandidates -join ' | ')）" }
Step "MSVC 环境 -> $vcvars"
# vcvars64.bat（VsDevCmd）内部会调 reg.exe / vswhere 探测 VS 安装。在受限环境（安全策略
# 禁止 reg.exe、或 VS 注册表不完整）里它可能整个失败。改成"尽力而为"：
# 失败只警告、继续走 —— VS 生成器（默认）由 MSBuild 自己定位工具链，不依赖 vcvars；
# 下面两段磁盘路径兜底会补齐 MSVC / SDK。只有 Ninja 生成器才强依赖 PATH 里有 cl.exe。
$vcvarsOk = $false
try {
    cmd /c "`"$vcvars`" && set" | ForEach-Object {
        if ($_ -match '^([^=]+)=(.*)$') { Set-Item -Path "env:$($Matches[1])" -Value $Matches[2] }
    }
    $vcvarsOk = $true
} catch {
    Warn "vcvars64 执行失败（$($_.Exception.Message)）→ 继续，改走磁盘路径兜底"
}
}   # endif (-not $SkipEnvSetup)

# ---- MSVC 工具集兜底 ----
# 触发场景：vcvars 未跑（-SkipEnvSetup / 受限环境）、或 vcvars 跑了但没把 cl.exe 放进 PATH。
# 按磁盘上的 MSVC 安装目录补 PATH（只补不覆盖）。VS 生成器本身靠 MSBuild 定位工具链，
# 但 CMake 的编译器探测与 Ninja 生成器都需要 PATH 里能找到 cl.exe。
if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    $vcToolsRoots = @()
    if ($vcvars) { $vcToolsRoots += (Join-Path (Split-Path $vcvars -Parent) '..\..\Tools\MSVC') }  # ...\VC\Auxiliary\Build -> ...\VC\Tools\MSVC
    $vcToolsRoots += @(
        (Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\18\BuildTools\VC\Tools\MSVC'),
        (Join-Path ${env:ProgramFiles} 'Microsoft Visual Studio\18\BuildTools\VC\Tools\MSVC'),
        (Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC'),
        (Join-Path ${env:ProgramFiles} 'Microsoft Visual Studio\2022\Community\VC\Tools\MSVC'))
    foreach ($vcRoot in $vcToolsRoots) {
        if (-not $vcRoot -or -not (Test-Path $vcRoot)) { continue }
        $toolsets = Get-ChildItem $vcRoot -Directory -ErrorAction SilentlyContinue |
                    Sort-Object { [version]$_.Name } -Descending
        foreach ($t in $toolsets) {
            $bin = Join-Path $t.FullName 'bin\Hostx64\x64'
            if (Test-Path (Join-Path $bin 'cl.exe')) {
                Warn "cl.exe 不在 PATH，兜底使用 $bin"
                $env:PATH = "$bin;$env:PATH"
                break
            }
        }
        if (Get-Command cl.exe -ErrorAction SilentlyContinue) { break }
    }
}
if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) { throw '找不到 cl.exe（vcvars 与磁盘扫描均未命中）' }

# ---- Windows SDK 兜底 ----
# vcvars64.bat（VsDevCmd）依赖 reg.exe / vswhere 探测 SDK；探测失败时它只设 VC Tools 目录、
# 不设 SDK 的 include / lib / bin，表现为：CMake configure 期编译器探测报 "unable to compile"、
# 链接时报找不到 rc.exe（RC Pass 1 failed）。这里按磁盘上实际存在的 SDK 版本补齐缺失项（只补不覆盖）。
$sdkBase    = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10'
$sdkVer     = $null; $sdkInclude = $null; $sdkLib = $null
if (Test-Path (Join-Path $sdkBase 'Include')) {
    $ver = Get-ChildItem (Join-Path $sdkBase 'Include') -Directory |
           Where-Object { Test-Path (Join-Path $_.FullName 'um\windows.h') } |
           Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
    if ($ver) {
        $sdkVer     = $ver.Name
        $sdkInclude = $ver.FullName
        $sdkLib     = Join-Path $sdkBase "Lib\$sdkVer"
    }
}
$sdkUcrt = if ($sdkInclude) { Join-Path $sdkInclude 'ucrt' } else { $null }
if ($sdkInclude) {
    foreach ($p in @($sdkUcrt, (Join-Path $sdkInclude 'um'), (Join-Path $sdkInclude 'shared'))) {
        if ($env:INCLUDE -notlike "*$p*") { $env:INCLUDE = "$p;$env:INCLUDE" }
    }
    if ($env:LIB -notlike "*$(Join-Path $sdkLib 'um\x64')*") {
        $env:LIB = "$(Join-Path $sdkLib 'ucrt\x64');$(Join-Path $sdkLib 'um\x64');$env:LIB"
    }
    $sdkBin = Join-Path $sdkBase "bin\$sdkVer\x64"
    if ((Test-Path (Join-Path $sdkBin 'rc.exe')) -and -not (Get-Command rc.exe -ErrorAction SilentlyContinue)) {
        $env:PATH = "$sdkBin;$env:PATH"
    }
}

# ============================================================================
# 3.5 环境变量去重（proxy 大小写撞键）
# ============================================================================
# MSBuild 的 ToolTask 把环境变量收进大小写不敏感的字典：若同时存在 HTTPS_PROXY 与
# https_proxy（Windows 上很常见 —— git/curl 设大写、部分工具设小写），会直接抛
#   MSB6001 System.ArgumentException: 已添加项。字典中的关键字:"HTTPS_PROXY"
# 让编译器探测（CMakeCXXCompilerId）失败，表现为 "The CXX compiler identification is unknown"。
# 这里只保留同名键中的一个（保留哪份取决于环境块枚举顺序），其余删除；不改变代理本身的取值。
foreach ($name in @('HTTP_PROXY', 'HTTPS_PROXY', 'ALL_PROXY', 'NO_PROXY')) {
    $all  = [System.Environment]::GetEnvironmentVariables()
    $hits = @($all.Keys | Where-Object { $_.ToUpperInvariant() -eq $name })
    if ($hits.Count -gt 1) {
        foreach ($k in $hits[1..($hits.Count - 1)]) {
            [System.Environment]::SetEnvironmentVariable($k, $null)
            Warn "环境变量大小写重复：'$($hits[0])' / '$k' → 已删除 '$k'（否则 MSBuild 报 MSB6001 撞键）"
        }
    }
}

# ============================================================================
# 3.6 CEF libcef_dll_wrapper（按配置）
# ============================================================================
# CEF 官方 CMake 把 CEF_RUNTIME_LIBRARY_FLAG(/MT) 派生成 Debug=/MTd、Release=/MT
#   （见 cef_.../cmake/cef_variables.cmake:423）。所以只要用**多配置生成器**编
#   一次 libcef_dll_wrapper，Debug / Release 两份 .lib 都会出，memoc 两种配置都能链。
# 必须放在 §3.5 环境变量去重**之后**：MSBuild 编译器探测撞键（MSB6001）
#   会直接报 "No CMAKE_C_COMPILER could be found"。
$wrapperVs   = Join-Path $CEF 'build_wrapper_vs'
$wrapperLib  = Join-Path $wrapperVs "libcef_dll_wrapper\$Config\libcef_dll_wrapper.lib"
if ($needMemoc -and -not (Test-Path $wrapperLib)) {
    Step "CEF wrapper 缺失（$Config）-> 用多配置生成器构建 $wrapperVs"
    $wrapArgs = @('-S', $CEF, '-B', $wrapperVs, '-G', 'Visual Studio 18 2026', '-A', 'x64')
    if ((Invoke-Native $CMakeBin $wrapArgs) -ne 0) { throw 'CEF libcef_dll_wrapper configure 失败' }
    $wrapBuild = @('--build', $wrapperVs, '--config', $Config, '--target', 'libcef_dll_wrapper')
    if ((Invoke-Native $CMakeBin $wrapBuild) -ne 0) { throw "CEF libcef_dll_wrapper（$Config）构建失败" }
    Ok "CEF wrapper($Config) -> $wrapperLib"
}

# ============================================================================
# 4. CMake configure + build（唯一编译入口；$Target 决定目标集）
# ============================================================================
# 构建树一致性检查：CMakeCache 里的源目录 / 生成器与本脚本不一致时直接清空重建，
# 否则 cache 里的旧路径会让 configure 半途失败（"bad/missing paths"）。
function Test-CMakeTree([string]$dir, [string]$generator) {
    $cache = Join-Path $dir 'CMakeCache.txt'
    if (-not (Test-Path $cache)) { return $false }
    $txt = Get-Content $cache -Raw -ErrorAction SilentlyContinue
    if (-not $txt) { return $false }
    $homeOk = $txt -match ('(?m)^CMAKE_HOME_DIRECTORY:INTERNAL=' + [regex]::Escape($root.Replace('\', '/')) + '\s*$')
    $genOk  = $txt -match ('(?m)^CMAKE_GENERATOR:INTERNAL=' + [regex]::Escape($generator) + '\s*$')
    return ($homeOk -and $genOk)
}
if ($Clean -or -not (Test-CMakeTree $cmakeBuild $Generator)) {
    if (Test-Path $cmakeBuild) { Step "清理旧 CMake 构建树 -> $cmakeBuild" ; Remove-Item -Recurse -Force $cmakeBuild }
}
New-Item -ItemType Directory -Force -Path $cmakeBuild | Out-Null

# vcpkg toolchain：让根 CMakeLists.txt 里的 find_package(OpenSSL REQUIRED) 直接命中
# <vcpkg>\installed\x64-windows（HTTPS 依赖；找不到就退化为 http-only，configure 会失败在 REQUIRED）。
# 根目录不写死：按 VCPKG_ROOT 环境变量 → C:\tools\vcpkg → D:\vcpkg 依次探测，
# 优先选「有 toolchain 且已装 OpenSSL」的那份（build_deploy.ps1 复用 $vcpkgRoot 拷运行时 DLL）。
$vcpkgCandidates = @($env:VCPKG_ROOT, 'C:\tools\vcpkg', 'D:\vcpkg') |
    Where-Object { $_ -and (Test-Path (Join-Path $_ 'scripts\buildsystems\vcpkg.cmake')) }
$vcpkgRoot = $vcpkgCandidates |
    Where-Object { Test-Path (Join-Path $_ 'installed\x64-windows\include\openssl\ssl.h') } |
    Select-Object -First 1
if (-not $vcpkgRoot) { $vcpkgRoot = ($vcpkgCandidates | Select-Object -First 1) }
if (-not $vcpkgRoot) { $vcpkgRoot = 'D:\vcpkg' }
$vcpkgToolchain = Join-Path $vcpkgRoot 'scripts\buildsystems\vcpkg.cmake'

$cmakeArgs = @('-S', $root, '-B', $cmakeBuild, '-G', $Generator)
if ($Generator -like 'Visual Studio*') {
    $cmakeArgs += @('-A', 'x64')
} else {
    # 单配置生成器：显式给出编译器和构建类型（vcvars 已把 cl.exe 放进 PATH）
    $ninja = (Get-Command ninja.exe -ErrorAction SilentlyContinue | Select-Object -First 1).Source
    if ($ninja) { $cmakeArgs += "-DCMAKE_MAKE_PROGRAM=$ninja" }
    $cmakeArgs += @("-DCMAKE_BUILD_TYPE=$Config", '-DCMAKE_CXX_COMPILER=cl')
}
if (Test-Path $vcpkgToolchain) {
    $cmakeArgs += "-DCMAKE_TOOLCHAIN_FILE=$vcpkgToolchain"
    $cmakeArgs += "-DVCPKG_ROOT=$vcpkgRoot"
    Step "vcpkg toolchain -> $vcpkgToolchain"
} else {
    Warn "未找到 vcpkg toolchain（$vcpkgToolchain）：OpenSSL/HTTPS 链接会失败（仅 http 可用）"
}
# 注意：这里**不传** -DCMAKE_MSVC_RUNTIME_LIBRARY。根 CMakeLists.txt 已按配置设成
#   MultiThreaded$<$<CONFIG:Debug>:Debug>   （Release=/MT，Debug=/MTd）

Step "CMake configure（$Generator / $Config）"
if ((Invoke-Native $CMakeBin $cmakeArgs) -ne 0) { throw 'CMake configure 失败（根 CMakeLists.txt）' }

$buildArgs = @('--build', $cmakeBuild, '--config', $Config, '--target') + $cmakeTargets
Step "CMake build --config $Config --target $($cmakeTargets -join ',')"
if ((Invoke-Native $CMakeBin $buildArgs) -ne 0) { throw "CMake 构建失败（config=$Config target=$Target）" }

# CMake 产物目录：VS 多配置生成器在 <tree>\Release|Debug\，单配置生成器（Ninja）在 <tree>\ 根
$cmakeOut = Join-Path $cmakeBuild $Config
if (-not (Test-Path $cmakeOut)) { $cmakeOut = $cmakeBuild }
Ok "编译完成（产物目录 $cmakeOut）"

# ============================================================================
# 5. 部署（按 Target 决定拷什么；交付目录 = build\<config>\）
#    实现拆到 build_deploy.ps1（点源执行，共享本脚本的变量作用域）。
# ============================================================================
. (Join-Path $PSScriptRoot 'build_deploy.ps1')

# ============================================================================
# 6. 收尾
# ============================================================================
Write-Host ''
switch ($Target) {
    'ag'    { Ok "交付：$outDir\ag.exe / agent_cli.exe" }
    'memoc' { if (-not (Test-Path $exe)) { throw "构建失败：未生成 $exe" } ; Ok "交付：$exe" }
    default {
        if (-not (Test-Path $exe)) { throw "构建失败：未生成 $exe" }
        Ok "交付：$outDir（memoc.exe / ag.exe / agent_cli.exe + 运行时依赖）"
    }
}
# 🔴 把「你刚编出来的那份 exe」明确打出来（含绝对路径 / 大小 / 时间戳）——
#    「跑起来还是旧的」这类问题的第一现场就是「我跑的到底是哪一份」。
if (Test-Path $exe) {
    $f = Get-Item $exe
    Write-Host ("[交付 exe] {0}`n            {1} 字节  {2}" -f $f.FullName, $f.Length, $f.LastWriteTime)
    Write-Host "[提示] 直接双击上面这个路径的 exe；跑别处的同名 exe 不会更新（那是你没编的那份）"
}
# 🔴 「本次有没有真的重新链接」—— exe 的时间戳 = **最后一次真实链接**的时刻，
#    不是「最后一次构建」的时刻：MSBuild 判定 up-to-date 时不重新链接 ⇒ 源码没变，
#    时间戳就一直不动（单看时间戳会被误读成「没编译 / 还是旧的」）。这里把事实打出来。
$stampAfter = @{
    out   = (Get-FileStamp $exe)
    cmake = (Get-FileStamp (Join-Path $cmakeBuild "$Config\memoc.exe"))
}
if ($stampBefore.cmake -and $stampAfter.cmake -and $stampBefore.cmake -ne $stampAfter.cmake) {
    Write-Host "[链接] 本次**已重新链接**：exe 重新产出（内容与时间戳都已更新）"
} elseif ($stampAfter.out) {
    Write-Host "[链接] 本次**未重新链接**：C++ 源码无变化 ⇒ MSBuild 判定 up-to-date ⇒ exe 逐字节相同，"
    Write-Host "       时间戳停在**最后一次真实链接**的时刻 —— 这是正常的，不等于没编译、也不是旧程序"
}
Write-Host "[配置] $Config    [目标] $Target"
Write-Host "[日志] 程序运行时日志统一写入 $logDir\（agent_cli / memoc / ag 共用）"
