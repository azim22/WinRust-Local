param(
 [string]$InstallerPath,
 [ValidatePattern('^[a-fA-F0-9]{64}$')][string]$ApprovedSha256,
 [Parameter(Mandatory=$true)][string]$OutputDirectory,
 [switch]$ValidateOnly
)
$ErrorActionPreference='Stop'
[Console]::OutputEncoding=[System.Text.UTF8Encoding]::new()
Add-Type -AssemblyName System.Windows.Forms
Add-Type @'
using System;using System.Text;using System.Runtime.InteropServices;
public static class LoadObserve {
 [StructLayout(LayoutKind.Sequential)] public struct RECT{public int L,T,R,B;}
 [StructLayout(LayoutKind.Sequential)] public struct APPBARDATA{public uint cbSize;public IntPtr hWnd;public uint uCallbackMessage,uEdge;public RECT rc;public IntPtr lParam;}
 public delegate bool EnumProc(IntPtr h,IntPtr l);
 [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc p,IntPtr l);
 [DllImport("user32.dll")] public static extern IntPtr GetShellWindow();
 [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h,out uint id);
 [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
 [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h,out RECT r);
 [DllImport("user32.dll")] public static extern bool SystemParametersInfo(uint a,uint b,out RECT r,uint f);
 [DllImport("user32.dll",CharSet=CharSet.Unicode)]public static extern int GetClassName(IntPtr h,StringBuilder s,int n);
 [DllImport("shell32.dll")] public static extern UIntPtr SHAppBarMessage(uint d,ref APPBARDATA a);
 public static uint ExplorerPID(){uint id;GetWindowThreadProcessId(GetShellWindow(),out id);return id;}
 public static string[] Snapshot(uint explorer,uint topbar){RECT w;SystemParametersInfo(48,0,out w,0);string native="missing",bar="missing";EnumWindows((h,l)=>{uint id;GetWindowThreadProcessId(h,out id);if(id==explorer||id==topbar){var s=new StringBuilder(100);GetClassName(h,s,100);RECT r;GetWindowRect(h,out r);string val=(IsWindowVisible(h)?"visible":"hidden")+":"+r.L+","+r.T+","+r.R+","+r.B;if(id==explorer&&s.ToString()=="Shell_TrayWnd")native=val;if(id==topbar&&s.ToString()=="topbar")bar=val;}return true;},IntPtr.Zero);APPBARDATA a=new APPBARDATA();a.cbSize=(uint)Marshal.SizeOf(a);return new[]{w.L+","+w.T+","+w.R+","+w.B,native,bar,SHAppBarMessage(4,ref a).ToUInt64().ToString()};}
}
'@
$d=[IO.Path]::GetFullPath($OutputDirectory)
if(Test-Path -LiteralPath $d){throw 'Output directory must be new; no test results will be overwritten'}
New-Item -ItemType Directory -Path $d | Out-Null
$compiler=Join-Path $env:WINDIR 'Microsoft.NET\Framework64\v4.0.30319\csc.exe'
if(!(Test-Path -LiteralPath $compiler)){throw '64-bit .NET Framework compiler unavailable'}
$fixture=Join-Path $d 'WinRustLoadFixture.exe'
$source=Join-Path $PSScriptRoot 'TaskbarLoadFixture.cs'
& $compiler /nologo /target:winexe /optimize+ /r:System.Windows.Forms.dll /r:System.Drawing.dll "/out:$fixture" $source
if($LASTEXITCODE -or !(Test-Path -LiteralPath $fixture)){throw 'Fixture compile failed'}
if($ValidateOnly){'Fixture compiled: validate-only, nothing launched';return}
if(!$InstallerPath -or !$ApprovedSha256){throw 'Specify exact reviewed installer and its SHA-256'}
$exe=(Resolve-Path -LiteralPath $InstallerPath).Path
if((Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash.ToLower() -ne $ApprovedSha256.ToLowerInvariant()){throw 'Installer SHA-256 mismatch'}
if([System.Windows.Forms.SystemInformation]::PowerStatus.PowerLineStatus -ne 'Online'){throw 'AC power required'}
if([System.Windows.Forms.Screen]::AllScreens.Count -ne 1){throw 'Geometry fixture requires exactly one display'}
$meta=@{ fixture_sha256=(Get-FileHash -LiteralPath $fixture -Algorithm SHA256).Hash.ToLower(); source_sha256=(Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash.ToLower(); installer_sha256=$ApprovedSha256.ToLowerInvariant(); processor_count=[Environment]::ProcessorCount; os_version=[Environment]::OSVersion.Version.ToString(); started_utc=[DateTime]::UtcNow.ToString('o') }
$meta | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $d 'run-metadata.json') -Encoding utf8
if(Get-Process topbar,WinRust,WinRustLoadFixture -ErrorAction SilentlyContinue){throw 'Existing trial or fixture active'}
$shellPid=[LoadObserve]::ExplorerPID()
$ep=if($shellPid){Get-Process -Id $shellPid -ErrorAction SilentlyContinue}else{$null}
if(-not $ep -or $ep.ProcessName -ne 'explorer' -or $ep.SessionId -ne (Get-Process -Id $PID).SessionId){throw 'Native Explorer shell absent'}
$before=[LoadObserve]::Snapshot([uint32]$ep.Id,0)
'Before: '+($before -join ' | ')
if($before[1] -eq 'missing'){throw 'Native taskbar absent'}
function Measure-Phase([string]$name,[uint32]$barpid){
 if([System.Windows.Forms.SystemInformation]::PowerStatus.PowerLineStatus -ne 'Online'){throw 'AC power disconnected'}
 $out=Join-Path $d ($name+'-fixture.txt');$csv=Join-Path $d ($name+'-samples.csv')
 if((Test-Path -LiteralPath $out) -or (Test-Path -LiteralPath $csv)){throw 'Output exists'}
 $f=Start-Process -FilePath $fixture -ArgumentList ('"'+$out+'"') -PassThru
 $rows=@();$sw=[Diagnostics.Stopwatch]::StartNew()
 while(!$f.HasExited -and $sw.Elapsed.TotalSeconds -lt 65){
  $exp=Get-Process -Id $ep.Id -ErrorAction SilentlyContinue
  $bar=if($barpid){Get-Process -Id $barpid -ErrorAction SilentlyContinue}else{$null}
  $fp=Get-Process -Id $f.Id -ErrorAction SilentlyContinue
  $s=[LoadObserve]::Snapshot([uint32]$ep.Id,$barpid)
  $rows += [pscustomobject]@{ms=[math]::Round($sw.Elapsed.TotalMilliseconds);work=$s[0];native=$s[1];bar=$s[2];auto=$s[3];explorer_cpu=$exp.CPU;explorer_ws=$exp.WorkingSet64;bar_cpu=$bar.CPU;bar_ws=$bar.WorkingSet64;bar_private=$bar.PrivateMemorySize64;bar_responding=$bar.Responding;fixture_cpu=$fp.CPU;fixture_ws=$fp.WorkingSet64;power=[System.Windows.Forms.SystemInformation]::PowerStatus.PowerLineStatus}
  Start-Sleep -Milliseconds 700
 }
 $rows | Export-Csv -LiteralPath $csv -NoTypeInformation
 if(!$f.HasExited){throw 'Fixture exceeded bounded deadline; not starting another phase'}
 if(!(Test-Path -LiteralPath $out)){throw 'Fixture did not produce result'}
 $summary=Get-Content -LiteralPath $out -TotalCount 10
 $name+': '+($summary -join '; ')
 if($summary -notcontains 'power=Online'){throw 'Fixture aborted on power transition'}
 if($summary -notcontains 'opened=13' -or $summary -notcontains 'closed=13' -or $summary -notcontains 'maximized=5'){throw 'Fixture did not complete the intended window actions'}
 if($barpid -and @($rows | Where-Object {$_.bar_responding -ne $true}).Count -gt 0){throw 'Panel unresponsive or missing during workload; inspect sample CSV'}
 & (Join-Path $PSScriptRoot 'Test-TaskbarGeometry.ps1') -SamplesCsv $csv -FixtureLog $out -Phase $name
 $rows | Group-Object work,native,bar,auto | Sort-Object Count -Descending | Select-Object Count,Name | Format-Table -AutoSize
}
Measure-Phase 'stock' 0
Start-Sleep -Seconds 3
if([System.Windows.Forms.SystemInformation]::PowerStatus.PowerLineStatus -ne 'Online'){throw 'AC power disconnected'}
$p=Start-Process -FilePath $exe -ArgumentList @('try','2') -Verb RunAs -PassThru
$phaseError=$null
try {
 $bar=$null
 for($i=0;$i -lt 15;$i++){Start-Sleep -Seconds 1;$bar=Get-Process topbar -ErrorAction SilentlyContinue;if($bar){break}}
 if(!$bar){throw 'WinRust did not start'}
 Start-Sleep -Seconds 4
 Measure-Phase 'winrust' ([uint32]$bar.Id)
} catch { $phaseError=$_ } finally {
 if(!$p.WaitForExit(145000)){throw 'Trial exceeded deadline; do not start another trial'}
}
'Trial exit code '+$p.ExitCode
$after=[LoadObserve]::Snapshot([uint32]$ep.Id,0)
'After: '+($after -join ' | ')
$restored=(($before -join '|') -eq ($after -join '|'))
'Stock restoration matches: '+$restored
if($p.ExitCode -ne 0 -or !$restored -or (Get-Process topbar,WinRust,WinRustLoadFixture -ErrorAction SilentlyContinue)){throw 'Trial or restoration failed; do not retry blindly'}
if($phaseError){throw $phaseError}
'Processes:'
Get-Process explorer,topbar,WinRust,WinRustLoadFixture -ErrorAction SilentlyContinue | Format-Table ProcessName,Id,SessionId
