# fix_builtin_ns.ps1 —— 批量改 builtin/mcp/prompt 工具的 include 和 namespace
$ErrorActionPreference = 'Stop'
$root = "D:/ai/ai/memoc/src/agent/infra"
$dirs = @("tool/builtin","tool/mcp","prompt")

foreach ($d in $dirs) {
    $base = Join-Path $root $d
    $files = @(Get-ChildItem -Path $base -Recurse -File -Include '*.h','*.cpp' -ErrorAction SilentlyContinue)
    foreach ($f in $files) {
        $content = Get-Content -LiteralPath $f.FullName -Raw -Encoding UTF8
        if (-not $content) { continue }
        $new = $content
        # include 替换
        $new = $new.Replace('#include "core/agent.h"', '#include "infra/tool/builtin/builtin_types.h"')
        $new = $new.Replace('#include "tools/tools.h"', '#include "infra/tool/builtin/tools.h"')
        # namespace agent -> namespace agent::infra::builtin
        $new = $new.Replace('namespace agent {', 'namespace agent::infra::builtin {')
        $new = $new.Replace('} // namespace agent', '}  // namespace agent::infra::builtin')
        # 去掉 .h 文件里的 forward-declared ToolResult(让 builtin_types.h 唯一来源)
        if ($new -ne $content) {
            Set-Content -LiteralPath $f.FullName -Value $new -Encoding UTF8 -NoNewline
            Write-Host "[$d] $($f.Name) updated"
        }
    }
}
Write-Host "Done"