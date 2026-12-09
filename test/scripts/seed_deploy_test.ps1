# test/scripts/seed_deploy_test.ps1 —— 运行时内置种子部署的幂等闸门。
# 验什么：交付目录里已有「同一份源」解出来的内容 ⇒ 跳过解压/复制（不删目录、不重拷）。
# 用法：powershell -NoProfile -ExecutionPolicy Bypass -File test\scripts\seed_deploy_test.ps1
$ErrorActionPreference = 'Stop'
# 输出统一 UTF-8（被一键链调用时 stdout 常被重定向到文件；默认 OEM 代码页会把中文写成乱码）。
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8

$repoRoot = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
. (Join-Path $repoRoot 'scripts\runtime_seed.ps1')

$script:pass = 0
$script:fail = 0
function Check([string]$name, [bool]$ok, [string]$detail = '') {
    if ($ok) { $script:pass++; Write-Host "[PASS] $name" }
    else { $script:fail++; Write-Host "[FAIL] $name  $detail" }
}

# ---- 沙箱：假 vendor 源 + 假交付目录（不碰真交付目录）----
$sandbox = Join-Path $env:TEMP ("memoc_seed_test_" + [guid]::NewGuid().ToString('N').Substring(0, 8))
$vendor = Join-Path $sandbox 'vendor'
$outDir = Join-Path $sandbox 'out'
New-Item -ItemType Directory -Force -Path $vendor | Out-Null

# zip 种子源：vendor\fake.zip（zip 内含顶层目录 payload\a.txt）
$zipStage = Join-Path $sandbox 'zipstage\payload'
New-Item -ItemType Directory -Force -Path $zipStage | Out-Null
Set-Content -Path (Join-Path $zipStage 'a.txt') -Value 'hello-a' -NoNewline
Compress-Archive -Path (Join-Path $sandbox 'zipstage\payload') `
                 -DestinationPath (Join-Path $vendor 'fake.zip') -Force

# dir 种子源：vendor\fakedir\b.txt
$dirSrc = Join-Path $vendor 'fakedir'
New-Item -ItemType Directory -Force -Path $dirSrc | Out-Null
Set-Content -Path (Join-Path $dirSrc 'b.txt') -Value 'hello-b' -NoNewline

# 种子附件源（挂在沙箱根下；Copy-SeedAssets 按 $root 相对路径取）
$assetSrc = Join-Path $sandbox 'scripts\assets\msystem.d\MSYS'
New-Item -ItemType Directory -Force -Path (Split-Path $assetSrc -Parent) | Out-Null
Set-Content -Path $assetSrc -Value 'msys-v1' -NoNewline

$seedZip = [pscustomobject]@{ lang = 'fake'; version = '1.0.0'; source = 'fake.zip'; kind = 'zip' }
$seedDir = [pscustomobject]@{ lang = 'fake'; version = '2.0.0'; source = 'fakedir'; kind = 'dir'
                              assets = @([pscustomobject]@{ from = 'scripts\assets\msystem.d\MSYS'
                                                          to = 'etc\msystem.d\MSYS' }) }
$seedMissing = [pscustomobject]@{ lang = 'fake'; version = '9.9.9'; source = 'nope.zip'; kind = 'zip' }

$dstZip = Join-Path (Join-Path (Join-Path $outDir 'runtime') 'fake') '1.0.0'
$dstDir = Join-Path (Join-Path (Join-Path $outDir 'runtime') 'fake') '2.0.0'

try {
    # ① 首次部署 = 落地：内容解出 + 标记已写
    $r = Deploy-RuntimeSeed $sandbox $outDir $seedZip
    Check '① zip 种子首次部署=落地' ($r -eq 'deployed') "r=$r"
    Check '① zip 种子内容已解出' (Test-Path (Join-Path $dstZip 'a.txt'))
    Check '① zip 种子标记已写' (Test-Path (Join-Path $dstZip '.memoc-seed'))
    Check '① zip 种子体积标记已写' (Test-Path (Join-Path $dstZip '.size'))

    # ② 二次部署 = 跳过，且不删目标目录（哨兵文件仍在）
    $sentinel = Join-Path $dstZip 'sentinel.txt'
    Set-Content -Path $sentinel -Value 'keep' -NoNewline
    $r = Deploy-RuntimeSeed $sandbox $outDir $seedZip
    Check '② zip 种子二次部署=跳过' ($r -eq 'skipped') "r=$r"
    Check '② 跳过时不删目标目录（哨兵还在）' (Test-Path $sentinel)

    # ③ dir 种子同理：首次落地 + 二次跳过
    $r = Deploy-RuntimeSeed $sandbox $outDir $seedDir
    Check '③ dir 种子首次部署=落地' ($r -eq 'deployed') "r=$r"
    Check '③ dir 种子附件已拷' (Test-Path (Join-Path $dstDir 'etc\msystem.d\MSYS'))
    $r = Deploy-RuntimeSeed $sandbox $outDir $seedDir
    Check '③ dir 种子二次部署=跳过' ($r -eq 'skipped') "r=$r"

    # ④ 源变了 ⇒ 必须重新落地（不能拿着旧内容装作是新的）
    Set-Content -Path (Join-Path $dirSrc 'b.txt') -Value 'hello-b-v2' -NoNewline
    $r = Deploy-RuntimeSeed $sandbox $outDir $seedDir
    Check '④ 源变更后重新落地' ($r -eq 'deployed') "r=$r"
    Check '④ 新内容已生效' ((Get-Content (Join-Path $dstDir 'b.txt') -Raw) -eq 'hello-b-v2')

    # ⑤ 标记丢了 ⇒ 必须重新落地（不能只凭「目录非空」就跳过）
    Remove-Item (Join-Path $dstDir '.memoc-seed') -Force
    $r = Deploy-RuntimeSeed $sandbox $outDir $seedDir
    Check '⑤ 标记丢失后重新落地' ($r -eq 'deployed') "r=$r"
    Check '⑤ 标记已补回' (Test-Path (Join-Path $dstDir '.memoc-seed'))

    # ⑥ 载荷被删了 ⇒ 自愈重做（少了文件不算「已就绪」）
    Remove-Item (Join-Path $dstDir 'b.txt') -Force
    $r = Deploy-RuntimeSeed $sandbox $outDir $seedDir
    Check '⑥ 载荷缺失后重新落地' ($r -eq 'deployed') "r=$r"
    Check '⑥ 缺失文件已补回' (Test-Path (Join-Path $dstDir 'b.txt'))

    # ⑦ 附件源变了 ⇒ 主体仍跳过，但附件要刷新（附件有独立的更新规则）
    Set-Content -Path $assetSrc -Value 'msys-v2-longer' -NoNewline
    $r = Deploy-RuntimeSeed $sandbox $outDir $seedDir
    Check '⑦ 附件源变更时主体仍跳过' ($r -eq 'skipped') "r=$r"
    Check '⑦ 附件已刷新' ((Get-Content (Join-Path $dstDir 'etc\msystem.d\MSYS') -Raw) -eq 'msys-v2-longer')

    # ⑧ 运行时新增文件（python 的 __pycache__）不应让「跳过」失效
    Set-Content -Path (Join-Path $dstDir 'runtime-generated.pyc') -Value 'x' -NoNewline
    $r = Deploy-RuntimeSeed $sandbox $outDir $seedDir
    Check '⑧ 运行时新增文件后仍跳过' ($r -eq 'skipped') "r=$r"

    # ⑨ vendor 源缺失 ⇒ 只告警不报错
    $r = Deploy-RuntimeSeed $sandbox $outDir $seedMissing
    Check '⑨ 源缺失只告警不报错' ($r -eq 'missing') "r=$r"
} finally {
    if (Test-Path $sandbox) { Remove-Item $sandbox -Recurse -Force -ErrorAction SilentlyContinue }
}

Write-Host ''
Write-Host ("==== seed_deploy_test: {0} PASS / {1} FAIL ====" -f $script:pass, $script:fail)
if ($script:fail -gt 0) { exit 1 }
exit 0
