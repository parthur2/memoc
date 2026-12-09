# fix_mgr_private.ps1 —— Manager 类 ctor private 改成 public(unique_ptr 需要)
$ErrorActionPreference = 'Stop'
$dir = "D:/ai/ai/memoc/src/agent/infra"
$files = @(
    "$dir/http/http_manager.h",
    "$dir/stream/stream_manager.h",
    "$dir/mcp/mcp_manager.h",
    "$dir/llm/llm_manager.h",
    "$dir/tool/tools_manager.h",
    "$dir/guard/guard_manager.h",
    "$dir/prompt/prompt_manager.h"
)
$n = 0
foreach ($f in $files) {
    if (-not (Test-Path $f)) { continue }
    $c = Get-Content -LiteralPath $f -Raw -Encoding UTF8
    $new = $c
    # ctor private + ctor copy delete 改成 public (但 class 内仍是 private 成员变量)
    $new = $new.Replace('class X {', 'class X {public: X() = default; private:')
    if ($new -ne $c) {
        Set-Content -LiteralPath $f -Value $new -Encoding UTF8 -NoNewline
        $n++
    }
}
# mcp_manager.h 缺 vector
$mgr = "$dir/mcp/mcp_manager.h"
$c = Get-Content -LiteralPath $mgr -Raw -Encoding UTF8
if (-not $c.Contains('#include <vector>')) {
    $c = $c.Replace('#include <memory>', "#include <memory>`n#include <string>`n#include <vector>")
    Set-Content -LiteralPath $mgr -Value $c -Encoding UTF8 -NoNewline
}
Write-Host "[mgr public ctor] $n files"
Write-Host "Done"