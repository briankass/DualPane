Stop-Process $p; Start-Sleep 1
Remove-Item C:\t\L\*,C:\t\R\*; Copy-Item ph\* C:\t\L -Recurse
Copy-Item ffmpeg.exe C:\t\ff.exe; $p=Start-Process .\DualPane.exe 'C:\t\L','C:\t\R' -PassThru;Start-Sleep 4;$p.Refresh();[U]::MoveWindow($p.MainWindowHandle,0,0,1020,720,$true)|Out-Null;[U]::SetForegroundWindow($p.MainWindowHandle)|Out-Null;Start-Sleep 1
function Tree($w){"== $w";Get-ChildItem C:\t\L,C:\t\R -File -Recurse|%{$i=(cmd /c "C:\t\ff.exe -hide_banner -i `"$($_.FullName)`" 2>&1"|Select-String 'Duration|Video:|Audio:|rotation')-replace '^\s+','' -replace '\(.*?\)|, bitrate.*','' -join ' | ';"   $($_.FullName.Substring(5)) $($_.Length) $i"}}
function Wait-Save($n=60){for($i=0;$i -lt $n;$i++){Start-Sleep -m 700;if(!(Get-Process|?{$_.Name -match '^ffmpeg'})){break}};Start-Sleep 1}
function Drag($x1,$y1,$x2,$y2){At $x1 $y1;[U]::mouse_event(2,0,0,0,0);1..8|%{At ([int]($x1+($x2-$x1)*$_/8)) ([int]($y1+($y2-$y1)*$_/8))};[U]::mouse_event(4,0,0,0,0);Start-Sleep -m 700}
function Still($f,$n){cmd /c "C:\t\ff.exe -v error -y -ss 1 -i `"$f`" -frames:v 1 -vf scale=-2:400 C:\t\out\$n.png 2>&1"}

function Frames($f,$n){cmd /c "C:\t\ff.exe -v error -y -i `"$f`" -vf `"fps=1/2.2,scale=-2:150,tile=8x1`" -frames:v 1 C:\t\out\$n.png 2>&1"}
function List($w){"== $w";Get-ChildItem C:\t\L,C:\t\R -File -Recurse|%{"   $($_.FullName.Substring(5)) = $(Get-Content $_.FullName -EA 0)"}}
Add-Type 'using System;using System.Runtime.InteropServices;public class KB{[DllImport("user32.dll")]public static extern void keybd_event(byte k,byte s,uint f,IntPtr e);}'
function CDrag($x1,$y1,$x2,$y2){At $x1 $y1;[U]::mouse_event(2,0,0,0,0);1..8|%{At ([int]($x1+($x2-$x1)*$_/8)) ([int]($y1+($y2-$y1)*$_/8));if($_ -eq 5){[KB]::keybd_event(0x11,0,0,0)}};Start-Sleep -m 300;[U]::mouse_event(4,0,0,0,0);Start-Sleep -m 300;[KB]::keybd_event(0x11,0,2,0);Start-Sleep -m 700}
Remove-Item C:\t\L\*,C:\t\R\* -Recurse
Add-Type -AssemblyName System.Drawing; $b=New-Object Drawing.Bitmap 300,200; $b.Save('C:\t\L\photo.jpg',[Drawing.Imaging.ImageFormat]::Jpeg)
function Go($f){LC 700 450; K '^l' 400; K "$f{ENTER}" 1800}
$u=$env:USERPROFILE
function Case1($n,$nav,$dir,$x=720,$y=470){New-Item -ItemType Directory $dir -Force|Out-Null; Copy-Item C:\t\L\photo.jpg $dir -Force; Go $nav; "DBG -- $n"|Add-Content C:\t\dbg.txt -Encoding ascii; Drag 45 209 $x $y; Start-Sleep -m 700; Shot $n; K '{ESC}' 500}
function Pic($f,$w,$h,$c,$txt){$b=New-Object Drawing.Bitmap $w,$h;$g=[Drawing.Graphics]::FromImage($b);$g.Clear([Drawing.Color]::FromName($c));$g.FillEllipse([Drawing.Brushes]::Gold,$w/4,$h/4,$w/2,$h/2);$g.DrawString($txt,(New-Object Drawing.Font 'Segoe UI',([int]($h/8))),[Drawing.Brushes]::White,10,10);$b.Save($f,[Drawing.Imaging.ImageFormat]::Jpeg);$g.Dispose();$b.Dispose()}
function Clean{Remove-Item C:\t\L\*,C:\t\R\* -Recurse -Force}
function Go2{Start-Sleep -m 900; LC 200 480; K '{F5}' 1200}

Add-Type 'using System;using System.Runtime.InteropServices;public class MW{[StructLayout(LayoutKind.Sequential)]public struct R{public int l,t,r,b;}[DllImport("user32.dll",CharSet=CharSet.Unicode)]static extern IntPtr FindWindowW(string c,string t);[DllImport("user32.dll")]static extern bool IsWindowVisible(IntPtr h);[DllImport("user32.dll")]static extern bool GetWindowRect(IntPtr h,out R r);public static R Get(){R r=new R();IntPtr h=FindWindowW("#32768",null);if(h!=IntPtr.Zero&&IsWindowVisible(h))GetWindowRect(h,out r);return r;}}'
function Dim($f){$b=[Drawing.Image]::FromFile($f);$o='';try{$o=$b.GetPropertyItem(274).Value[0]}catch{};"$f $($b.Width)x$($b.Height) orientation=$o corner=$($b.GetPixel(20,$b.Height-20))";$b.Dispose()}
function Menu($n){$m=[MW]::Get();"$n menu $($m.l),$($m.t),$($m.r),$($m.b)"}

function Cell($i,$n){$m=[MW]::Get();@([int]($m.l+7+($m.r-$m.l-14)*($i+.5)/$n),($m.t+25))}
function State($n){"$n L=$((Get-ChildItem C:\t\L -Name) -join ',') R=$((Get-ChildItem C:\t\R -Name) -join ',')"}

Add-Type 'using System;using System.Collections.Generic;using System.Text;using System.Runtime.InteropServices;public class BT{public delegate bool P(IntPtr h,IntPtr l);[StructLayout(LayoutKind.Sequential)]public struct R{public int l,t,r,b;}[DllImport("user32.dll")]static extern bool EnumChildWindows(IntPtr h,P p,IntPtr l);[DllImport("user32.dll")]static extern int GetDlgCtrlID(IntPtr h);[DllImport("user32.dll")]static extern bool GetWindowRect(IntPtr h,out R r);[DllImport("user32.dll")]static extern bool IsWindowVisible(IntPtr h);public static List<int[]> Find(IntPtr m,int id){var o=new List<int[]>();EnumChildWindows(m,(h,l)=>{if(GetDlgCtrlID(h)==id&&IsWindowVisible(h)){R r;GetWindowRect(h,out r);o.Add(new[]{(r.l+r.r)/2,(r.t+r.b)/2,r.l,r.r});}return true;},IntPtr.Zero);o.Sort((a,b)=>a[0]-b[0]);return o;}}'
function B($id,$n=0){$x=[BT]::Find($p.MainWindowHandle,$id);if($x.Count -le $n){"NO BUTTON $id/$n";return};LC $x[$n][0] $x[$n][1]}
function Start2($w=1020){$script:p=Start-Process .\DualPane.exe 'C:\t\L','C:\t\R' -PassThru;Start-Sleep 4;$p.Refresh();[U]::MoveWindow($p.MainWindowHandle,0,0,$w,720,$true)|Out-Null;[U]::SetForegroundWindow($p.MainWindowHandle)|Out-Null;Start-Sleep 1}
function Titles($n){$p.Refresh();"$n title=$($p.MainWindowTitle)"}
$ini=Get-ChildItem . -Filter *.ini|select -First 1 -Expand FullName
function Fav{"FAV "+((Get-ChildItem .,$env:APPDATA\DualPane,$env:LOCALAPPDATA\DualPane -Filter *.ini -EA 0|Get-Content|Select-String '^(Folder|Right|PairName|FavoritesOnBar|ShowPreview)'|%{"$_"}) -join ' ; ')}

Add-Type 'using System;using System.Runtime.InteropServices;public class PW{[StructLayout(LayoutKind.Sequential)]public struct R{public int l,t,r,b;}[DllImport("user32.dll",CharSet=CharSet.Unicode)]public static extern IntPtr FindWindow(string c,string n);[DllImport("user32.dll")]public static extern bool IsWindowVisible(IntPtr h);[DllImport("user32.dll")]static extern bool GetWindowRect(IntPtr h,out R r);[DllImport("user32.dll")]static extern IntPtr GetDlgItem(IntPtr h,int i);public static int[] Rect(string c,int id){var h=FindWindow(c,null);if(h==IntPtr.Zero||!IsWindowVisible(h))return null;if(id>0)h=GetDlgItem(h,id);R r;GetWindowRect(h,out r);return new[]{r.l,r.t,r.r,r.b};}}'
function PB($id){$x=[PW]::Rect('DualPaneBasket',$id);if(!$x){"PANEL HIDDEN for $id";return};LC ([int](($x[0]+$x[2])/2)) ([int](($x[1]+$x[3])/2))}
function BRow($y,$cross=$false){$x=[PW]::Rect('DualPaneBasket',1);if(!$x){'PANEL HIDDEN';return};if($cross){LC ($x[2]-21) ($x[1]+$y)}else{LC ($x[0]+80) ($x[1]+$y)}}
function Bk($n){"FAV $n basket: "+((Get-ChildItem . -Filter *.ini|Get-Content|Select-String '^(Item)\d'|%{"$_"}) -join ' ; ')+" panel=$([bool][PW]::Rect('DualPaneBasket',0))"}
function Fs($n){"FAV $n files: "+((Get-ChildItem C:\t -Recurse|%{$_.FullName.Substring(5)}) -join ' ; ')}
function Seed{Clean;'a'|Set-Content C:\t\L\a.txt;'bb'*3000|Set-Content C:\t\L\b.txt;'c'|Set-Content C:\t\L\c.txt;ni -ItemType Directory C:\t\L\Sub|Out-Null;'aa'|Set-Content C:\t\L\Sub\a.txt;'z'*9000|Set-Content C:\t\L\Sub\z.txt;ni -ItemType Directory C:\t\R\Dest|Out-Null;'r'|Set-Content C:\t\R\r.txt;K '{F5}' 900}

Add-Type 'using System;using System.Runtime.InteropServices;public class WP{[DllImport("user32.dll",CharSet=CharSet.Unicode)]public static extern bool SystemParametersInfoW(int a,int b,string c,int d);[DllImport("user32.dll")]public static extern void mouse_event(uint f,uint x,uint y,int d,UIntPtr e);[DllImport("user32.dll",CharSet=CharSet.Unicode)]public static extern IntPtr SendMessageTimeoutW(IntPtr h,uint m,IntPtr w,string l,uint f,uint t,out IntPtr r);}'
$ph=(Resolve-Path ph).Path
Copy-Item "$ph\forest.jpg","$ph\white.png" C:\t
function Wall($f){[WP]::SystemParametersInfoW(20,0,$f,3)|Out-Null}
function Wheel($n){1..$n|%{[WP]::mouse_event(0x800,0,0,-120,[UIntPtr]::Zero);Start-Sleep -m 120}}
$inif=(Get-ChildItem . -Filter *.ini|select -First 1).FullName
Add-Type 'using System;using System.Runtime.InteropServices;public class INI{[DllImport("kernel32.dll",CharSet=CharSet.Unicode)]public static extern bool WritePrivateProfileStringW(string s,string k,string v,string f);}'
$sec='DualPane'
function Cfg($k,$v){[INI]::WritePrivateProfileStringW($sec,$k,$v,$inif)|Out-Null}
function Quit{[U]::SetForegroundWindow($p.MainWindowHandle)|Out-Null;$p.CloseMainWindow()|Out-Null;Start-Sleep 2;if(!$p.HasExited){Stop-Process $p}}
Seed; 1..40|%{"$_"|Set-Content ("C:\t\L\file {0:d2}.txt" -f $_)}
function Done{"FAV sec=$sec glass: "+((Get-Content $inif|Select-String '^Glass'|%{"$_"}) -join ' ; ');"alive: $(!(Get-Process -Id $p.Id).HasExited)"}
Quit; Clean; $qsid=1011
$u=$env:USERPROFILE; $q="$u\Downloads\Quick Share"; $mon=(Get-Date).ToString('yyyy')+'\'+(Get-Date).ToString('MMMM')
ni -ItemType Directory $q -Force|Out-Null
ni -ItemType Directory "$u\Pictures\From phone\$mon" -Force|Out-Null
Pic "$u\Pictures\From phone\$mon\cake.jpg" 300 200 'Navy' 'old cake'
'browser'|Set-Content "$u\Downloads\setup.zip"
function Phone{Pic "$q\beach-1.jpg" 800 600 'Teal' 'b1';Pic "$q\beach-2.jpg" 640 480 'Teal' 'b2';Pic "$q\cake.jpg" 640 480 'Maroon' 'new cake';Pic "$q\screenshot.png" 200 200 'Gray' 's';Copy-Item "$ph\a.mp4" "$q\waves.mp4";(Get-Item "$q\waves.mp4").CreationTime=Get-Date;'pdf'*4000|Set-Content "$q\lease.pdf";'z'|Set-Content "$q\backup.zip"}
function Tr($n){"FAV $n : "+((Get-ChildItem $q,"$u\Pictures","$u\Videos","$u\Documents","$u\Music" -Recurse -File -EA 0|%{$_.FullName.Substring($u.Length+1)+"="+$_.Length}) -join ' ; ')+" || dirs: "+((Get-ChildItem "$u\Pictures","$u\Videos","$u\Documents" -Recurse -Directory -EA 0|%{$_.FullName.Substring($u.Length+1)}) -join ' ; ')}
function W($c,$id){$x=[PW]::Rect($c,$id);if(!$x){"FAV NOWIN $c $id";return};LC ([int](($x[0]+$x[2])/2)) ([int](($x[1]+$x[3])/2))}
function SW1($id){W 'DualPaneInboxSort' $id}
function SF($id){W 'DualPaneSortFolders' $id}
function Row($n,$dx=20){$x=[PW]::Rect('DualPaneInboxSort',0);LC ($x[0]+8+24+$dx) ($x[1]+31+90+3+13+27*$n)}
function MenuItem($n){1..$n|%{K '{DOWN}' 80};K '{ENTER}' 1500}
function QS{B $qsid; Start-Sleep -m 300}
Quit; Cfg SortQuickShareAlways 1; Cfg SortPhotosTo 'X:\gone\photos'; Start2; Phone; Start-Sleep 9; Shot h1; Tr nodrive; Done
