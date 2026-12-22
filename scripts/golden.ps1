<#
.SYNOPSIS
  Golden check: run zxrun over fixed scenarios (scripts/golden-scenarios.txt), SHA-256 every output.
.DESCRIPTION
  scripts\golden.ps1 [-Generate] [-ZxRun path\to\zxrun.exe]
  scripts\golden.ps1 -Nes [-Generate] [-ZxRun path\to\nesrun.exe]     the same for the NES
  Without -Generate the hashes are compared with Tests/golden/golden.sha256 (exit code 1 on a mismatch).
  With -Generate that file is (re)written. See Tests/golden/README.md.
#>
param(
  [string]$ZxRun = "",
  [switch]$Generate,
  [switch]$Nes
)
$ErrorActionPreference = "Stop"
# also accept the bash-style spelling: golden.ps1 --generate <path>
$rest = @($args)
foreach ($a in $rest) { if ($a -eq "--generate") { $Generate = $true } elseif ($a -eq "--nes") { $Nes = $true } elseif (-not $ZxRun) { $ZxRun = $a } }
# The runner, and its scenario list, hash list and output folder.
$runner = "zxrun"; $goldenName = "golden.sha256"; $scenName = "golden-scenarios.txt"; $workName = "golden"
if ($Nes) { $runner = "nesrun"; $goldenName = "golden-nes.sha256"; $scenName = "golden-nes-scenarios.txt"; $workName = "golden-nes" }

$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
if (-not $ZxRun) {
  $cands = @(Get-ChildItem -Path "out/build" -Recurse -Filter "$runner.exe" -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending)
  if ($cands.Count -gt 0) { $ZxRun = $cands[0].FullName }
}
if (-not $ZxRun -or -not (Test-Path $ZxRun)) { Write-Error "$runner binary not found; pass -ZxRun <path>"; exit 2 }
$ZxRun = (Resolve-Path $ZxRun).Path
$golden = Join-Path $root "Tests/golden/$goldenName"
$work = Join-Path $root "out/$workName"
$latin1 = [Text.Encoding]::GetEncoding(28591)
$pngHash = Join-Path (Split-Path -Parent $ZxRun) "pnghash.exe"
if (-not (Test-Path $pngHash) -and $Nes) {   # built with zxrun-cli, in another folder
  $found = @(Get-ChildItem -Path "out/build" -Recurse -Filter "pnghash.exe" -ErrorAction SilentlyContinue)
  if ($found.Count -gt 0) { $pngHash = $found[0].FullName }
}
if (-not (Test-Path $pngHash)) { Write-Error "pnghash.exe not found next to $runner (build the pnghash target)"; exit 2 }

function Quote-Arg([string]$a) {
  if ($a.Length -gt 0 -and $a -notmatch '[\s"]') { return $a }
  $s = [Text.StringBuilder]::new('"')
  $bs = 0
  foreach ($c in $a.ToCharArray()) {
    if ($c -eq '\') { $bs++ }
    elseif ($c -eq '"') { [void]$s.Append('\', $bs * 2 + 1); [void]$s.Append('"'); $bs = 0 }
    else { [void]$s.Append('\', $bs); $bs = 0; [void]$s.Append($c) }
  }
  [void]$s.Append('\', $bs * 2); [void]$s.Append('"')
  return $s.ToString()
}

function Run-Scenario([string]$name, [string[]]$scArgs) {
  $dir = Join-Path $work $name
  New-Item -ItemType Directory -Force $dir | Out-Null
  $dirFwd = "out/$workName/$name"
  $line = ($scArgs | ForEach-Object { Quote-Arg ($_.Replace('@OUT@', $dirFwd)) }) -join ' '
  $psi = [Diagnostics.ProcessStartInfo]::new($ZxRun, $line)
  $psi.WorkingDirectory = $root
  $psi.UseShellExecute = $false
  $psi.RedirectStandardOutput = $true
  $psi.RedirectStandardError = $true
  $p = [Diagnostics.Process]::Start($psi)
  $errTask = $p.StandardError.ReadToEndAsync()
  $ms = [IO.MemoryStream]::new()
  $p.StandardOutput.BaseStream.CopyTo($ms)
  $p.WaitForExit()
  $err = $errTask.Result
  if ($p.ExitCode -ne 0) { Write-Warning "$name exited with $($p.ExitCode)" }
  if ($err) { [IO.File]::WriteAllText((Join-Path $dir "stderr.txt"), $err) }
  $text = $latin1.GetString($ms.ToArray()).Replace("`r", "")
  $kept = ($text -split "`n") | Where-Object { $_ -notmatch '^\d+ frames in [\d.]+s ' }
  $out = ($kept -join "`n")
  # split leaves a trailing empty element after the final newline: keep exactly the original line structure
  [IO.File]::WriteAllBytes((Join-Path $dir "stdout.txt"), $latin1.GetBytes($out))
  $files = Get-ChildItem -Path $dir -Recurse -File | Where-Object { $_.Extension -ne ".zxstate" -and $_.Extension -ne ".nesstate" }
  $res = @()
  foreach ($f in $files) {
    $rel = $f.FullName.Substring($dir.Length + 1).Replace('\', '/')
    $target = $f.FullName
    if ($f.Extension -eq ".png") {   # PNGs are hashed by decoded pixels (the encoder differs per platform)
      $target = $f.FullName + ".raw"
      & $pngHash $f.FullName $target
      if ($LASTEXITCODE -ne 0) { Write-Warning "cannot decode $name/$rel" }
    }
    $res += [pscustomobject]@{ Key = "$name/$rel"; Hash = (Get-FileHash -Algorithm SHA256 $target).Hash.ToLower() }
    if ($target -ne $f.FullName) { Remove-Item $target }
  }
  return $res
}

if (Test-Path $work) { Remove-Item -Recurse -Force $work }
New-Item -ItemType Directory -Force $work | Out-Null

# parse scenarios
$scen = [ordered]@{}
$skipped = @{}
$cur = $null
foreach ($raw in [IO.File]::ReadAllLines((Join-Path $root "scripts/$scenName"))) {
  $l = $raw.TrimEnd("`r")
  if ($l -eq "" -or $l.StartsWith("#")) { continue }
  if ($l -match '^\[(.+)\]$') { $cur = $Matches[1]; $scen[$cur] = [Collections.Generic.List[string]]::new(); continue }
  if ($l.StartsWith("?require ")) {
    $req = $l.Substring(9)
    if (-not (Test-Path (Join-Path $root $req))) { Write-Host "skipping $cur (missing $req)"; $skipped[$cur] = $true; $scen.Remove($cur); $cur = $null }
    continue
  }
  if ($cur) { $scen[$cur].Add($l) }
}

$all = @()
foreach ($name in $scen.Keys) {
  Write-Host "running $name"
  $all += Run-Scenario $name $scen[$name].ToArray()
}
$ord = [StringComparer]::Ordinal
# keep file order of scenarios, ordinal order of files inside a scenario
$lines = New-Object Collections.Generic.List[string]
foreach ($name in $scen.Keys) {
  $keys = @($all | Where-Object { $_.Key.StartsWith("$name/") } | ForEach-Object { $_.Key })
  [Array]::Sort($keys, $ord)
  foreach ($k in $keys) { $h = ($all | Where-Object { $_.Key -ceq $k }).Hash; $lines.Add("$k  $h") }
}

if ($Generate) {
  [IO.File]::WriteAllText($golden, (($lines -join "`n") + "`n"), [Text.UTF8Encoding]::new($false))
  Write-Host "wrote $golden ($($lines.Count) entries)"
  exit 0
}

if (-not (Test-Path $golden)) { Write-Error "$golden missing; run with -Generate"; exit 2 }
$want = @{}; $wantOrder = @()
foreach ($l in [IO.File]::ReadAllLines($golden)) {
  if ($l.Trim() -eq "") { continue }
  $i = $l.IndexOf("  "); $k = $l.Substring(0, $i); $want[$k] = $l.Substring($i + 2); $wantOrder += $k
}
$got = @{}
foreach ($l in $lines) { $i = $l.IndexOf("  "); $got[$l.Substring(0, $i)] = $l.Substring($i + 2) }
$bad = 0
foreach ($k in $wantOrder) {
  $sc = $k.Split('/')[0]
  if ($skipped.ContainsKey($sc)) { continue }
  if (-not $got.ContainsKey($k)) { Write-Host "MISSING  $k"; $bad++ }
  elseif ($got[$k] -ne $want[$k]) { Write-Host "MISMATCH $k"; Write-Host "   golden $($want[$k])"; Write-Host "   actual $($got[$k])"; $bad++ }
}
foreach ($k in $got.Keys) { if (-not $want.ContainsKey($k)) { Write-Host "EXTRA    $k (not in golden)"; $bad++ } }
if ($bad -eq 0) { Write-Host "golden: all hashes match"; exit 0 }
Write-Host "golden: $bad difference(s)"
exit 1
