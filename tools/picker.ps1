# Exercise only the batch's own child process, with a new fictional folder.
$ErrorActionPreference='Stop'
Set-Location (Split-Path $PSScriptRoot)
$env:TMP=$env:TEMP=(Resolve-Path build-direct).Path
$folder=Join-Path $env:TEMP ("Picker-"+[guid]::NewGuid().ToString('N').Substring(0,8))
python tools/mixed.py $folder
if ($LASTEXITCODE) { throw 'Fixture failed' }
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class PickerWindow {
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowEx(IntPtr p,IntPtr a,string c,IntPtr t);
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern IntPtr SendMessage(IntPtr h,int m,IntPtr w,string l);
 [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h,int m,IntPtr w,IntPtr l);
 [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h,IntPtr dc,uint f);
 [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h,out RECT r);
 public struct RECT { public int l,t,r,b; }
}
"@
$si=[Diagnostics.ProcessStartInfo]::new('cmd.exe','/d /c "Start Personal.bat"')
$si.WorkingDirectory=$PWD.Path
$si.UseShellExecute=$false
$si.CreateNoWindow=$true
$si.RedirectStandardInput=$si.RedirectStandardOutput=$si.RedirectStandardError=$true
$batch=[Diagnostics.Process]::Start($si)
$child=$null
try {
  $deadline=[datetime]::Now.AddSeconds(15)
  do {
    Start-Sleep -Milliseconds 350
    $app=Get-CimInstance Win32_Process -Filter "ParentProcessId = $($batch.Id) AND Name = 'vaultsearch.exe'"
    if ($app -and $app.ExecutablePath -eq (Resolve-Path build-direct\vaultsearch.exe).Path) {
      $child=Get-Process -Id $app.ProcessId
      $h=$child.MainWindowHandle
      if ($h) { break }
    }
  } while ([datetime]::Now -lt $deadline -and !$batch.HasExited)
  if (!$h) {throw 'Native dialog missing'}
  Start-Sleep -Seconds 4
  $edit=[PickerWindow]::FindWindowEx($h,0,'Edit',0)
  if (!$edit) {throw 'No native path entry'}
  [void][PickerWindow]::SendMessage($edit,12,0,$folder)
  Start-Sleep -Milliseconds 500
  $r=New-Object PickerWindow+RECT
  [void][PickerWindow]::GetWindowRect($h,[ref]$r)
  $bitmap=[Drawing.Bitmap]::new(($r.r-$r.l),($r.b-$r.t))
  $graphics=[Drawing.Graphics]::FromImage($bitmap)
  $dc=$graphics.GetHdc()
  $ok=[PickerWindow]::PrintWindow($h,$dc,2)
  $graphics.ReleaseHdc($dc)
  $graphics.Dispose()
  if ($ok) {$bitmap.Save((Join-Path $env:TEMP 'picker.png'),[Drawing.Imaging.ImageFormat]::Png)}
  $bitmap.Dispose()
  Write-Output "PASS real Windows picker opened by Start Personal.bat. Entered $folder"
  [void][PickerWindow]::PostMessage($h,273,1,0)
  $selection=$batch.StandardError.ReadLineAsync()
  if (!$selection.Wait(10000) -or $selection.Result -ne ("Selected folder: "+$folder.Replace('\','/'))) {throw "Picker did not return fixture path"}
  Write-Output 'PASS selected folder matches fixture'
  $pass=[guid]::NewGuid().ToString('N')
  $batch.StandardInput.WriteLine($pass)
  $batch.StandardInput.WriteLine($pass)
  $batch.StandardInput.Flush()
  $opened=$false
  for ($i=0;$i -lt 12;$i++) {
    $line=$batch.StandardOutput.ReadLineAsync()
    if (!$line.Wait(12000)) {break}
    if ($line.Result -like 'Opening personal library*') {$opened=$true;break}
    if ($line.Result -eq $null) {break}
  }
  if (!$opened) {throw 'No first-run server ready message'}
  $hash=python -c "import hashlib,sys,pathlib; print(hashlib.blake2b(pathlib.Path(sys.argv[1]).resolve().as_posix().encode(),digest_size=32).hexdigest())" $folder
  if (!(Test-Path "personal-vault\$hash\vault.json")) {throw 'Unexpected vault location'}
  Write-Output 'PASS expected new vault created after two passphrase inputs, server ready'
  Start-Sleep -Seconds 4
  $port=Get-NetTCPConnection -OwningProcess $child.Id -State Listen | Where-Object LocalAddress -eq '127.0.0.1'
  if (!$port) {throw 'No loopback listener'}
  $demo=Invoke-RestMethod "http://127.0.0.1:$($port.LocalPort)/api/demo" -NoProxy
  if (!$demo.personal) {throw 'Wrong mode'}
  Write-Output 'PASS live personal mode on loopback'
} finally {
  if ($child -and !$child.HasExited) {$child.Kill();$child.WaitForExit()}
  $batch.StandardInput.Close()
  if (!$batch.WaitForExit(3000)) {$batch.Kill()}
  if (!$selection -or $selection.IsCompleted) {$batch.StandardError.ReadToEnd()}
}
