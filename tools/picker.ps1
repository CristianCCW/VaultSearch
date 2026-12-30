# Drives the real Windows folder picker of the windowless program with an invented folder. Opens no browser.
$ErrorActionPreference='Stop'
Set-Location (Split-Path $PSScriptRoot)
$base=Join-Path (Resolve-Path build-direct).Path ("picker-"+[guid]::NewGuid().ToString('N').Substring(0,8))
$folder=Join-Path $base 'Chosen folder'
[void](New-Item -ItemType Directory $folder)
Set-Content (Join-Path $folder 'Note.txt') 'Invented note.'
Add-Type @"
using System; using System.Text; using System.Runtime.InteropServices; using System.Collections.Generic;
public static class Pick {
 public delegate bool Each(IntPtr h,IntPtr l);
 [DllImport("user32.dll")] static extern bool EnumWindows(Each e,IntPtr l);
 [DllImport("user32.dll")] static extern bool EnumChildWindows(IntPtr p,Each e,IntPtr l);
 [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h,out uint pid);
 [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr h,StringBuilder s,int n);
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern int GetWindowText(IntPtr h,StringBuilder s,int n);
 [DllImport("user32.dll")] static extern int GetDlgCtrlID(IntPtr h);
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern IntPtr SendMessage(IntPtr h,int m,IntPtr w,string l);
 [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h,int m,IntPtr w,IntPtr l);
 static string Class(IntPtr h){var s=new StringBuilder(200);GetClassName(h,s,200);return s.ToString();}
 public static string Title(IntPtr h){var s=new StringBuilder(300);GetWindowText(h,s,300);return s.ToString();}
 public static IntPtr Dialog(int pid){IntPtr r=IntPtr.Zero;EnumWindows((h,l)=>{uint p;GetWindowThreadProcessId(h,out p);if(p==pid&&IsWindowVisible(h)&&Class(h)=="#32770"){r=h;return false;}return true;},IntPtr.Zero);return r;}
 public static IntPtr Edit(IntPtr d){IntPtr r=IntPtr.Zero;EnumChildWindows(d,(h,l)=>{if(Class(h)=="Edit"&&GetDlgCtrlID(h)==1152){r=h;return false;}return true;},IntPtr.Zero);return r;}
 public static IntPtr Ok(IntPtr d){IntPtr r=IntPtr.Zero;EnumChildWindows(d,(h,l)=>{if(Class(h)=="Button"&&GetDlgCtrlID(h)==1){r=h;return false;}return true;},IntPtr.Zero);return r;}
}
"@
$si=New-Object Diagnostics.ProcessStartInfo((Resolve-Path 'build-direct\VaultSearch Desktop.exe').Path,'personal')
$si.WorkingDirectory=$base; $si.UseShellExecute=$false; $si.RedirectStandardOutput=$true
$si.EnvironmentVariables['VAULTSEARCH_STATE_DIR']=Join-Path $base 'state'
$app=[Diagnostics.Process]::Start($si)
try {
  $d=[IntPtr]::Zero
  for($i=0;$i -lt 60 -and $d -eq [IntPtr]::Zero;$i++){Start-Sleep -Milliseconds 250;$d=[Pick]::Dialog($app.Id)}
  if($d -eq [IntPtr]::Zero){throw 'No picker window'}
  Start-Sleep -Milliseconds 1200
  Write-Output ('Picker title: '+[Pick]::Title($d))
  $e=[Pick]::Edit($d); if($e -eq [IntPtr]::Zero){throw 'No folder field'}
  [void][Pick]::SendMessage($e,12,[IntPtr]::Zero,$folder)
  $ok=[Pick]::Ok($d); if($ok -eq [IntPtr]::Zero){throw 'No button'}
  Write-Output ('Button: '+[Pick]::Title($ok))
  Start-Sleep -Milliseconds 400
  [void][Pick]::PostMessage($ok,245,[IntPtr]::Zero,[IntPtr]::Zero)
  $line=$app.StandardOutput.ReadLineAsync()
  if(!$line.Wait(15000)){throw 'The picker did not close'}
  if($line.Result -notmatch '^http://127\.0\.0\.1:(\d+)/#personal=[0-9a-f]{64}$'){throw 'Unexpected start'}
  $me=Invoke-RestMethod "http://127.0.0.1:$($Matches[1])/api/me"
  if($me.state -ne 'new' -or $me.folder){throw 'Unexpected state'}
  Write-Output 'PASS real picker, chosen folder accepted, server waits for a passphrase and does not reveal the folder'
} finally { if(!$app.HasExited){$app.Kill();$app.WaitForExit()} }
