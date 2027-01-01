$ErrorActionPreference="Continue"
Add-Type -AssemblyName System.Drawing,System.Windows.Forms
Add-Type @"
using System;using System.Runtime.InteropServices;
public class U{[DllImport("user32.dll")]public static extern bool SetProcessDPIAware();[DllImport("user32.dll")]public static extern bool SetCursorPos(int x,int y);[DllImport("user32.dll")]public static extern void mouse_event(uint f,uint x,uint y,uint d,IntPtr e);[DllImport("user32.dll")]public static extern bool MoveWindow(IntPtr h,int x,int y,int w,int t,bool r);[DllImport("user32.dll")]public static extern bool SetForegroundWindow(IntPtr h);}
"@
[U]::SetProcessDPIAware()|Out-Null
Set-ItemProperty HKCU:\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize AppsUseLightTheme 0 -Type DWord
New-Item -ItemType Directory -Force C:\t\L,C:\t\R,C:\t\out|Out-Null
"a"|Set-Content C:\t\L\a.txt;"b"|Set-Content C:\t\L\b.txt;"p"|Set-Content C:\t\R\pasteme.txt
$p=Start-Process .\DualPane.exe 'C:\t\L','C:\t\R' -PassThru;Start-Sleep 5;$p.Refresh()
"window: $($p.MainWindowTitle)";[U]::MoveWindow($p.MainWindowHandle,0,0,1020,720,$true)|Out-Null;[U]::SetForegroundWindow($p.MainWindowHandle)|Out-Null;Start-Sleep 1
function Shot($n){$b=New-Object Drawing.Bitmap 1024,768;$g=[Drawing.Graphics]::FromImage($b);$g.CopyFromScreen(0,0,0,0,$b.Size);$b.Save("C:\t\out\$n.png");$g.Dispose();$b.Dispose()}
function At($x,$y){[U]::SetCursorPos($x,$y)|Out-Null;Start-Sleep -m 150}
function RC($x,$y){At $x $y;[U]::mouse_event(8,0,0,0,0);[U]::mouse_event(16,0,0,0,0);Start-Sleep -m 1200}
function LC($x,$y){At $x $y;[U]::mouse_event(2,0,0,0,0);[U]::mouse_event(4,0,0,0,0);Start-Sleep -m 700}
function K($k,$ms=400){[Windows.Forms.SendKeys]::SendWait($k);Start-Sleep -m $ms}
function Files($w){"$w : $((Get-ChildItem C:\t\L).Name -join ', ')"}
. .\steps.ps1
if(!$p.HasExited){"still running";Stop-Process $p}else{"EXITED $($p.ExitCode)"}
Get-ChildItem C:\t\out\*.png|%{"PNG $($_.BaseName) $([Convert]::ToBase64String([IO.File]::ReadAllBytes($_.FullName)))"}
