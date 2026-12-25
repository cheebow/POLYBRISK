<#
.SYNOPSIS
    Sends input to, and takes pictures of, the windows of ONE process (Windows UI verification helper).

.DESCRIPTION
    Every action is addressed to a window handle of the given process: clicks and keys are messages posted to that
    window only (no global mouse or keyboard input, so another program can never receive them), and pictures are taken
    with PrintWindow (only that window's own content, never the screen). For a click the mouse pointer is moved over
    the point first (JUCE buttons ask where the pointer really is), and only if the window under that point belongs
    to the process; otherwise nothing is sent. Nothing is sent unless the process has the expected name
    and owns a visible window with the expected title.

      -Action list                      the visible top-level windows of the process (handle, class, title, bounds)
      -Action shot  -Out <png>          a picture of the main window (and <png>.N.png for other windows, e.g. menus)
      -Action click -X <px> -Y <px>     left click at a point of the main window's client area (physical pixels)
      -Action press -X .. -Y .. -HoldMs N [-Out <png>]   press, wait (take a picture while held), release
      -Action drag  -X .. -Y .. -ToX .. -ToY ..          press, move, release
      -Action text  -Text <string>      type characters (WM_CHAR, UTF-16)
      -Action key   -Key Enter|Escape|Tab|Back|Delete|A (with -Ctrl)
      -Action close                     ask the main window to close (WM_CLOSE)
    -Window <handle> addresses another window of the same process (from -Action list), e.g. a popup menu.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [int] $ProcessId,
    [Parameter(Mandatory)] [string] $ProcessName,
    [Parameter(Mandatory)] [string] $Title,
    [Parameter(Mandatory)] [ValidateSet('list', 'shot', 'click', 'press', 'drag', 'text', 'key', 'close')] [string] $Action,
    [int] $X = -1, [int] $Y = -1, [int] $ToX = -1, [int] $ToY = -1, [int] $HoldMs = 60,
    [string] $Text = '', [string] $Key = '', [switch] $Ctrl, [string] $Out = '', [long] $Window = 0
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

Add-Type -AssemblyName System.Drawing.Common
Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
public static class WinUi
{
    public delegate bool EnumProc(IntPtr hwnd, IntPtr lParam);
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc proc, IntPtr lParam);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint pid);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hwnd);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr hwnd, StringBuilder text, int max);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassNameW(IntPtr hwnd, StringBuilder text, int max);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hwnd, out RECT rect);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr hwnd, out RECT rect);
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr hwnd, uint msg, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr hwnd, IntPtr dc, uint flags);
    [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr value);
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr hwnd, ref POINT point);
    [DllImport("user32.dll")] public static extern IntPtr WindowFromPoint(POINT point);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern bool GetCursorPos(out POINT point);
    public static List<IntPtr> WindowsOf(uint pid)
    {
        var found = new List<IntPtr>();
        EnumWindows((h, l) => { uint p; GetWindowThreadProcessId(h, out p); if (p == pid && IsWindowVisible(h)) found.Add(h); return true; }, IntPtr.Zero);
        return found;
    }
    public static string TitleOf(IntPtr h) { var b = new StringBuilder(512); GetWindowTextW(h, b, 512); return b.ToString(); }
    public static string ClassOf(IntPtr h) { var b = new StringBuilder(256); GetClassNameW(h, b, 256); return b.ToString(); }
    public static IntPtr Point(int x, int y) { return (IntPtr)((y << 16) | (x & 0xFFFF)); }
}
'@
[void] [WinUi]::SetProcessDpiAwarenessContext([IntPtr] -4)   # per-monitor v2: all sizes are physical pixels

function Stop-Ui([string] $Message) { Write-Host "win-ui: $Message (nothing was sent)" -ForegroundColor Red; exit 2 }

$process = Get-Process -Id $ProcessId -ErrorAction SilentlyContinue
if ($null -eq $process) { Stop-Ui "process $ProcessId is not running" }
if ($process.ProcessName -cne $ProcessName) { Stop-Ui "process $ProcessId is '$($process.ProcessName)', not '$ProcessName'" }

$windows = @([WinUi]::WindowsOf([uint32] $ProcessId))
$main = $windows | Where-Object { [WinUi]::TitleOf($_) -ceq $Title } | Select-Object -First 1
if ($null -eq $main) { Stop-Ui "process $ProcessId has no visible window titled '$Title'" }

$target = $main
if ($Window -ne 0) {
    $target = $windows | Where-Object { $_.ToInt64() -eq $Window } | Select-Object -First 1
    if ($null -eq $target) { Stop-Ui "window $Window does not belong to process $ProcessId" }
}

function Save-Picture([IntPtr] $Handle, [string] $Path) {
    $r = New-Object WinUi+RECT
    [void] [WinUi]::GetClientRect($Handle, [ref] $r)
    if ($r.R -le 0 -or $r.B -le 0) { return $false }
    $bitmap = New-Object System.Drawing.Bitmap $r.R, $r.B
    $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
    $dc = $graphics.GetHdc()
    $ok = [WinUi]::PrintWindow($Handle, $dc, 3)   # PW_CLIENTONLY | PW_RENDERFULLCONTENT
    $graphics.ReleaseHdc($dc); $graphics.Dispose()
    $bitmap.Save($Path, [System.Drawing.Imaging.ImageFormat]::Png); $bitmap.Dispose()
    return $ok
}
function Save-All([string] $Path) {
    [void] (Save-Picture $main $Path)
    $n = 1
    foreach ($w in $windows) { if ($w -ne $main) { [void] (Save-Picture $w ($Path -replace '\.png$', ".$n.png")); $n++ } }
}
function Send([uint32] $Message, [long] $W, [IntPtr] $L) { [void] [WinUi]::PostMessageW($target, $Message, [IntPtr] $W, $L) }

# Moves the pointer over a point of the target window; stops if another program's window is there.
function Move-Pointer([int] $Px, [int] $Py) {
    $p = New-Object WinUi+POINT; $p.X = $Px; $p.Y = $Py
    [void] [WinUi]::ClientToScreen($target, [ref] $p)
    $under = [WinUi]::WindowFromPoint($p)
    $owner = [uint32] 0
    [void] [WinUi]::GetWindowThreadProcessId($under, [ref] $owner)
    if ($owner -ne [uint32] $ProcessId) { Stop-Ui "the window at $Px,$Py is covered by another program" }
    [void] [WinUi]::SetCursorPos($p.X, $p.Y)
}

$WM_KEYDOWN = 0x100; $WM_KEYUP = 0x101; $WM_CHAR = 0x102; $WM_MOUSEMOVE = 0x200; $WM_LBUTTONDOWN = 0x201; $WM_LBUTTONUP = 0x202; $WM_CLOSE = 0x10

switch ($Action) {
    'list' {
        foreach ($w in $windows) {
            $r = New-Object WinUi+RECT; [void] [WinUi]::GetWindowRect($w, [ref] $r)
            $c = New-Object WinUi+RECT; [void] [WinUi]::GetClientRect($w, [ref] $c)
            '{0} class={1} title="{2}" at={3},{4} client={5}x{6}{7}' -f $w.ToInt64(), [WinUi]::ClassOf($w), [WinUi]::TitleOf($w), $r.L, $r.T, $c.R, $c.B, $(if ($w -eq $main) { ' MAIN' } else { '' })
        }
    }
    'shot'  { if (-not $Out) { Stop-Ui '-Out is required' }; Save-All $Out; "saved $Out" }
    { $_ -in 'click', 'press', 'drag' } {
        if ($X -lt 0 -or $Y -lt 0) { Stop-Ui '-X and -Y are required' }
        $c = New-Object WinUi+RECT; [void] [WinUi]::GetClientRect($target, [ref] $c)
        if ($X -ge $c.R -or $Y -ge $c.B) { Stop-Ui "the point $X,$Y is outside the window ($($c.R)x$($c.B))" }
        $saved = New-Object WinUi+POINT; [void] [WinUi]::GetCursorPos([ref] $saved)
        Move-Pointer $X $Y
        Send $WM_MOUSEMOVE 0 ([WinUi]::Point($X, $Y)); Start-Sleep -Milliseconds 60
        Send $WM_LBUTTONDOWN 1 ([WinUi]::Point($X, $Y))
        if ($Action -eq 'drag') {
            for ($i = 1; $i -le 10; $i++) {
                Start-Sleep -Milliseconds 25
                $mx = [int] ($X + ($ToX - $X) * $i / 10); $my = [int] ($Y + ($ToY - $Y) * $i / 10)
                $q = New-Object WinUi+POINT; $q.X = $mx; $q.Y = $my; [void] [WinUi]::ClientToScreen($target, [ref] $q); [void] [WinUi]::SetCursorPos($q.X, $q.Y)
                Send $WM_MOUSEMOVE 1 ([WinUi]::Point($mx, $my))
            }
            Start-Sleep -Milliseconds 40
            Send $WM_LBUTTONUP 0 ([WinUi]::Point($ToX, $ToY))
        } else {
            Start-Sleep -Milliseconds $HoldMs
            if ($Out) { Save-All $Out }
            Send $WM_LBUTTONUP 0 ([WinUi]::Point($X, $Y))
        }
        Start-Sleep -Milliseconds 80
        [void] [WinUi]::SetCursorPos($saved.X, $saved.Y)   # the pointer goes back to where it was
        "$Action $X,$Y"
    }
    'text' { foreach ($ch in $Text.ToCharArray()) { Send $WM_CHAR ([int] $ch) ([IntPtr] 1); Start-Sleep -Milliseconds 15 }; "typed $($Text.Length) characters" }
    'key' {
        $codes = @{ Enter = 0x0D; Escape = 0x1B; Tab = 0x09; Back = 0x08; Delete = 0x2E; A = 0x41 }
        if (-not $codes.ContainsKey($Key)) { Stop-Ui "unknown key '$Key'" }
        Send $WM_KEYDOWN $codes[$Key] ([IntPtr] 1); Start-Sleep -Milliseconds 30; Send $WM_KEYUP $codes[$Key] ([IntPtr] 1)
        "key $Key"
    }
    'close' { Send $WM_CLOSE 0 ([IntPtr]::Zero); 'close requested' }
}
