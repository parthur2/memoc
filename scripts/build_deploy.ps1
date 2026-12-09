# scripts/build_deploy.ps1 —— memoc 构建的交付部署段（由 build.ps1 点源执行，共享其变量作用域）。
# 负责把构建产物与运行时依赖拷到交付目录 build\<config>\（含 src\.memoc\ 运行时配置覆盖）。
# 操作契约（目录契约 / 用法 / Target 语义 / 待办）见 scripts\build.md。

# 运行时内置种子的部署实现拆到独立模块（幂等：已是当前源解出来的内容 ⇒ 跳过解压/复制）。
. (Join-Path $PSScriptRoot 'runtime_seed.ps1')

New-Item -ItemType Directory -Force -Path $logDir | Out-Null

# ---------------------------------------------------------------------------
# 部署校验（2026-10-20 新增）
#   为什么要校验：原脚本「复制成功与否一律报 [ok] 交付」⇒ 复制没生效（目标被占用、
#   拷的是旧文件、路径写错）时**人看不出来**，表现就是「跑 buildall 之后 exe 还是旧的」。
#   校验 = 拷完比 SHA256；源/目标不一致直接抛错，不让假成功溜过去。
# ---------------------------------------------------------------------------
function Copy-Verified([string]$src, [string]$dst, [string]$label) {
    if (-not (Test-Path $src)) { throw "部署失败：源产物不存在 $src（$label）" }
    # 🔴 防呆：目标**必须**落在交付目录里。变量被覆盖 / 路径写错时，宁可报错也别把产物拷到别处
    #    （实测踩过：循环变量覆盖了 $exe ⇒ memoc.exe 被拷到仓库根的 node.exe，交付目录反而不更新）。
    $dstFull = [System.IO.Path]::GetFullPath($dst)
    $outFull = [System.IO.Path]::GetFullPath($outDir)
    if (-not $outFull.EndsWith([System.IO.Path]::DirectorySeparatorChar)) {
        $outFull += [System.IO.Path]::DirectorySeparatorChar
    }
    if (-not $dstFull.StartsWith($outFull, [System.StringComparison]::OrdinalIgnoreCase)) {
        throw "部署失败：$label 的目标不在交付目录内（$dstFull ∉ $outFull）—— 变量被覆盖或路径写错了"
    }
    try {
        Copy-Item $src $dst -Force
    } catch {
        throw ("部署失败：$label（$src -> $dst）。目标文件可能被**正在运行的进程**占用" +
               "（含 app 拉起的 node.exe 子进程）—— 请先关闭该程序再重新构建。原始错误：$($_.Exception.Message)")
    }
    $ha = (Get-FileHash $src -Algorithm SHA256).Hash
    $hb = (Get-FileHash $dst -Algorithm SHA256).Hash
    if ($ha -ne $hb) { throw "部署后校验失败：$label 源/目标内容不一致（$ha vs $hb）" }
    Write-Host "[ok] $label -> $dst（已校验 SHA256 一致）"
}

# ---------------------------------------------------------------------------
# 5.0 运行时配置真源 src\.memoc\ → 交付目录 build\<config>\.memoc\（**每次编译都覆盖**，
#     与 Target 无关）
# ---------------------------------------------------------------------------
# 交付位置 = <exeDir>\.memoc\，不是 <exeDir>\ —— 程序侧读的就是这个子目录：
#   agent_cli.cpp / ag.cpp / midware\agent_config_support.cpp 统一按
#   <exeDir>\.memoc\agent\<名>.yaml 读，
#   目录名常量 = agent::kRuntimeConfigDirName（src\utils\support\settings.h）。
# 源（入库真源）= src\.memoc\：
#   agent\*.yaml      Agent 定义（🔴 用户拍板：保留不迁移）；
#                     agent_config 表的 agent.agent.default_main_agent → <exeDir>\.memoc\agent\<名>.yaml
#   workspace\        本地工作目录（当前未被程序读取，见文件头待办 T7）
# 🔴 v1.14.0：settings.json 已删除 —— 模型信息真源 = registry.db 的
#   providers / models 表（程序侧读库实现 = src\storage\model_catalog.h），
#   不再有任何以文件形态存在的模型表。
# 🔴 运行参数/界面/键位等全部设定读 registry.db 的
#   base_config / agent_config 表（键清单 = src\storage\config_defaults.h）。
#   本节把交付目录里残留的 config.yaml / config.tui.yaml / config.ui.yaml / settings.json
#   清掉（程序已不读这几份；settings.json 留着只会让旧密钥继续躺在交付目录里）。
# 语义 = 覆盖式复制：同名覆盖；源里已删掉的 agent yaml **不会**从交付目录里同步清掉
#   （故意不先 Remove-Item agent\ —— 交付目录下 .memoc\agent\ 可能含运行期手工放的文件，删了不可逆）。
# 写法说明："src\.memoc\*" 通配 + -Recurse 在 PS 5.1 下对已存在的同名子目录是"合并"而不是
#   嵌套复制（实测：dst\agent 已存在时结果仍是 dst\agent\default.yaml，不会出 dst\agent\agent\）。
$memocCfgDir = Join-Path $root 'src\.memoc'
$memocCfgOut = Join-Path $outDir '.memoc'
if (Test-Path $memocCfgDir) {
    New-Item -ItemType Directory -Force -Path $memocCfgOut | Out-Null
    Copy-Item (Join-Path $memocCfgDir '*') $memocCfgOut -Recurse -Force
    # 清掉交付目录里残留的 config.yaml / config.tui.yaml / config.ui.yaml（程序不再读这三份）
    # 与 settings.json（v1.14.0 起模型改读 registry.db；残留旧文件会带来过期明文 apikey）
    foreach ($stale in @('config.yaml','config.tui.yaml','config.ui.yaml','settings.json')) {
        $stalePath = Join-Path $memocCfgOut $stale
        if (Test-Path $stalePath) { Remove-Item $stalePath -Force }
    }
    Write-Host "[ok] src\.memoc\* -> $memocCfgOut（agent\ / workspace\；config*.yaml 与 settings.json 已退役并清理）"
    # agent 定义 yaml 逐份 Copy-Verified：上面那条通配复制只报 [ok]，拷没拷上都看不出来；
    #   而 agent prompt / 工具白名单全在这些 yaml 里 ⇒ 交付目录留着旧 yaml 会让「改了 prompt 却没生效」查半天。
    #   清单按目录 glob，新增 agent yaml 不需要改本脚本。
    $agentYamlSrc = Join-Path $memocCfgDir 'agent'
    if (Test-Path $agentYamlSrc) {
        $agentYamlDst = Join-Path $memocCfgOut 'agent'
        New-Item -ItemType Directory -Force -Path $agentYamlDst | Out-Null
        $agentYamls = @(Get-ChildItem -Path $agentYamlSrc -Filter '*.yaml' -File)
        foreach ($y in $agentYamls) {
            Copy-Verified $y.FullName (Join-Path $agentYamlDst $y.Name) "agent\$($y.Name)"
        }
        Write-Host "[ok] agent yaml 共 $($agentYamls.Count) 份已覆盖并校验（$agentYamlDst）"
    }
} else {
    Warn "未找到运行时配置真源目录：$memocCfgDir（运行时会回落到内置默认值）"
}

# StorageEvent → store 的路由表（event_to_store.yaml）真源在 src\storage\product\bridge\event_sink\，
#   不在 src\.memoc\ 下 —— 交付目录缺这份文件时，StorageEventSink 找不到路由表，
#   所有落库事件都会退化成 oplog 告警（对话数据不入库）。故显式部署到 .memoc\bridge\。
$routeYaml = Join-Path $root 'src\storage\product\bridge\event_sink\event_to_store.yaml'
$routeOutDir = Join-Path $memocCfgOut 'bridge'
if (Test-Path $routeYaml) {
    New-Item -ItemType Directory -Force -Path $routeOutDir | Out-Null
    Copy-Item $routeYaml (Join-Path $routeOutDir 'event_to_store.yaml') -Force
    Write-Host "[ok] event_to_store.yaml -> $routeOutDir"
} else {
    Warn "未找到落库路由表：$routeYaml（落库事件会退化成 oplog 告警）"
}

# ---------------------------------------------------------------------------
# 5.0b 清理「已删目标」的遗留 exe（2026-10-19 apps 精简后新增）
#      memc -> memoc 改名 + 删 agent_test / agent_new / agent_smoke /
#      memoc-tui / mcp_server：这些 exe 已无对应 CMake target，
#      残留副本会让交付目录看起来还支持已下线的能力（memoc-tui.exe 双击即崩）。
# ---------------------------------------------------------------------------
foreach ($retired in @('memc.exe', 'agent_test.exe', 'agent_new.exe',
                        'agent_smoke.exe', 'memoc-tui.exe', 'mcp_server.exe')) {
    $staleExe = Join-Path $outDir $retired
    if (Test-Path $staleExe) {
        Remove-Item $staleExe -Force
        Write-Host "[ok] 清理已下线目标的遗留产物：$retired"
    }
}

if ($needAgentExes) {
    # 只部署本 Target 真正构建的 exe：ag.exe（壳）+ agent_cli.exe（CLI 本体）。
    $agentExes = @('ag.exe', 'agent_cli.exe')
    foreach ($name in $agentExes) {
        $from = Join-Path $cmakeOut $name
        if (-not (Test-Path $from)) { throw "agent 产物缺失：$from" }
        Copy-Verified $from (Join-Path $outDir $name) $name
    }
}

# ---------------------------------------------------------------------------
# 5.0c 内容检索引擎 DLL（memoc_grep.dll）
#   grep_search 工具在**运行时**用 LoadLibrary 打开它（不是链接期依赖），
#   所以 DLL 必须与 exe 同目录 —— 缺了工具调用会返回「引擎未就绪」。
#   源 = CMake POST_BUILD 拷到 $cmakeOut 的那份（cargo 产物 → 复制）。
# ---------------------------------------------------------------------------
if ($needAgentExes -or $needMemoc) {
    $grepDll = 'memoc_grep.dll'
    $grepFrom = Join-Path $cmakeOut $grepDll
    if (Test-Path $grepFrom) {
        Copy-Verified $grepFrom (Join-Path $outDir $grepDll) $grepDll
    } else {
        Write-Host "[!!] 未找到 $grepDll（$grepFrom）—— grep_search 工具将在调用时报「引擎未就绪」"
    }
}

# ---------------------------------------------------------------------------
# 5.0c2 桌面自动化 sidecar（memoc_cu.exe）
#   computer_* 工具在**运行时**起这个子进程、NDJSON over stdio 通信，
#   所以 exe 必须与主程序同目录 —— 缺了工具调用会返回「引擎未就绪」。
#   源 = CMake POST_BUILD 拷到 $cmakeOut 的那份（cargo 产物 → 复制）。
# ---------------------------------------------------------------------------
if ($needAgentExes -or $needMemoc) {
    $cuExe = 'memoc_cu.exe'
    $cuFrom = Join-Path $cmakeOut $cuExe
    if (Test-Path $cuFrom) {
        Copy-Verified $cuFrom (Join-Path $outDir $cuExe) $cuExe
    } else {
        Write-Host "[!!] 未找到 $cuExe（$cuFrom）—— computer_* 工具将在调用时报「引擎未就绪」"
    }
}

# ---------------------------------------------------------------------------
# 5.0c3 OCR 运行时（ONNX Runtime 动态库 + 检测/识别/方向模型 + 版式 profile）
#   computer_ocr 在**运行时**动态加载 ONNX Runtime（load-dynamic，无编译期依赖）：
#   动态库在 <exeDir>\onnxruntime\，模型在 <exeDir>\onnxruntime\models\，
#   版式 profile 在 <exeDir>\ocr_profiles\。缺任一件都只在调用时报「运行时/模型缺失」，
#   很难查，故逐文件 Copy-Verified（拷完即校验 SHA256）。
#   源 = vendor\onnxruntime（本机资产，不入库）+ external\computeruse\profiles（入库）。
# ---------------------------------------------------------------------------
if ($needAgentExes -or $needMemoc) {
    # 迁移遗留：OCR 改成纯 Rust 后，交付目录里旧的 Python worker 目录不再需要，
    # 留着会让排查时误以为还有 Python 通道 ⇒ 每次部署清一次。
    $legacyOcr = Join-Path $outDir 'ocr_worker'
    if (Test-Path $legacyOcr) {
        Remove-Item $legacyOcr -Recurse -Force
        Write-Host "[ok] 清理迁移遗留目录：$legacyOcr"
    }

    $ortSrc = Join-Path $root 'vendor\onnxruntime'
    $ortDst = Join-Path $outDir 'onnxruntime'
    if (-not (Test-Path $ortSrc)) {
        Write-Host "[!!] 跳过 OCR 运行时部署：找不到 $ortSrc —— computer_ocr 调用时会报「[ocr_ort_missing]」"
    } else {
        $modelDst = Join-Path $ortDst 'models'
        New-Item -ItemType Directory -Force -Path $modelDst | Out-Null
        $ortFiles = @(Get-ChildItem -Path $ortSrc -File | Where-Object { $_.Extension -in @('.dll', '.so') })
        foreach ($f in $ortFiles) {
            Copy-Verified $f.FullName (Join-Path $ortDst $f.Name) "onnxruntime\$($f.Name)"
        }
        $modelFiles = @(Get-ChildItem -Path (Join-Path $ortSrc 'models') -File -Filter '*.onnx')
        foreach ($f in $modelFiles) {
            Copy-Verified $f.FullName (Join-Path $modelDst $f.Name) "onnxruntime\models\$($f.Name)"
        }
        Write-Host "[ok] onnxruntime -> $ortDst（$($ortFiles.Count) 个动态库 + $($modelFiles.Count) 个模型）"
    }

    $profSrc = Join-Path $root 'external\computeruse\profiles'
    $profDst = Join-Path $outDir 'ocr_profiles'
    if (-not (Test-Path $profSrc)) {
        throw "OCR 版式 profile 缺失：$profSrc（computer_ocr 的 profile=lab_report 不可用）"
    }
    New-Item -ItemType Directory -Force -Path $profDst | Out-Null
    $profFiles = @(Get-ChildItem -Path $profSrc -File -Filter '*.json')
    foreach ($f in $profFiles) {
        Copy-Verified $f.FullName (Join-Path $profDst $f.Name) "ocr_profiles\$($f.Name)"
    }
    Write-Host "[ok] ocr_profiles -> $profDst（$($profFiles.Count) 个 profile）"
}

if ($needMemoc) {
    $fromExe = Join-Path $cmakeOut 'memoc.exe'
    if (-not (Test-Path $fromExe)) { throw "主程序产物缺失：$fromExe（CMake target memoc 的产物应为 memoc.exe）" }
    Copy-Verified $fromExe $exe 'memoc.exe'

    # node.exe（程序按 exeDir 定位，不依赖 PATH）
    $nodeSrc = 'C:\Program Files\nodejs\node.exe'
    if (-not (Test-Path $nodeSrc)) { throw "找不到 node.exe：$nodeSrc" }
    Copy-Verified $nodeSrc (Join-Path $outDir 'node.exe') 'node.exe'

    # OpenSSL dll（vcpkg 布局）；DLL 必须与 exe 同目录，否则启动报"找不到 libssl-3-x64.dll"
    $opensslBin = Join-Path $vcpkgRoot 'installed\x64-windows\bin'
    if (Test-Path $opensslBin) {
        foreach ($dll in @('libssl-3-x64.dll', 'libcrypto-3-x64.dll')) {
            $from = Join-Path $opensslBin $dll
            if (Test-Path $from) {
                Copy-Item $from (Join-Path $outDir $dll) -Force
                Write-Host "[ok] $dll -> $outDir\$dll"
            }
        }
    }

    # webui 前端产物：CEF 以 file:// 加载 <exeDir>\dist\index.html
    # 每次覆盖式重建，避免 Vite 换 chunk 名后 dist 残留旧文件。
    # 🔴 部署与「是否重新构建前端」**解耦**：只要 webui\dist 存在就照常部署。
    #    理由：buildall.bat 编两轮（Release + Debug），第二轮用 -SkipWeb 跳过 Vite
    #    （前端已在第一轮构建过），若此时连部署也跳过 ⇒ build\debug\dist 永远不存在、
    #    且 build\release\dist 会比 webui\dist 旧 ⇒ L0-a「交付目录落后于源」直接红。
    $webuiDistSrc  = Join-Path $root 'webui\dist'
    $webuiDistDest = Join-Path $outDir 'dist'
    if (Test-Path $webuiDistSrc) {
        if (Test-Path $webuiDistDest) { Remove-Item $webuiDistDest -Recurse -Force }
        New-Item -ItemType Directory -Force -Path $webuiDistDest | Out-Null
        Copy-Item (Join-Path $webuiDistSrc '*') $webuiDistDest -Recurse -Force
        if (-not (Test-Path (Join-Path $webuiDistDest 'index.html'))) {
            throw "webui/dist 缺少 index.html：$(Join-Path $webuiDistDest 'index.html')"
        }
        Write-Host "[ok] webui/dist -> $webuiDistDest"
    } else {
        Warn "跳过 dist 部署：找不到 webui\dist（本次跳过了 Vite 构建）—— $webuiDistDest 沿用旧内容"
    }

    # CEF 运行库（含 locales / Resources / *.pak / *.dat）
    Copy-Item "$CEF\Release\*.dll" $outDir -Force
    Copy-Item "$CEF\Release\*.bin" $outDir -Force
    Copy-Item "$CEF\Release\*.json" $outDir -Force -ErrorAction SilentlyContinue
    Copy-Item "$CEF\Resources\*" $outDir -Force -Recurse

    # crashpad：崩溃 dump。
    #   🔴 口径纠正（2026-11-02 实测）：CEF **不需要**发行包里那个独立的
    #      crashpad_handler.exe —— crash_reporter.cfg 的 ExternalHandler 留空时，
    #      CEF 会把**主程序自己**重新拉起当 crashpad-handler（cef_crash_util.h 原文）。
    #      实测 memoc.exe --type=crashpad-handler 子进程确实起来了，
    #      dump 也真的落了盘（%LOCALAPPDATA%\<AppName>\User Data\Crashpad\reports\*.dmp）。
    #      所以「没有 crashpad_handler.exe ⇒ 不产生 dump」是**错的**，别再报这条假警。
    #      发行包里那个 exe 只有在要用**外部** handler 时才需要，且必须与 CEF 版本严格一致。
    $crashpadExe = Join-Path $CEF 'Release\crashpad_handler.exe'
    if (Test-Path $crashpadExe) {
        Copy-Item $crashpadExe $outDir -Force
        Write-Host "[ok] crashpad_handler.exe -> $outDir（外部 handler，可选）"
    } else {
        Write-Host "[ok] 无独立 crashpad_handler.exe ⇒ CEF 用主程序自举当 handler（dump 仍会落盘，路径见启动日志 [crash] dump 目录）"
    }
    $crashCfg = Join-Path $root 'crash_reporter.cfg'
    if (Test-Path $crashCfg) {
        Copy-Item $crashCfg $outDir -Force
        Write-Host "[ok] crash_reporter.cfg -> $outDir"
    }

    # ---------------------------------------------------------------------------
    # 5.0d 运行时内置种子（vendor\ → <exeDir>\runtime\<lang>\<ver>\）
    #   「语言与版本」页把 <exeDir>\runtime\<lang>\<ver>\ 下的版本标为「内置」：
    #   内置版本不参与「清理未使用」，也不允许删除。
    #   真源 = scripts\runtime_seeds.json（vendor\ 本身不入库，是本机工具链）。
    #   vendor 源缺失时**只告警不报错** —— 没备过种子的机器照常构建。
    #   部署实现 = scripts\runtime_seed.ps1（幂等：目标目录里已经是「当前这份源」
    #   解出来的内容 ⇒ 跳过解压/复制，不删目录、不重拷 ⇒ 不会打断正在运行的程序）。
    # ---------------------------------------------------------------------------
    $seedManifest = Join-Path $root 'scripts\runtime_seeds.json'
    if (Test-Path $seedManifest) {
        $seeds = Get-Content $seedManifest -Raw -Encoding UTF8 | ConvertFrom-Json
        foreach ($seed in $seeds) {
            Deploy-RuntimeSeed $root $outDir $seed
        }
    } else {
        Warn "未找到运行时种子清单：$seedManifest"
    }
}
