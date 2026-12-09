# scripts/runtime_seed.ps1 —— 运行时内置种子（vendor\ → <exeDir>\runtime\<lang>\<ver>\）的部署模块。
# 清单真源 = scripts\runtime_seeds.json；vendor\ 本身不入库；源缺失只告警不报错。
# 幂等口径：目标目录已是「当前这份源」解出来的内容 ⇒ 跳过解压/复制（不删目录、不重拷）。

# 种子标记文件名（写在版本目录根下）：记下「这份内容是用哪份源解出来的」。
# 后端只按名读 .size（界面「体积」的数据源），不读它 ⇒ 不干扰程序侧。
$script:SeedMarkerName = '.memoc-seed'
$script:SeedSizeName = '.size'

# 统计目录里的文件数与总字节（排除我们自己写的标记文件与种子附件）。
function Get-SeedDirStats([string]$dir, [string[]]$excludeAbs = @()) {
    $count = 0
    $bytes = 0L
    if (-not (Test-Path $dir)) { return @{ Count = 0; Bytes = 0L } }
    foreach ($f in Get-ChildItem $dir -Recurse -File -Force -ErrorAction SilentlyContinue) {
        if ($f.Name -eq $script:SeedMarkerName -or $f.Name -eq $script:SeedSizeName) { continue }
        if ($excludeAbs.Count -gt 0 -and $excludeAbs -contains $f.FullName) { continue }
        $count++
        $bytes += $f.Length
    }
    return @{ Count = $count; Bytes = $bytes }
}

# 源指纹：源变了才重新落地，没变就跳过。
#   kind=zip ⇒ zip 文件自身的长度 + 修改时间；kind=dir ⇒ 递归文件数 + 总字节 + 最新修改时间。
function Get-SeedFingerprint([string]$src, [string]$kind) {
    if ($kind -eq 'zip') {
        $f = Get-Item $src
        return ('zip:{0}:{1}' -f $f.Length, $f.LastWriteTimeUtc.Ticks)
    }
    $count = 0
    $bytes = 0L
    $maxTicks = 0L
    foreach ($f in Get-ChildItem $src -Recurse -File -Force -ErrorAction SilentlyContinue) {
        $count++
        $bytes += $f.Length
        $t = $f.LastWriteTimeUtc.Ticks
        if ($t -gt $maxTicks) { $maxTicks = $t }
    }
    return ('dir:{0}:{1}:{2}' -f $count, $bytes, $maxTicks)
}

# 读种子标记：返回 @{Count;Bytes;Fingerprint}；标记缺失或损坏 ⇒ $null（当没有 ⇒ 重新落地）。
function Read-SeedRecord([string]$marker) {
    if (-not (Test-Path $marker)) { return $null }
    $raw = Get-Content $marker -Raw -ErrorAction SilentlyContinue
    if (-not $raw) { return $null }
    $parts = $raw.Trim() -split '\|'
    if ($parts.Count -lt 3) { return $null }
    return @{ Count = [int]$parts[0]; Bytes = [long]$parts[1]; Fingerprint = $parts[2] }
}

# 种子附件在目标目录里的绝对路径清单（附件由附件规则单独管，不计入载荷统计）。
function Get-SeedAssetPaths($seed, [string]$dst) {
    $paths = @()
    if (-not $seed.assets) { return $paths }
    foreach ($asset in $seed.assets) {
        $p = Join-Path $dst $asset.to
        $paths += [System.IO.Path]::GetFullPath($p)
    }
    return $paths
}

# 种子附带的补充文件（如 PortableGit 缺的 etc/msystem.d/MSYS：
# 缺了它每次起 bash 都会往 stderr 打印 "No such file or directory"）。
function Copy-SeedAssets([string]$root, $seed, [string]$dst) {
    if (-not $seed.assets) { return }
    foreach ($asset in $seed.assets) {
        $assetSrc = Join-Path $root $asset.from
        if (-not (Test-Path $assetSrc)) {
            Write-Host "[!!] 跳过运行时种子附件 $($asset.from)：源文件不存在"
            continue
        }
        $assetDst = Join-Path $dst $asset.to
        if (Test-Path $assetDst) {
            $a = Get-Item $assetSrc
            $b = Get-Item $assetDst
            if ($a.Length -eq $b.Length -and $a.LastWriteTimeUtc.Ticks -eq $b.LastWriteTimeUtc.Ticks) { continue }
        }
        New-Item -ItemType Directory -Force -Path (Split-Path $assetDst -Parent) | Out-Null
        Copy-Item $assetSrc $assetDst -Force
        Write-Host "[ok] 运行时种子附件 $($asset.to)"
    }
}

# 把种子源落到目标目录：zip 先解压取顶层目录里的内容，否则直接拷目录内容；拷完即校验。
function Install-SeedPayload([string]$src, [string]$kind, [string]$dst, [string]$label) {
    if (Test-Path $dst) { Remove-Item $dst -Recurse -Force }
    New-Item -ItemType Directory -Force -Path $dst | Out-Null
    $expectDir = $src
    $tmp = $null
    if ($kind -eq 'zip') {
        $tmp = Join-Path $env:TEMP ("memoc_seed_" + [guid]::NewGuid().ToString('N').Substring(0, 8))
        Expand-Archive -Path $src -DestinationPath $tmp -Force
        $inner = Get-ChildItem $tmp -Force | Select-Object -First 1
        if ($inner -and $inner.PSIsContainer) {
            Copy-Item (Join-Path $inner.FullName '*') $dst -Recurse -Force
            $expectDir = $inner.FullName
        } else {
            Copy-Item (Join-Path $tmp '*') $dst -Recurse -Force
            $expectDir = $tmp
        }
    } else {
        Copy-Item (Join-Path $src '*') $dst -Recurse -Force
    }
    # 拷完即校验：文件数 + 总字节必须与源一致（拷一半也报 [ok] ⇒ 看不出来）。
    $exp = Get-SeedDirStats $expectDir
    $got = Get-SeedDirStats $dst
    if ($exp.Count -ne $got.Count -or $exp.Bytes -ne $got.Bytes) {
        throw ("运行时种子拷贝不完整：$label（源 $($exp.Count) 个 / $($exp.Bytes) 字节；" +
               "目标 $($got.Count) 个 / $($got.Bytes) 字节）")
    }
    if ($tmp) { Remove-Item $tmp -Recurse -Force }
    return $got
}

# 部署一个种子。返回 'deployed' / 'skipped' / 'missing'。
#   跳过条件 = 标记里记的源指纹 == 当前源指纹，且目录里的载荷没少（允许运行时新增文件）。
function Deploy-RuntimeSeed([string]$root, [string]$outDir, $seed) {
    $src = Join-Path (Join-Path $root 'vendor') $seed.source
    if (-not (Test-Path $src)) {
        Write-Host "[!!] 跳过运行时种子 $($seed.lang) $($seed.version)：找不到 vendor 源 $src"
        return 'missing'
    }
    $dst = Join-Path (Join-Path (Join-Path $outDir 'runtime') $seed.lang) $seed.version
    $fingerprint = Get-SeedFingerprint $src $seed.kind
    $marker = Join-Path $dst $script:SeedMarkerName
    $record = Read-SeedRecord $marker
    if ($record -and $record.Fingerprint -eq $fingerprint) {
        $now = Get-SeedDirStats $dst (Get-SeedAssetPaths $seed $dst)
        if ($now.Count -ge $record.Count -and $now.Bytes -ge $record.Bytes) {
            Copy-SeedAssets $root $seed $dst
            Write-Host "[ok] 运行时种子 $($seed.lang) $($seed.version) 已就绪（源未变，跳过解压/复制）-> $dst"
            return 'skipped'
        }
    }
    $label = "$($seed.lang) $($seed.version)"
    $stats = Install-SeedPayload $src $seed.kind $dst $label
    Set-Content -Path (Join-Path $dst $script:SeedSizeName) -Value $stats.Bytes -Encoding ASCII
    Copy-SeedAssets $root $seed $dst
    Set-Content -Path $marker -Value ('{0}|{1}|{2}' -f $stats.Count, $stats.Bytes, $fingerprint) -Encoding ASCII
    Write-Host "[ok] 运行时种子 $label -> $dst"
    return 'deployed'
}
