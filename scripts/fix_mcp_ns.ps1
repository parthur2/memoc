# fix_mcp_ns.ps1 —— 修复 mcp 的 namespace(被误改到 builtin)
# mcp 类应该在 agent:: 或 agent::mcp 子命名空间,不是 agent::infra::builtin
$ErrorActionPreference = 'Stop'
$base = "D:/ai/ai/memoc/src/agent/infra/tool/mcp"
$files = @(Get-ChildItem -Path $base -Recurse -File -Include '*.h','*.cpp' -ErrorAction SilentlyContinue)
$n = 0
foreach ($f in $files) {
    $content = Get-Content -LiteralPath $f.FullName -Raw -Encoding UTF8
    if (-not $content) { continue }
    if (-not $content.Contains('namespace agent::infra::builtin')) { continue }
    $new = $content
    # 整个文件只有一个 namespace 块 + closing,替换回 agent
    $new = $new.Replace('namespace agent::infra::builtin {', 'namespace agent {')
    $new = $new.Replace('}  // namespace agent::infra::builtin', '}  // namespace agent')
    $new = $new.Replace('// namespace agent::infra::builtin', '// namespace agent')
    if ($new -ne $content) {
        Set-Content -LiteralPath $f.FullName -Value $new -Encoding UTF8 -NoNewline
        $n++
    }
}
Write-Host "[mcp ns fixed] $n files"
# 同时把 prompt 修回 (prompt 不应该 builtin namespace)
$base2 = "D:/ai/ai/memoc/src/agent/infra/prompt"
$files2 = @(Get-ChildItem -Path $base2 -Recurse -File -Include '*.h','*.cpp' -ErrorAction SilentlyContinue)
$n2 = 0
foreach ($f in $files2) {
    $content = Get-Content -LiteralPath $f.FullName -Raw -Encoding UTF8
    if (-not $content) { continue }
    if (-not $content.Contains('namespace agent::infra::builtin')) { continue }
    $new = $content
    $new = $new.Replace('namespace agent::infra::builtin {', 'namespace agent {')
    $new = $new.Replace('}  // namespace agent::infra::builtin', '}  // namespace agent')
    if ($new -ne $content) {
        Set-Content -LiteralPath $f.FullName -Value $new -Encoding UTF8 -NoNewline
        $n2++
    }
}
Write-Host "[prompt ns fixed] $n2 files"
Write-Host "Done"