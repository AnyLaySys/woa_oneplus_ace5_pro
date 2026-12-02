param(
 [Parameter(Mandatory=$true)][string]$ReleaseTool,
 [Parameter(Mandatory=$true)][ValidatePattern('^[A-Fa-f0-9]{64}$')][string]$ReleaseToolSha256,
 [Parameter(Mandatory=$true)][string]$LogDirectory
)
$ErrorActionPreference='Stop'
[IO.Directory]::CreateDirectory($LogDirectory)|Out-Null
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class QcamTestClose {
 [StructLayout(LayoutKind.Sequential)] public struct WindowBounds {public int Left,Top,Right,Bottom;}
 [DllImport("user32.dll",EntryPoint="GetWindowRect")] public static extern bool ReadWindowRect(IntPtr h,out WindowBounds r);
 public delegate bool WindowCallback(IntPtr h,IntPtr p);
 [DllImport("user32.dll")] public static extern bool EnumWindows(WindowCallback cb,IntPtr p);
 [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr h,WindowCallback cb,IntPtr p);
 [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
 [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h,out uint pid);
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern int GetWindowText(IntPtr h,System.Text.StringBuilder text,int capacity);
 public static IntPtr CameraWindow(){
  var ids=new System.Collections.Generic.HashSet<uint>();
  foreach(var p in System.Diagnostics.Process.GetProcessesByName("WindowsCamera")){ids.Add((uint)p.Id);p.Dispose();}
  IntPtr found=IntPtr.Zero;long largest=0;
  EnumWindows(delegate(IntPtr h,IntPtr unused){
   if(!IsWindowVisible(h))return true;
   uint pid;GetWindowThreadProcessId(h,out pid);bool match=ids.Contains(pid);
   if(!match){EnumChildWindows(h,delegate(IntPtr c,IntPtr ignored){uint child;GetWindowThreadProcessId(c,out child);if(ids.Contains(child)){match=true;return false;}return true;},IntPtr.Zero);}
   if(!match){var text=new System.Text.StringBuilder(512);GetWindowText(h,text,text.Capacity);string title=text.ToString();match=title=="Camera"||title==new string(new char[]{(char)0x76f8,(char)0x673a});}
   if(match){WindowBounds bounds;if(ReadWindowRect(h,out bounds)){long area=(long)(bounds.Right-bounds.Left)*(bounds.Bottom-bounds.Top);if(bounds.Right-bounds.Left>=300&&bounds.Bottom-bounds.Top>=300&&area>largest){found=h;largest=area;}}}return true;
  },IntPtr.Zero);
  return found;
 }

 [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern IntPtr FindWindow(string cls,string title);
 [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h,uint msg,IntPtr w,IntPtr l);
}
'@ -ErrorAction SilentlyContinue
$window=[QcamTestClose]::CameraWindow()
if($window -ne [IntPtr]::Zero){[QcamTestClose]::PostMessage($window,0x10,[IntPtr]::Zero,[IntPtr]::Zero)|Out-Null}
Start-Sleep -Seconds 2
if(@(Get-Process -ErrorAction SilentlyContinue | Where-Object {$_.ProcessName -match '^(record[0-9]+|mf[0-9]+|native-preview|assist|qcom_cam_record)$'}).Count){throw 'Capture helper still active; camera shutdown incomplete'}
try {Stop-Service FrameServer -Force -ErrorAction Stop} catch {
 $service=Get-Service FrameServer
 if($service.Status -eq 'StopPending'){$service.WaitForStatus([ServiceProcess.ServiceControllerStatus]::Stopped,[TimeSpan]::FromSeconds(20))}
 if((Get-Service FrameServer).Status -ne 'Stopped'){throw}
}
$tool=$ReleaseTool
if((Get-FileHash $tool -Algorithm SHA256).Hash -ne $ReleaseToolSha256){throw 'Release tool hash mismatch'}
& $tool prepare-release *> (Join-Path $LogDirectory 'release.log')
if($LASTEXITCODE){throw 'Camera resource release failed'}
$session=[Diagnostics.Process]::GetCurrentProcess().SessionId
Get-Process WindowsCamera -ErrorAction SilentlyContinue | Where-Object {$_.SessionId -eq $session} | Stop-Process -Force
Start-Sleep -Seconds 3
if((Get-Service FrameServer).Status -ne 'Stopped'){throw 'Camera service restarted after release'}
if([QcamTestClose]::CameraWindow() -ne [IntPtr]::Zero){throw 'Camera window remained visible'}
[ordered]@{Time=(Get-Date -Format o);Released=$true;FrameServer=(Get-Service FrameServer).Status.ToString()} | ConvertTo-Json | Set-Content (Join-Path $LogDirectory 'camera-off.json') -Encoding UTF8
