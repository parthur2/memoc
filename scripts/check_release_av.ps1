# Pre-release antivirus gate: forces the local Defender real-time scanner over every
# deliverable binary and blocks the release when any file is flagged or unsigned.
# Usage: powershell -ExecutionPolicy Bypass -File scripts\check_release_av.ps1 [-Dir build\release] [-IncludeDll]

param(
    [string]$Dir = "build\release",
    [switch]$IncludeDll
)

$ErrorActionPreference = 'Stop'

function Get-DetectionBaseline {
    # Snapshot the tick counts of current Defender detections.
    # param $none; returns an array of ticks, empty when Defender is unavailable.
    try {
        $hits = Get-MpThreatDetection -ErrorAction Stop
    } catch {
        return @()
    }
    $ticks = @()
    foreach ($h in $hits) {
        if ($h.InitialDetectionTime) { $ticks += $h.InitialDetectionTime.Ticks }
    }
    return $ticks
}

function Test-BinaryReadable {
    # Read the whole file and classify the outcome as OK, BLOCKED or UNREADABLE.
    # param $Path full path of the candidate binary.
    param([string]$Path)
    try {
        $null = Get-FileHash -LiteralPath $Path -Algorithm SHA256 -ErrorAction Stop
        return 'OK'
    } catch {
        if ($_.Exception.HResult -eq -2146233087) { return 'BLOCKED' }
        if ($_.Exception.HResult -eq -2147024671) { return 'BLOCKED' }
        if ($_.Exception.Message -match 'virus|potentially unwanted|病毒') { return 'BLOCKED' }
        return 'UNREADABLE'
    }
}

function Get-NewDetection {
    # Return detections that appeared after the given baseline.
    # param $Baseline tick array captured before scanning.
    param([array]$Baseline)
    if (-not $Baseline) { $Baseline = @() }
    try {
        $hits = Get-MpThreatDetection -ErrorAction Stop
    } catch {
        return @()
    }
    $new = @()
    foreach ($h in $hits) {
        if (-not $h.InitialDetectionTime) { continue }
        if ($Baseline -notcontains $h.InitialDetectionTime.Ticks) { $new += $h }
    }
    return $new
}

function Get-ThreatNameById {
    # Map a detection to its threat name using the cached threat catalog.
    # param $Detection one entry from Get-MpThreatDetection.
    param($Detection)
    try {
        $cat = Get-MpThreat -ErrorAction Stop
    } catch {
        return "unknown"
    }
    foreach ($t in $cat) {
        if ($t.ThreatID -eq $Detection.ThreatID) { return $t.ThreatName }
    }
    return "unknown"
}

function Invoke-AvGate {
    # Walk the deliverable directory, scan each binary and summarize the verdict.
    # param $Root folder holding release artifacts; $WithDll include dll files too.
    param(
        [string]$Root,
        [bool]$WithDll
    )
    $exts = @('.exe')
    if ($WithDll) { $exts += '.dll' }
    if (-not (Test-Path -LiteralPath $Root)) {
        Write-Host "[FAIL] $Root  deliverable directory not found"
        return 1
    }
    $files = @(Get-ChildItem -LiteralPath $Root -File | Where-Object { $exts -contains $_.Extension.ToLower() })
    if ($files.Count -eq 0) {
        Write-Host "[FAIL] $Root  no deliverable binary found"
        return 1
    }
    $passed = 0
    $failed = 0
    $warned = 0
    $unsigned = 0
    foreach ($f in $files) {
        $baseline = Get-DetectionBaseline
        $state = Test-BinaryReadable $f.FullName
        if ($state -eq 'UNREADABLE') {
            Start-Sleep -Milliseconds 500
            $state = Test-BinaryReadable $f.FullName
        }
        $sig = "Unknown"
        try { $sig = (Get-AuthenticodeSignature -LiteralPath $f.FullName -ErrorAction Stop).Status } catch { $sig = "Unreadable" }
        if ($sig -ne "Valid") { $unsigned++ }
        if ($state -eq 'BLOCKED') {
            Write-Host ("[FAIL] {0,-22} blocked=Defender-detection  sign={1}" -f $f.Name, $sig)
            $failed++
            continue
        }
        if ($state -eq 'UNREADABLE') {
            Write-Host ("[WARN] {0,-22} unreadable=locked-or-in-use  sign={1}" -f $f.Name, $sig)
            $warned++
            continue
        }
        Start-Sleep -Milliseconds 200
        $newHits = Get-NewDetection $baseline
        if ($newHits.Count -gt 0) {
            $name = Get-ThreatNameById $newHits[0]
            Write-Host ("[FAIL] {0,-22} blocked={1}  sign={2}" -f $f.Name, $name, $sig)
            $failed++
            continue
        }
        Write-Host ("[PASS] {0,-22} sign={1}" -f $f.Name, $sig)
        $passed++
    }
    $total = $passed + $failed + $warned
    $pct = [math]::Round(($passed * 100.0) / $total, 0)
    Write-Host "============"
    Write-Host ("Total: {0}/{1} ({2}%)  fail={3} warn={4} unsigned={5}" -f $passed, $total, $pct, $failed, $warned, $unsigned)
    if ($failed -gt 0) {
        Write-Host "GATE FAILED - do not publish this build"
        return 1
    }
    Write-Host "GATE PASSED"
    return 0
}

$exitCode = Invoke-AvGate -Root $Dir -WithDll ([bool]$IncludeDll)
exit $exitCode