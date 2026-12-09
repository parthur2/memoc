# test/scripts/verify_installer.ps1 —— 安装包真机验证闸门（永久测试脚本）
# 口径：编测试包 → 静默安装 → 逐项查包内容 → 真启动一次证明数据目录可写 → 卸载并查残留。
# 🔴 两条隔离措施（两条都是踩过坑才加的）：
#   ① 用**测试包**（AppId=memoc-test-<tag>）而不是正式包：正式包 AppId=memoc，
#      直接装会把本机已装的正式版**当旧版本卸载掉**（用户正在用）。
#   ② AppId / 安装目录 / 输出文件名都带**唯一 tag**：并发跑闸门时（同一台机器两个会话），
#      同 AppId 的第二个安装会把第一个当旧版本卸载 ⇒ 互相拆台（实测把对方的
#      memoc.exe 删掉，表现为「程序启动后目录整个消失」）。
# 用法：powershell -NoProfile -ExecutionPolicy Bypass -File test\scripts\verify_installer.ps1
param(
    [string]$ISCC = '',
    [int]$BootWaitSec = 25,
    [switch]$KeepPackage
)
$ErrorActionPreference = 'Stop'
$Root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent   # 仓库根（test/scripts 上溯两级）
$tmp = Join-Path $Root 'tmp'
$testOut = Join-Path $tmp 'installer_test'
New-Item -ItemType Directory -Force -Path $testOut | Out-Null
$iss = Join-Path $Root 'install.iss'
# 唯一 tag：并发跑互不干扰（同 AppId 会互相卸载）
$tag = (Get-Date -Format 'MMddHHmmss') + (Get-Random -Minimum 100 -Maximum 999)
$setup = Join-Path $testOut ("memoc-test-Setup-" + $tag + ".exe")
$app = Join-Path $env:LOCALAPPDATA ('Programs\memoc-test-' + $tag)
$userDesk = Join-Path $env:USERPROFILE 'Desktop'
$commonDesk = Join-Path $env:PUBLIC 'Desktop'

$pass = 0; $fail = 0
function Check([string]$name, [bool]$ok, [string]$detail = '') {
    if ($ok) { $script:pass++; Write-Host ("[PASS] " + $name) }
    else     { $script:fail++; Write-Host ("[FAIL] " + $name + "  " + $detail) }
}

Write-Host '=== 0. 前置：探测 ISCC + 编测试包 ==='
if (-not $ISCC) {
    foreach ($c in @("$env:ProgramFiles\Inno Setup 6\ISCC.exe", "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe")) {
        if (Test-Path $c) { $ISCC = $c; break }
    }
}
if (-not $ISCC -or -not (Test-Path $ISCC)) { Write-Host '[FAIL] 找不到 ISCC.exe（需装 Inno Setup 6）'; exit 1 }
Write-Host ("ISCC: " + $ISCC)
Write-Host ("编译测试包（tag=" + $tag + "，约 3-4 分钟）...")
# 生成临时副本并把 TestTag 替换成唯一串。
# 🔴 不用 ISCC 的 /DTestTag=xxx 传值：ISPP 里脚本内的 #define 会覆盖命令行定义，
#    传了也不生效（实测编出来的还是 default）。改用「复制 + 替换」最直白。
# 🔴 临时副本必须放**仓库根**：ISCC 的相对路径以脚本所在目录为基准
#    （放 tmp\ 下会让 build\release 找不到文件）。
$issText = [System.IO.File]::ReadAllText($iss, [System.Text.Encoding]::UTF8)
$issTagged = $issText -replace '#define TestTag "default"', ('#define TestTag "' + $tag + '"')
if ($issTagged -eq $issText) { Write-Host '[FAIL] 没能替换 TestTag（install.iss 结构变了？）'; exit 1 }
$issTest = Join-Path $Root ('install_test_' + $tag + '.iss')
[System.IO.File]::WriteAllText($issTest, $issTagged, (New-Object System.Text.UTF8Encoding($false)))
$out = & $ISCC '/DTestBuild=1' ('/O' + $testOut) $issTest 2>&1
Remove-Item $issTest -Force -ErrorAction SilentlyContinue
if ($LASTEXITCODE -ne 0) { $out | Select-Object -Last 20 | Out-String | Write-Host; Write-Host '[FAIL] 测试包编译失败'; exit 1 }
if (-not (Test-Path $setup)) { Write-Host ('[FAIL] 测试包未生成: ' + $setup); exit 1 }
Write-Host ("测试包: " + (Get-Item $setup).Length + " 字节")

Write-Host '=== 1. 静默安装（带 desktopicon 任务）==='
$log = Join-Path $tmp ('install_verify_' + $tag + '.log')
# 🔴 /TASKS="desktopicon" 必带：默认该任务是 unchecked ⇒ 不建桌面快捷方式 ⇒
#    「快捷方式能不能建」这条根本验不到（2026-11-03 真机就是这么漏的）。
$p = Start-Process -FilePath $setup -ArgumentList '/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART','/TASKS=desktopicon',("/LOG=$log") -Wait -PassThru
Check '安装进程 exit code = 0' ($p.ExitCode -eq 0) ("exit=" + $p.ExitCode)
Check '安装目录已创建' (Test-Path $app) $app

Write-Host '=== 2. 包内容核对 ==='
foreach ($f in @('memoc.exe','node.exe','ag.exe','agent_cli.exe','memoc_cu.exe','memoc_grep.dll',
                 'libcef.dll','libssl-3-x64.dll','libcrypto-3-x64.dll',
                 'crash_reporter.cfg','v8_context_snapshot.bin','icudtl.dat','resources.pak')) {
    Check ("根目录含 " + $f) (Test-Path (Join-Path $app $f))
}
Check 'dist\index.html 存在' (Test-Path (Join-Path $app 'dist\index.html'))
$loc = @(Get-ChildItem (Join-Path $app 'locales') -Filter '*.pak' -ErrorAction SilentlyContinue)
Check ('locales\*.pak 存在 (' + $loc.Count + ' 份)') ($loc.Count -gt 0)
# 内置运行时种子（= vendor 内容：node.zip / python / PortableGit）
foreach ($rt in @(@('node','22.22.2','node.exe'), @('python','3.13.14','python.exe'), @('bash','5.3.15','bin\bash.exe'))) {
    $rtPath = Join-Path $app ('runtime\' + $rt[0] + '\' + $rt[1] + '\' + $rt[2])
    Check ("内置运行时 " + $rt[0] + ' ' + $rt[1] + ' -> ' + $rt[2]) (Test-Path $rtPath) $rtPath
}
$rtAll = @(Get-ChildItem (Join-Path $app 'runtime') -Recurse -File -ErrorAction SilentlyContinue)
$rtSize = ($rtAll | Measure-Object -Property Length -Sum).Sum
Write-Host ("  runtime 文件数 " + $rtAll.Count + " / " + [math]::Round($rtSize/1MB,1) + " MB")
# OCR 运行时（纯 Rust 引擎：ONNX Runtime 动态库 + det/rec/cls 模型 + 版式 profile）
#   缺任一件 ⇒ 装完机器上 computer_ocr 直接报 [ocr_ort_missing] / [ocr_models_missing]。
Check 'onnxruntime\onnxruntime.dll 存在（OCR 引擎动态库）' (Test-Path (Join-Path $app 'onnxruntime\onnxruntime.dll'))
$onnxModels = @(Get-ChildItem (Join-Path $app 'onnxruntime\models') -Filter '*.onnx' -File -ErrorAction SilentlyContinue)
Check ('onnxruntime\models\*.onnx 三个（det/rec/cls） (' + $onnxModels.Count + ' 份)') ($onnxModels.Count -ge 3)
Check 'ocr_profiles\lab_report.json 存在（版式 profile）' (Test-Path (Join-Path $app 'ocr_profiles\lab_report.json'))
# 反向断言：Python worker 时代的老目录不该再进包（OCR 已改纯 Rust）
Check '没有 ocr_worker 目录（OCR 已改纯 Rust，不再需要 Python worker）' (-not (Test-Path (Join-Path $app 'ocr_worker')))
$m = Join-Path $app '.memoc'
Check '.memoc\runtime_catalog.yaml 存在' (Test-Path (Join-Path $m 'runtime_catalog.yaml'))
Check '.memoc\bridge\event_to_store.yaml 存在' (Test-Path (Join-Path $m 'bridge\event_to_store.yaml'))
$agYaml = @(Get-ChildItem (Join-Path $m 'agent') -Filter '*.yaml' -File -ErrorAction SilentlyContinue)
Check ('.memoc\agent\*.yaml 共 3 份 (' + (($agYaml | ForEach-Object { $_.Name }) -join ',') + ')') ($agYaml.Count -eq 3)
# 反向断言：开发机运行时状态与密钥绝不能进包
Check '安装后 .memoc 里没有 registry.db（不带开发机数据与 API Key）' (-not (Test-Path (Join-Path $m 'registry.db')))
Check '安装后 .memoc 里没有 workspace（不带开发机数据）' (-not (Test-Path (Join-Path $m 'workspace')))
Check '安装后 .memoc 里没有 trash / .trash' ((-not (Test-Path (Join-Path $m 'trash'))) -and (-not (Test-Path (Join-Path $m '.trash'))))
Check '没有 agent_cli_result.json（运行残留不进包）' (-not (Test-Path (Join-Path $app 'agent_cli_result.json')))
Check '没有 build/release 的 Resources 残留目录' (-not (Test-Path (Join-Path $app 'Resources')))
Check '没有 logs 目录（运行期生成，不进包）' (-not (Test-Path (Join-Path $app 'logs')))
Check '没有 cefdata 目录（运行期生成，不进包）' (-not (Test-Path (Join-Path $app 'cefdata')))
# 快捷方式：必须落在**当前用户桌面**（lowest 权限写不了公共桌面）
Check '用户桌面有 memoc.lnk（快捷方式创建成功）' (Test-Path (Join-Path $userDesk 'memoc.lnk'))
Check '公共桌面没有 memoc.lnk（lowest 权限写不了公共桌面，不能往那儿写）' (-not (Test-Path (Join-Path $commonDesk 'memoc.lnk')))
Check '开始菜单有 memoc 快捷方式' ((@(Get-ChildItem (Join-Path $env:APPDATA 'Microsoft\Windows\Start Menu\Programs') -Filter 'memoc*.lnk' -Recurse -ErrorAction SilentlyContinue)).Count -gt 0)

Write-Host '=== 3. 真启动一次（证明安装目录数据可写） ==='
$exe = Join-Path $app 'memoc.exe'
if (Test-Path $exe) {
    $proc = Start-Process -FilePath $exe -PassThru -WindowStyle Hidden
    Start-Sleep -Seconds $BootWaitSec
    $alive = -not $proc.HasExited
    Check ('memoc.exe 启动后 ' + $BootWaitSec + 's 仍存活') $alive
    Check '启动后自建 .memoc\workspace\registry.db（数据目录可写）' (Test-Path (Join-Path $m 'workspace\registry.db'))
    foreach ($n in @('memoc.exe','node.exe')) {
        Get-CimInstance Win32_Process -Filter "Name='$n'" -ErrorAction SilentlyContinue |
            Where-Object { $_.ExecutablePath -like "$app*" } |
            ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
    }
    Start-Sleep -Seconds 2
}

Write-Host '=== 4. 卸载并查残留 ==='
$unins = Get-ChildItem $app -Filter 'unins*.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
if ($unins) {
    $up = Start-Process -FilePath $unins.FullName -ArgumentList '/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART' -Wait -PassThru
    Check '卸载 exit code = 0' ($up.ExitCode -eq 0) ("exit=" + $up.ExitCode)
} else {
    Check '找到卸载程序 unins*.exe' $false
}
Start-Sleep -Seconds 2
Check '卸载后程序文件已全部移除（memoc.exe 不存在）' (-not (Test-Path (Join-Path $app 'memoc.exe')))
Check '卸载后 runtime\ 内置运行时已移除' (-not (Test-Path (Join-Path $app 'runtime')))
Check '卸载后缓存 cefdata 已清理（[UninstallDelete]）' (-not (Test-Path (Join-Path $app 'cefdata')))
Check '卸载后日志 logs 已清理（[UninstallDelete]）' (-not (Test-Path (Join-Path $app 'logs')))
Check '卸载后用户数据 .memoc\workspace 保留（有意：重装可续用）' (Test-Path (Join-Path $m 'workspace\registry.db'))
Check '卸载后用户桌面快捷方式已删除' (-not (Test-Path (Join-Path $userDesk 'memoc.lnk')))

if (-not $KeepPackage) { Remove-Item $setup -Force -ErrorAction SilentlyContinue }
if (Test-Path $log) { Remove-Item $log -Force -ErrorAction SilentlyContinue }

Write-Host ''
Write-Host '================ 汇总 ================'
Write-Host ("Total: " + ($pass + $fail) + "  PASS=" + $pass + "  FAIL=" + $fail)
if ($fail -gt 0) { exit 1 }
