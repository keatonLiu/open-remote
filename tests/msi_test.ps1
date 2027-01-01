# Installs, updates and removes OpenRemote for real. Only for a computer that is thrown away afterwards: it ends the running
# OpenRemote and changes its settings.
param(
    [Parameter(Mandatory)] [string]$Msi,          # this version
    [Parameter(Mandatory)] [string]$Next,         # the same with a higher number
    [Parameter(Mandatory)] [string]$Portable,     # a folder with a copy that is not installed
    [Parameter(Mandatory)] [string]$ScriptWriter, # update_script_test.exe
    [string]$Logs = (Join-Path ([IO.Path]::GetTempPath()) "msi_test")
)
$ErrorActionPreference = "Stop"
if (-not $env:CI) { throw "Not on a computer in use" }
$Msi, $Next, $Portable, $ScriptWriter = $Msi, $Next, $Portable, $ScriptWriter | ForEach-Object { (Resolve-Path $_).Path }
$Logs = (New-Item -ItemType Directory -Force -Path $Logs).FullName

$failed = 0
function Check([string]$what, $ok) {
    Write-Host ("{0}  {1}" -f $(if ($ok) { "ok  " } else { "FAIL" }), $what)
    if (-not $ok) { $script:failed++ }
}
function Until([scriptblock]$what, [int]$seconds = 20) {
    $end = (Get-Date).AddSeconds($seconds)
    do { if (& $what) { return $true }; Start-Sleep -Milliseconds 200 } while ((Get-Date) -lt $end)
    return $false
}
$run = 0
function Msiexec([string]$arguments) {
    $script:run++
    $p = Start-Process msiexec.exe -PassThru -ArgumentList "$arguments /norestart /l*v `"$(Join-Path $Logs "$script:run.log")`""
    $null = $p.Handle # or there is no exit code
    if (-not $p.WaitForExit(120000)) { $p.Kill(); throw "msiexec $arguments does not end" }
    Write-Host "      msiexec $arguments -> $($p.ExitCode)"
    return $p.ExitCode
}
function Running([string]$exe) { @(Get-Process OpenRemote -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $exe }) }
# Windows Installer lists what it installs for one user there as well
function Entries { @(Get-ItemProperty "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\*", "HKLM:\Software\Microsoft\Windows\CurrentVersion\Uninstall\*" -ErrorAction SilentlyContinue | Where-Object DisplayName -eq "OpenRemote") }
function Listed([string]$file) { # in the apps of Windows, once and as the version of this file
    $all = @(Entries); $want = VersionOf $file
    if ($all.Count -ne 1 -or $all[0].DisplayVersion -ne $want) { Write-Host "      wanted $want, listed: $($all | ForEach-Object { "$($_.DisplayVersion) $($_.PSPath)" })" }
    return $all.Count -eq 1 -and $all[0].DisplayVersion -eq $want
}
function Goodbyes { @(Select-String -Path (Join-Path $env:LOCALAPPDATA "OpenRemote\openremote.log") -SimpleMatch "Ended OpenRemote" -ErrorAction SilentlyContinue).Count }
function RunLine { (Get-ItemProperty "HKCU:\Software\Microsoft\Windows\CurrentVersion\Run" -ErrorAction SilentlyContinue).OpenRemote }
function Rule { @(Get-NetFirewallRule -DisplayName OpenRemote -ErrorAction SilentlyContinue | Get-NetFirewallApplicationFilter).Program }

$settings = "HKCU:\Software\OpenRemote\Client_default"
New-Item -Force $settings | Out-Null
Set-ItemProperty $settings server_host "127.0.0.1" # nobody is to hear of this computer
Set-ItemProperty $settings auto_update "false"
$dir = Join-Path $env:LOCALAPPDATA "Programs\OpenRemote"; $exe = Join-Path $dir "OpenRemote.exe"
$desktop = Join-Path ([Environment]::GetFolderPath("Desktop")) "OpenRemote.lnk"
$menu = Join-Path ([Environment]::GetFolderPath("Programs")) "OpenRemote.lnk"
$installer = New-Object -ComObject WindowsInstaller.Installer
function VersionOf([string]$file) {
    $db = $installer.OpenDatabase($file, 0)
    $view = $db.OpenView("SELECT ``Value`` FROM ``Property`` WHERE ``Property``='ProductVersion'")
    $null = $view.Execute(); $r = $view.Fetch(); $null = $view.Close()
    return [string]$r.StringData(1)
}

Write-Host "== Install while a copy from a folder is running"
$old = Join-Path $Portable "OpenRemote.exe"
Start-Process $old "--background"
Check "the copy runs" (Until { (Running $old).Count -eq 1 })
Check "it listens" (Until { [IO.File]::Exists("\\.\pipe\OpenRemote_IPC_default") } 60)
Start-Sleep 1
$id = (Get-ItemProperty $settings).device_id
Check "installed" ((Msiexec "/i `"$Msi`" /qn") -eq 0)
$log = Get-Content (Join-Path $Logs "$run.log") -Raw
$set = $log.IndexOf("Adding ROOTDRIVE property")
Check "the drives are not searched for free space" ($set -gt 0 -and $set -lt $log.IndexOf("Doing action: CostInitialize"))
Check "the copy has ended, by itself" ((Running $old).Count -eq 0 -and (Goodbyes) -eq 1)
Check "the installed one runs" (Until { (Running $exe).Count -eq 1 })
Start-Sleep 4
Check "it keeps running" ((Running $exe).Count -eq 1)
Check "it listens" (Until { [IO.File]::Exists("\\.\pipe\OpenRemote_IPC_default") } 60)
$modules = (Running $exe)[0].Modules
Check "with its own runtime" (@($modules | Where-Object { $_.ModuleName -match "^(msvcp140|vcruntime140)" -and -not $_.FileName.StartsWith($dir) }).Count -eq 0)
Check "same computer as before ($id)" ($id -and (Get-ItemProperty $settings).device_id -eq $id)
Check "starts with Windows from its new place" ((RunLine) -like "`"$exe`"*")
Check "shortcuts" ((Test-Path $desktop) -and (Test-Path $menu))
Check "listed once, with this version" (Listed $Msi)

Write-Host "== An update that fails half-way"
$broken = Join-Path $Logs "broken.msi"
Copy-Item $Next $broken
$db = $installer.OpenDatabase($broken, 1)
foreach ($sql in "INSERT INTO ``CustomAction`` (``Action``, ``Type``, ``Target``) VALUES ('Fail', 19, 'Fails on purpose')",
                 "INSERT INTO ``InstallExecuteSequence`` (``Action``, ``Sequence``) VALUES ('Fail', 6599)") { # just before InstallFinalize
    $view = $db.OpenView($sql); $null = $view.Execute(); $null = $view.Close()
}
$null = $db.Commit()
$view = $db = $null; [GC]::Collect(); [GC]::WaitForPendingFinalizers() # closes the file
$was = (Running $exe)[0].Id
$ps = Join-Path $Logs "apply_broken.ps1"
& $ScriptWriter --write $was $broken $exe (Join-Path $Logs "broken.log") $ps
powershell.exe -NoProfile -ExecutionPolicy Bypass -File $ps
Check "it did fail, after the old version was removed" ((Get-Content (Join-Path $Logs "broken.log") -Raw) -match "(?s)FileRemove\(.*Fails on purpose")
Check "the old version is back and runs" (Until { (Running $exe).Count -eq 1 -and (Running $exe)[0].Id -ne $was })
Check "listed once, with the old version" (Listed $Msi)
Check "its shortcuts and the start with Windows are back" ((Test-Path $desktop) -and (Test-Path $menu) -and (RunLine) -like "`"$exe`"*")
Remove-Item $broken

Write-Host "== Update as the program does it, without a desktop shortcut"
Remove-Item $desktop
$was = (Running $exe)[0].Id
$ps = Join-Path $Logs "apply_update.ps1"
& $ScriptWriter --write $was $Next $exe (Join-Path $Logs "update.log") $ps
Check "script written" ($LASTEXITCODE -eq 0)
powershell.exe -NoProfile -ExecutionPolicy Bypass -File $ps
Check "another process runs" (Until { (Running $exe).Count -eq 1 -and (Running $exe)[0].Id -ne $was })
Check "listed once, with the new version" (Listed $Next)
Check "the desktop shortcut stays away, the other one is there" (-not (Test-Path $desktop) -and (Test-Path $menu))
Check "still starts with Windows" ((RunLine) -like "`"$exe`"*")

Write-Host "== An older version is refused"
$was = (Running $exe)[0].Id
Check "refused" ((Msiexec "/i `"$Msi`" /qn") -ne 0)
Check "nothing was ended" ((Running $exe).Count -eq 1 -and (Running $exe)[0].Id -eq $was)

Write-Host "== Remove, with the system service and the firewall rule"
Check "the firewall lets it through" (Until { (Rule) -contains $exe })
$p = Start-Process (Join-Path $dir "openremote_service.exe") "--install `"$exe`"" -PassThru -Wait
Check "system service installed" (Until { (Get-Service OpenRemoteService -ErrorAction SilentlyContinue).Status -eq "Running" })
Check "removed" ((Msiexec "/x `"$Next`" /qb!-") -eq 0)
Check "nothing runs" ((Running $exe).Count -eq 0)
Check "files gone" (-not (Test-Path $dir))
Check "shortcut gone" (-not (Test-Path $menu))
Check "no start with Windows" (-not (RunLine))
Check "service gone" (-not (Get-Service OpenRemoteService -ErrorAction SilentlyContinue) -and -not (Test-Path "$env:ProgramFiles\OpenRemote"))
Check "firewall rule gone" (-not (Rule))
Check "not listed any more" (@(Entries).Count -eq 0)
Check "settings kept" ((Get-ItemProperty $settings).device_id -eq $id)

Write-Host "== In a folder of one's own choice, over a copy that was unpacked there"
$dir = Join-Path $env:PUBLIC "我的 程序\远程"; $exe = Join-Path $dir "OpenRemote.exe"
New-Item -ItemType Directory -Force -Path $dir | Out-Null
Set-Content $exe "not a program"; (Get-Item $exe).LastWriteTime = (Get-Date).AddYears(1)
Start-Process $old "--background" # and while another copy is only just starting
Check "installed" ((Msiexec "/i `"$Msi`" /qn INSTALLFOLDER=`"$dir`"") -eq 0)
Check "the other copy has ended" ((Running $old).Count -eq 0)
Check "runs there" (Until { (Running $exe).Count -eq 1 })
Check "updated" ((Msiexec "/i `"$Next`" /qn NOSTART=1") -eq 0)
Check "listed once, with the new version" (Listed $Next)
Check "in the same folder" ((Get-Item $exe).Length -gt 1MB)
Check "not in the usual one" (-not (Test-Path (Join-Path $env:LOCALAPPDATA "Programs\OpenRemote")))
Check "not started if not wanted" ((Running $exe).Count -eq 0)
Check "removed" ((Msiexec "/x `"$Next`" /qn") -eq 0)
Check "only the folder from before is left" ((Test-Path $dir) -and @(Get-ChildItem $dir -Force).Count -eq 0)

Remove-Item -Recurse -Force "HKCU:\Software\OpenRemote"
Write-Host $(if ($failed) { "$failed failed, logs in $Logs" } else { "all ok" })
exit [int]($failed -gt 0)
