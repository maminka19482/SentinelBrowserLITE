# Drive only the browser process that this test started, with a disposable profile.
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Text;
public static class SblDesktop {
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr window, int id);
    [DllImport("user32.dll")] public static extern IntPtr GetWindow(IntPtr window, uint command);
    [DllImport("user32.dll")] public static extern bool IsWindow(IntPtr window);
    [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr window);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr window, uint message, IntPtr w, IntPtr l);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowEx(IntPtr parent, IntPtr after, string cls, string title);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr window, out uint process);
    public static IntPtr BrowserWindow(int process) {
        // Input overlays can be the first unowned window in this process.
        IntPtr w = IntPtr.Zero;
        while ((w = FindWindowEx(IntPtr.Zero, w, "SentinelLiteWindow", null)) != IntPtr.Zero) {
            uint owner;
            GetWindowThreadProcessId(w, out owner);
            if (owner == process && GetDlgItem(w, 106) != IntPtr.Zero &&
                FindWindowEx(w, IntPtr.Zero, "SentinelReader", null) != IntPtr.Zero) return w;
        }
        return IntPtr.Zero;
    }
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr SendMessageTimeout(IntPtr window, uint message, IntPtr w, string text, uint flags, uint ms, out IntPtr result);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern IntPtr SendMessageTimeout(IntPtr window, uint message, IntPtr w, StringBuilder text, uint flags, uint ms, out IntPtr result);
    public static string Text(IntPtr window) {
        var buf = new StringBuilder(512); IntPtr result;
        if (SendMessageTimeout(window, 13, (IntPtr)512, buf, 3, 2000, out result)==IntPtr.Zero) return "";
        return buf.ToString();
    }
}
'@
function Start-Sentinel([string]$url) {
    $start = [Diagnostics.ProcessStartInfo]::new((Resolve-Path -LiteralPath $Exe).Path)
    foreach ($arg in '--profile',$profileDir,$url) { $start.ArgumentList.Add($arg) }
    $script:proc = [Diagnostics.Process]::Start($start)
    Wait-Sentinel {
        $script:window = [SblDesktop]::BrowserWindow($proc.Id)
        $window -ne [IntPtr]::Zero
    } 'a browser window'
}
function Stop-Sentinel {
    if (!$proc -or $proc.HasExited) { return }
    [void][SblDesktop]::PostMessage($window,0x10,0,0)
    if (!$proc.WaitForExit(6000)) {
        $proc.Kill($true)
        throw 'The test browser did not close.'
    }
    if ($proc.ExitCode) { throw "Browser exited with code $($proc.ExitCode)." }
    $proc.Dispose()
    $script:proc = $null
}
function Wait-Sentinel([scriptblock]$ready,[string]$label,[int]$ms=10000) {
    $time = [Diagnostics.Stopwatch]::StartNew()
    do {
        $proc.Refresh()
        if ($proc.HasExited) { throw "Browser exited during $label ($($proc.ExitCode))." }
        if (& $ready) { return }
        Start-Sleep -Milliseconds 35
    } while ($time.ElapsedMilliseconds -lt $ms)
    throw "Timed out waiting for $label. Window: $($proc.MainWindowTitle)"
}
function Expect-Title([string]$title) {
    Wait-Sentinel {
        $name = [SblDesktop]::Text($window)
        if ($name -like 'FAILED:*') { throw $name }
        $name -ceq "$title - Sentinel Browser Lite"
    } "title '$title'"
    Write-Host "Observed: $title"
}
function Send-Command([int]$id) {
    if (![SblDesktop]::PostMessage($window,0x111,$id,0)) { throw "Command $id failed." }
}
function Go-To([string]$url) {
    $address = [SblDesktop]::GetDlgItem($window,101)
    $result = [IntPtr]::Zero
    if ([SblDesktop]::SendMessageTimeout($address,12,0,$url,3,2000,[ref]$result) -eq [IntPtr]::Zero -or $result -eq [IntPtr]::Zero) { throw 'Address input failed.' }
    Send-Command 110
}
function Send-Key([IntPtr]$target,[int]$vk) {
    if ($target -eq [IntPtr]::Zero -or ![SblDesktop]::PostMessage($target,0x100,$vk,1)) { throw "Key $vk failed." }
}
