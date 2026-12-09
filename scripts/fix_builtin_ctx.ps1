# fix_builtin_ctx.ps1 —— 把 builtin 工具的 AgentContext 引用修正
# builtin 工具的 namespace 改成了 agent::infra::builtin
# 但原代码用 agent::AgentContext(顶层)
# 解决方案:在 builtin_types.h 加 using AgentContext = agent::infra::AgentContext
$ErrorActionPreference = 'Stop'

$types = "D:/ai/ai/memoc/src/agent/infra/tool/builtin/builtin_types.h"
$content = Get-Content -LiteralPath $types -Raw -Encoding UTF8
if (-not $content.Contains('using AgentContext')) {
    $content = $content.Replace(
        'namespace agent::infra::builtin {',
        "namespace agent::infra { struct AgentContext; }`nnamespace agent::infra::builtin {`n    using ::agent::infra::AgentContext;"
    )
    Set-Content -LiteralPath $types -Value $content -Encoding UTF8 -NoNewline
    Write-Host "builtin_types.h updated with AgentContext alias"
}
Write-Host "Done"