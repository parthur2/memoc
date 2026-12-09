# scripts/test_storage.ps1 -- one-click test entry for the NEW storage (src/storage/)
# Builds and runs every target of test/scripts/storage/ against the Release production libs.
# Output: one "PASS <suite>" / "FAIL <suite>" line per target + a summary line.
# Exit code: number of failed targets (0 = all green).
#
# 🔴 2026-10-19:旧的 storage_test / bench_concurrent / model_catalog_test 三个 target
#   测的是已整体删除的 storage_old,随之删除;本脚本改跑新的 19 个 target。
#   ⚠ 部分 target 按 cwd = exe 目录读资源(event_to_store.yaml),故先 Set-Location 到该目录。
#
# Usage:
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\test_storage.ps1
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
Set-Location $root
$py = 'C:/Users/yaoli/.workbuddy/binaries/python/versions/3.13.12/python.exe'
$outDir = Join-Path $root 'build\storage_test\Release'

$targets = @(
    'event_sink_test', 'event_to_store_yaml_test',
    'bootstrap_test', 'config_provider_test', 'ddl_full_run_test',
    'register_full_test', 'project_full_test', 'project_table_store_test',
    'history_loader_test', 'session_lifecycle_test',
    'round_persister_test', 'round_persister_with_subid_test',
    'round_subid_test', 'round_key_space_test',
    'midware_api_test', 'midware_api_full_test', 'midware_project_full_test',
    'db_manager_concurrent_test', 'db_degrade_log_test', 'message_get_fields_test')

# 1) build production storage libs (Release)
& cmake --build (Join-Path $root 'build\release\cmake') --config Release --target agent_storage -- -m
if ($LASTEXITCODE -ne 0) { Write-Host 'BUILD FAIL: agent_storage'; exit 99 }

# 2) build test targets
& $py tmp/p1_build.py --src test/scripts/storage --build-dir build/storage_test `
    --log-dir test/scripts/storage/_logs --no-c-compiler --targets ($targets -join ',')
if ($LASTEXITCODE -ne 0) { Write-Host 'BUILD FAIL: test/scripts/storage'; exit 98 }

# 3) run every target (exit code = fail count);cwd 必须是 exe 目录(部分 target 读 yaml 资源)
Push-Location $outDir
$failed = 0
foreach ($t in $targets) {
    $exe = Join-Path $outDir "$t.exe"
    if (-not (Test-Path $exe)) { Write-Host "FAIL $t (missing exe)"; $failed++; continue }
    $out = & $exe 2>&1 | Out-String
    $code = $LASTEXITCODE
    $last = ($out -split "`n" | Where-Object { $_.Trim() -ne '' } | Select-Object -Last 1)
    if ($code -eq 0) { Write-Host "PASS $t  $($last.Trim())" }
    else { Write-Host "FAIL $t  exit=$code  $($last.Trim())"; $failed++ }
}
Pop-Location

Write-Host "== 一键汇总：storage 套件 $($targets.Count) 个 target，失败 $failed =="
exit $failed
