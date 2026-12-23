param(
    [string]$Exe = "$PSScriptRoot/../build-release/SentinelBrowserLITE.exe",
    [int]$IdleDelayMs = 10000,
    [int]$AwakeWindowMs = 11500
)
# Unattended interaction check for the native litehtml + QuickJS host.
# The page is driven through the app's own "SentinelReader" child window: keys are posted
# straight to that HWND (WM_KEYDOWN for Tab and Enter, WM_CHAR for typed text), so nothing
# touches the foreground window or the global keyboard. Tab labels and the window caption
# are read with WM_GETTEXT / GetWindowText only; there is no WebView2 child and no UI
# Automation hyperlink lookup. Server hits are read back from the fixture job.
$ErrorActionPreference = 'Stop'
if (!(Test-Path -LiteralPath $Exe)) { throw 'Browser executable is missing.' }
$Exe = (Resolve-Path -LiteralPath $Exe).Path
. "$PSScriptRoot/site.ps1"
Add-Type -TypeDefinition @'
using System;
using System.Text;
using System.Runtime.InteropServices;
public static class SblInteraction {
  public const uint WM_GETTEXT = 0xD, WM_SETTEXT = 0xC, BM_CLICK = 0xF5, WM_COMMAND = 0x111;
  public const uint WM_KEYDOWN = 0x100, WM_CHAR = 0x102;
  public const int VK_TAB = 0x09, VK_RETURN = 0x0D;
  [DllImport("user32.dll")] static extern bool GetScrollRange(IntPtr hwnd, int bar, out int min, out int max);
  [DllImport("user32.dll")] public static extern int GetScrollPos(IntPtr hwnd, int bar);
  public static int ScrollMax(IntPtr hwnd) {
    int min, max;
    return GetScrollRange(hwnd, 1, out min, out max) ? max : -1;
  }
  [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr hwnd, int id);
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr hwnd, uint message, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern bool IsWindow(IntPtr hwnd);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hwnd);
  [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr hwnd);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)]
  public static extern IntPtr FindWindowExW(IntPtr parent, IntPtr after, string cls, string title);
  public static IntPtr Reader(IntPtr parent, IntPtr after) {
    return FindWindowExW(parent, after, "SentinelReader", null);
  }
  [DllImport("user32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
  public static extern IntPtr SendMessageTimeout(IntPtr hwnd, uint msg, IntPtr w, string text, uint flags, uint timeout, out IntPtr result);
  [DllImport("user32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
  public static extern IntPtr SendMessageTimeout(IntPtr hwnd, uint msg, IntPtr w, StringBuilder l, uint flags, uint timeout, out IntPtr result);
}
'@

$Address = 101
$CloseTab = 103
$Go = 110
$Reopen = 123
$TabBase = 1000
$proc = $null

function Control([int]$id) { [SblInteraction]::GetDlgItem($proc.MainWindowHandle, $id) }
function Has-Control([int]$id) { (Control $id).ToInt64() -ne 0 }

function Get-ControlText([int]$id) {
    $hwnd = Control $id
    if (!(Has-Control $id)) { return '' }
    $buffer = [Text.StringBuilder]::new(640)
    $result = [IntPtr]::Zero
    $sent = [SblInteraction]::SendMessageTimeout($hwnd, [SblInteraction]::WM_GETTEXT, [IntPtr]640, $buffer, 3, 2000, [ref]$result)
    if ($sent -eq [IntPtr]::Zero) { throw "WM_GETTEXT timed out for control $id." }
    return $buffer.ToString()
}

function TabLabel([int]$index) { Get-ControlText ($TabBase + $index) }

# The page view of this app; it is a WS_CHILD of our own top-level window. If the host keeps
# one per tab, prefer the visible one so keys land in the document that is actually shown.
function Reader-Window {
    $first = [IntPtr]::Zero
    $hwnd = [SblInteraction]::Reader($proc.MainWindowHandle, [IntPtr]::Zero)
    while ($hwnd -ne [IntPtr]::Zero) {
        if ([SblInteraction]::IsWindowVisible($hwnd)) { return $hwnd }
        if ($first -eq [IntPtr]::Zero) { $first = $hwnd }
        $hwnd = [SblInteraction]::Reader($proc.MainWindowHandle, $hwnd)
    }
    return $first
}

function State {
    $labels = for ($i = 0; $i -lt 4; $i++) {
        if (Has-Control ($TabBase + $i)) { "Tab${i}='$(TabLabel $i)'" }
    }
    $address = try { Get-ControlText $Address } catch { '?' }
    "window '$($proc.MainWindowTitle)', address '$address', $($labels -join ' ')"
}

function Wait-For([scriptblock]$condition, [string]$label, [int]$TimeoutMs = 15000) {
    $watch = [Diagnostics.Stopwatch]::StartNew()
    do {
        $proc.Refresh()
        if ($proc.HasExited) { throw "Browser exited while checking $label (exit code $($proc.ExitCode)). $(State)" }
        if (& $condition) { return }
        Start-Sleep -Milliseconds 45
    } while ($watch.ElapsedMilliseconds -lt $TimeoutMs)
    throw "Timed out after $TimeoutMs ms waiting for $label. $(State)"
}

function Title([string]$pattern, [int]$TimeoutMs = 20000) {
    Wait-For { $proc.MainWindowTitle -match $pattern } "window title /$pattern/" $TimeoutMs
    Write-Host "Observed window title: $($proc.MainWindowTitle)"
}

function Button([int]$id) {
    if (!(Has-Control $id)) { throw "Button $id is missing from the browser window." }
    if (![SblInteraction]::IsWindowEnabled((Control $id))) { throw "Button $id is disabled." }
    if (![SblInteraction]::PostMessage((Control $id), [SblInteraction]::BM_CLICK, 0, 0)) { throw "Button $id rejected the click." }
}

function Command([int]$id) {
    if (![SblInteraction]::PostMessage($proc.MainWindowHandle, [SblInteraction]::WM_COMMAND, $id, 0)) { throw "Command $id was not accepted." }
}

function Set-Address([string]$url) {
    $hwnd = Control $Address
    if ($hwnd -eq [IntPtr]::Zero) { throw 'The address box is missing.' }
    $result = [IntPtr]::Zero
    $sent = [SblInteraction]::SendMessageTimeout($hwnd, [SblInteraction]::WM_SETTEXT, [IntPtr]::Zero, $url, 3, 2000, [ref]$result)
    if ($sent -eq [IntPtr]::Zero -or $result -eq [IntPtr]::Zero) { throw "The address box refused '$url'." }
    if ((Get-ControlText $Address) -ne $url) { throw "The address box kept '$(Get-ControlText $Address)' instead of '$url'." }
}

# Keys go only to this instance's reader window, never to the foreground queue.
function Key([int]$vk) {
    $target = Reader-Window
    if ($target -eq [IntPtr]::Zero) { throw 'The SentinelReader child window is missing.' }
    if (![SblInteraction]::PostMessage($target, [SblInteraction]::WM_KEYDOWN, [IntPtr]$vk, [IntPtr]0x00010001)) {
        throw "The reader rejected key $vk."
    }
    Start-Sleep -Milliseconds 60
}
function Tab-Key { Key ([SblInteraction]::VK_TAB) }
function Enter-Key { Key ([SblInteraction]::VK_RETURN) }

function Type-Text([string]$text) {
    $target = Reader-Window
    foreach ($ch in $text.ToCharArray()) {
        if (![SblInteraction]::PostMessage($target, [SblInteraction]::WM_CHAR, [IntPtr][int]$ch, [IntPtr]0x00010001)) {
            throw "The reader rejected character '$ch'."
        }
    }
    Start-Sleep -Milliseconds 120
}

function Launch([string[]]$extra) {
    $psi = [Diagnostics.ProcessStartInfo]::new($Exe)
    $psi.ArgumentList.Add('--profile')
    $psi.ArgumentList.Add($profileDir)
    foreach ($arg in $extra) { $psi.ArgumentList.Add($arg) }
    $script:proc = [Diagnostics.Process]::Start($psi)
    Wait-For { $proc.MainWindowHandle -ne 0 } 'native window'
    Wait-For { (Reader-Window) -ne [IntPtr]::Zero } 'the SentinelReader child window'
}

function Quit {
    if ($proc -and !$proc.HasExited) {
        [void]$proc.CloseMainWindow()
        if (!$proc.WaitForExit(6000)) { $proc.Kill($true); throw 'Browser failed to close.' }
    }
}

function Wait-History([string]$fragment, [int]$TimeoutMs = 8000) {
    $watch = [Diagnostics.Stopwatch]::StartNew()
    do {
        if ((Test-Path -LiteralPath $history) -and
            ((Get-Content -LiteralPath $history -Raw -ErrorAction SilentlyContinue) -match [regex]::Escape($fragment))) { return }
        Start-Sleep -Milliseconds 100
    } while ($watch.ElapsedMilliseconds -lt $TimeoutMs)
    $raw = '<history.txt is missing>'
    if (Test-Path -LiteralPath $history) {
        $raw = Get-Content -LiteralPath $history -Raw -ErrorAction SilentlyContinue
        if (!$raw) { $raw = '<history.txt is empty or unreadable>' }
    }
    throw "history.txt did not record '$fragment' within $TimeoutMs ms. Current content: $raw"
}

function Request-Paths { @(Receive-Job $site.Job -Keep) }
function Request-Count([string]$path) { @(Request-Paths | Where-Object { $_ -eq $path }).Count }

function Wait-Request([string]$path, [int]$TimeoutMs = 12000) {
    Wait-For { (Request-Count $path) -ge 1 } "the server to receive $path" $TimeoutMs
}

function Open-Case([string]$path, [string]$pattern) {
    Set-Address "$($site.Url)$path"
    Button $Go
    Title $pattern 4000
}

function Check-Submission([string]$method, [bool]$implicit) {
    Open-Case "/submit-edit/$method" "^Edit $method "
    Tab-Key
    if (!$implicit) { Tab-Key; Tab-Key }
    Enter-Key
    Title '^Received ' 3500
    $expected = if ($implicit) { 'q=before%3Afirst&tag=old&send=first' } else { 'q=before%3Asecond&tag=a+%2B+b&send=second' }
    if ($method -eq 'post') {
        if ((Request-Count '/post-updated') -ne 1 -or (TabLabel 0) -cne "Received POST $expected") { throw "Unexpected POST data: $(State)" }
    } elseif ((Request-Count "/received?$expected") -ne 1) { throw "Expected GET $expected. $(State)" }
}

function Check-Interrupted([string]$kind, [string]$unexpected) {
    Open-Case "/interrupt-$kind" "^Cancel $kind "
    Tab-Key
    Enter-Key
    # Only the next link should run natively after the script deadline stops the handler.
    Tab-Key
    Enter-Key
    Title '^(Continued|Unexpected navigation|Still running) ' 3000
    if ((Request-Count $unexpected) -or (Request-Count "/continued-$kind") -ne 1 -or (TabLabel 0) -ne 'Continued') {
        throw "Interrupted $kind ran its default action or lost the next link. $(State)"
    }
}

function Check-FetchPaths([string]$path, [string]$first, [string]$second, [string]$last) {
    Open-Case $path '^Fetch paths '
    Tab-Key
    Enter-Key
    Title '^Fetched ' 3000
    if ((TabLabel 0) -cne "Fetched $first/item?before $second/item?after 200" -or
        (Request-Count "$first/item?before") -ne 1 -or (Request-Count "$second/item?after") -ne 1 -or
        (Request-Count "$last/item?head") -ne 1) { throw "Wrong fetch path or method. $(State)" }
}

function Check-Pending([string]$resource) {
    $site.Release.Reset()
    try {
        Open-Case "/pending/$resource" '^Loading'
        Wait-Request "/held.$resource" 3000
        Wait-For { [SblInteraction]::ScrollMax((Reader-Window)) -ge 2399 } 'provisional controls' 3500
        Tab-Key
        Type-Text 'ac'
        Key 37
        $proc.Refresh()
        if ($proc.MainWindowTitle -notmatch '^Loading') { throw 'Resource finished before the edit.' }
    } finally { $site.Release.Set() }
    if ($resource -eq 'css') {
        Title '^Styles ready ' 3500
        Wait-For { [SblInteraction]::ScrollMax((Reader-Window)) -ge 2999 } 'applied stylesheet' 3000
    } else { Title '^Script read \[ac\] ' 3500 }
    Type-Text 'b'
    if ($resource -eq 'js') { Title '^Script input \[abc\] ' 3000 }
    $count = Request-Count '/received?q=abc'
    Enter-Key
    Title '^Received ' 3000
    if ((Request-Count '/received?q=abc') -ne ($count + 1)) { throw "Edit or caret lost during $resource load. $(State)" }
}

function Check-Anchor {
    Open-Case '/anchors' '^Anchors '
    Tab-Key
    Enter-Key
    Wait-For { (Get-ControlText $Address) -eq "$($site.Url)/anchors#section" -and [SblInteraction]::GetScrollPos((Reader-Window),1) -gt 0 } 'native fragment and scroll' 3000
    Tab-Key
    Enter-Key
    Title '^Read ' 3000
    if ((TabLabel 0) -cne 'Read [#section] 1' -or (Request-Count '/anchors') -ne 1) { throw "Native anchor and script disagree. $(State)" }
}

function Check-ScriptAnchor {
    $path = '/hash-script?q=1'
    Open-Case $path '^Script anchor '
    Tab-Key
    Enter-Key
    Title '^Hash \[#step\] 1:0 ' 3000
    if ((Get-ControlText $Address) -cne "$($site.Url)$path#step") { throw "Hash assignment changed the path or query. $(State)" }
    Button 104
    Title '^Hash \[\] 2:1 ' 3000
    if ((Get-ControlText $Address) -cne "$($site.Url)$path") { throw "Wrong address after Back. $(State)" }
    Button 105
    Title '^Hash \[#step\] 3:2 ' 3000
    if ((Request-Count $path) -ne 1) { throw 'Fragment traversal reloaded the page.' }
}

function Check-History {
    Open-Case '/state-links' '^State links '
    Tab-Key
    Enter-Key
    Title '^State #two ' 3000
    if ((Get-ControlText $Address) -cne "$($site.Url)/state-links#two") { throw "Wrong replaced address. $(State)" }
    Button 104
    Title '^Traverse \[\] 1 ' 3000
    Button 105
    Title '^Traverse \[#two\] 2 ' 3000
    if ((Request-Count '/state-links') -ne 1) { throw 'History traversal fetched the document again.' }
}

function Check-StatePath {
    Open-Case '/state-path' '^Path start '
    Tab-Key
    Enter-Key
    Title '^Path count 2 ' 3000
    if ((Get-ControlText $Address) -cne "$($site.Url)/pages/two?sort=new") { throw "Wrong history URL. $(State)" }
    Button 104
    Title '^State page 1 /pages/one ' 3000
    Button 104
    Title '^State page 0 /state-path ' 3000
    Button 105
    Title '^State page 1 /pages/one ' 3000
    Button 105
    Title '^State page 3 /pages/two\?sort=new ' 3000
    if ((Request-Count '/state-path') -ne 1 -or @(Request-Paths | Where-Object { $_ -like '/pages/*' }).Count) {
        throw 'Changing a history path fetched a new document.'
    }
}

function Check-Replace {
    Open-Case '/empty' '^Empty document '
    Open-Case '/replace-source' '^Replace source '
    Tab-Key
    Enter-Key
    Title '^Next page ' 3000
    Button 104
    Title '^Empty document ' 3000
    if ((Request-Count '/replace-source') -ne 1) { throw 'Back returned to a replaced document.' }
}

function Check-Reload {
    Open-Case '/reload-script#here' '^Reload 1 '
    Tab-Key
    Enter-Key
    Title '^Reload 2 ' 3000
    if ((Request-Count '/reload-script') -ne 2 -or (Get-ControlText $Address) -cne "$($site.Url)/reload-script#here") { throw "Reload request or fragment mismatch. $(State)" }
}

function Check-RedirectFragment {
    Open-Case '/redirect-section#old' '^Section \['
    if ((TabLabel 0) -cne 'Section [#section]' -or (Get-ControlText $Address) -cne "$($site.Url)/sections#section" -or
        [SblInteraction]::GetScrollPos((Reader-Window),1) -le 0) { throw "Redirect fragment lost. $(State)" }
    Open-Case '/forward-section#original' '^Section \[#original\] '
    Open-Case '/clear-section#old' '^Section \[\] '
    if ((Request-Count '/sections') -ne 3 -or (Request-Count '/forward-section') -ne 2) { throw 'A fragment reached the HTTP server.' }
}

function Open-Popup([string]$label) {
    Enter-Key
    Wait-For { (Has-Control 1001) -and ((TabLabel 1) -eq 'Popup page') } "$label popup tab 1001 to read 'Popup page'" 20000
    Title '^Popup page' 20000
}

function Close-Popup([string]$label, [string]$opener = 'Native actions') {
    Button $CloseTab
    Wait-For { !(Has-Control 1001) } "$label popup tab 1001 to disappear" 8000
    Title ('^' + [regex]::Escape($opener)) 8000
    Wait-For { (TabLabel 0) -eq $opener } "the opener tab to read '$opener' after $label" 5000
}

$profileDir = Join-Path ([IO.Path]::GetTempPath()) "Sbl-interaction-$([guid]::NewGuid())"
$history = Join-Path $profileDir 'history.txt'
$site = Start-TestSite
try {
    $interactUrl = "$($site.Url)/interact"
    Launch @($interactUrl)
    Title '^Native actions'
    Wait-For { (TabLabel 0) -eq 'Native actions' } "tab 1000 to read 'Native actions'"
    if (Has-Control 1001) { throw 'A second tab is open before anything was activated.' }
    Write-Host "Fixture page loaded from $interactUrl."

    # 1. The first focusable is the target=_blank link: one Tab, then Enter, opens a popup.
    Write-Host 'Tabbing once onto the fixture link and pressing Enter.'
    Tab-Key
    Open-Popup 'the first'
    $popupWatch = [Diagnostics.Stopwatch]::StartNew()
    Wait-History "$($site.Url)/popup"
    Write-Host "Popup tab 1001 shows 'Popup page' and history.txt recorded $($site.Url)/popup."

    # 2. The hidden opener must stay awake while its dependent popup is open, past the idle delay.
    Write-Host "Watching hidden opener tab 1000 for $AwakeWindowMs ms (idle delay $IdleDelayMs ms)."
    while ($popupWatch.ElapsedMilliseconds -lt $AwakeWindowMs) {
        if (!(Has-Control 1001)) {
            throw "Dependent popup tab 1001 closed $($popupWatch.ElapsedMilliseconds) ms after it opened, so the opener's wake state could not be checked."
        }
        $label = TabLabel 0
        if ($label -match '^Sleeping: ') {
            throw ("Hidden opener tab 1000 became '$label' $($popupWatch.ElapsedMilliseconds) ms after its popup opened. " +
                "An opener whose dependent tab 1001 is still open must stay awake past the $IdleDelayMs ms idle delay.")
        }
        Start-Sleep -Milliseconds 60
    }
    if (!(Has-Control 1001)) {
        throw "Dependent popup tab 1001 closed before the $AwakeWindowMs ms wake window ended."
    }
    if ((TabLabel 0) -ne 'Native actions') {
        throw "Opener tab 1000 reads '$(TabLabel 0)' after $($popupWatch.ElapsedMilliseconds) ms with its popup open."
    }
    if ((Request-Count '/interact') -ne 1) {
        throw "The fixture /interact was fetched $(Request-Count '/interact') times; the hidden opener reloaded instead of staying alive."
    }
    Write-Host "Opener tab 1000 stayed awake for $($popupWatch.ElapsedMilliseconds) ms with popup tab 1001 open."

    # 3. Close the popup with the native tab button; the link must still own the reader's focus,
    #    so a bare Enter (no Tab) has to reopen the popup.
    Write-Host 'Closing the popup with tab button 103.'
    Close-Popup 'closing the popup'
    Write-Host 'Pressing Enter without tabbing; the link should still be focused.'
    try { Open-Popup 'the focus-retention' }
    catch { throw "The link lost the reader focus when its popup closed, so Enter did not reopen it. $($_.Exception.Message)" }
    Wait-History "$($site.Url)/popup"
    Close-Popup 'the second close'

    # 4. A script click: Tab off the focused link onto the button, Enter runs its onclick.
    Write-Host 'Tabbing onto the script button and activating it.'
    Tab-Key
    Enter-Key
    try { Title '^Clicked' }
    catch { throw "One Tab from the focused link did not land on the script button. $($_.Exception.Message)" }
    Wait-For { (TabLabel 0) -eq 'Clicked' } "tab 1000 to read 'Clicked' after the script click"
    if (Has-Control 1001) { throw 'Activating the script button opened an extra tab.' }
    Write-Host 'The button onclick reflowed the document and changed its title to Clicked.'

    # 5. Reopen the closed popup with Reopen (WM_COMMAND 123), then close it again.
    Write-Host 'Reopening the closed page with the Reopen command (123).'
    Command $Reopen
    Wait-For { (Has-Control 1001) -and ((TabLabel 1) -eq 'Popup page') } "reopened popup tab 1001 to read 'Popup page'" 20000
    Title '^Popup page' 20000
    Write-Host 'Reopen restored the popup page.'
    Close-Popup 'closing the reopened popup' 'Clicked'

    # 6. Fresh navigation, then three Tabs into the form field and a GET submission.
    Write-Host "Navigating to $interactUrl again before tabbing into the form."
    Set-Address $interactUrl
    Button $Go
    Title '^Native actions'
    Wait-For { (TabLabel 0) -eq 'Native actions' } 'the fresh fixture load'
    Tab-Key   # first focusable: the link
    Tab-Key   # the script button
    Tab-Key   # the q input inside the GET form
    Type-Text 'abc'
    Enter-Key
    Title '^Search results'
    Wait-Request '/search?q=abc'
    Write-Host "The GET form reached the server as /search?q=abc and the title is 'Search results'."
    if (Has-Control 1001) { throw 'The form submission opened an extra tab instead of navigating the current one.' }

    # 7. A real same-origin fetch plus timer turns the title into Fetch complete.
    Write-Host "Navigating to $($site.Url)/async to watch the fetch."
    Set-Address "$($site.Url)/async"
    Button $Go
    Title '^Fetch complete' 25000
    Wait-Request '/data'
    Write-Host "The async page reached /data and its title became 'Fetch complete'."

    if (Has-Control 1002) { throw 'Unexpected third tab is open at the end of the run.' }
    if (Has-Control 1001) { throw 'The popup tab 1001 is still open at the end of the run.' }
    Wait-For { (TabLabel 0) -eq 'Fetch complete' } "tab 1000 to read 'Fetch complete'"
    Set-Address "$($site.Url)/editing"
    Button $Go
    Title '^Editing'
    Tab-Key
    Type-Text 'a'
    Title '^Typed a '
    Wait-For { [SblInteraction]::ScrollMax((Reader-Window)) -ge 2399 } 'input feedback to reflow while the field remains focused' 3500
    Type-Text 'bc'
    Title '^Typed abc '
    Enter-Key
    Title '^Form received abc 1 '
    Tab-Key
    Enter-Key
    Title '^Form received abc 2 '
    if (@(Request-Paths | Where-Object { $_ -like '/wrong*' }).Count) { throw 'Form prevention was ignored.' }
    Set-Address "$($site.Url)/image-edit"
    Button $Go
    Title '^Image editing '
    Tab-Key
    Type-Text 'ac'
    Key 37
    Wait-Request '/late.bmp'
    Wait-For { [SblInteraction]::ScrollMax((Reader-Window)) -ge 2599 } 'late image to change the layout during input' 3500
    Type-Text 'b'
    Enter-Key
    Title '^Search results '
    if ((Request-Count '/search?q=abc') -ne 2) { throw 'The field lost its caret or value during image reflow.' }
    Set-Address "$($site.Url)/form-controls"
    Button $Go
    Title '^Controls '
    Tab-Key
    Enter-Key
    Title '^Check true green '
    Enter-Key
    Title '^Check false green '
    Tab-Key
    Key 40
    Title '^Chose blue '
    Tab-Key
    Enter-Key
    Title '^Server received POST 0 '

    foreach ($code in 303,307,308) {
        Set-Address "$($site.Url)/post-form/$code"
        Button $Go
        Title "^Form $code "
        Tab-Key
        Enter-Key
        Title '^(Redirect |Invalid initial POST)'
        $expected = if ($code -eq 303) { 'GET []' } else { 'POST [q=a+%2B+b]' }
        if (!$proc.MainWindowTitle.StartsWith("Redirect $code $expected ")) {
            throw "POST redirect $code expected $expected, got $($proc.MainWindowTitle)"
        }
        Wait-Request "/post-end/$code"
        foreach ($step in 'start','end') {
            if ((Request-Count "/post-$step/$code") -ne 1) { throw "Incorrect request count for POST $code $step" }
        }
    }

    $bad = @()
    foreach ($case in 'burst','reject','clear-selection','reset-only','format') {
        Set-Address "$($site.Url)/$case"
        Button $Go
        switch ($case) {
            'burst' {
                Title '^Burst '
                Tab-Key
                Type-Text 'abc'
                Title '^Burst abc '
                Wait-For { [SblInteraction]::ScrollMax((Reader-Window)) -ge 2399 } 'first key feedback' 3500
                $expected = 'q=abc'
            }
            'reject' {
                Title '^Reject edits '
                Tab-Key
                Type-Text 'x'
                Wait-For { [SblInteraction]::ScrollMax((Reader-Window)) -ge 2399 } 'text reset' 3500
                Tab-Key
                Enter-Key
                Wait-For { [SblInteraction]::ScrollMax((Reader-Window)) -ge 2599 } 'checkbox reset' 3500
                Tab-Key
                Key 40
                Wait-For { [SblInteraction]::ScrollMax((Reader-Window)) -ge 2799 } 'dropdown reset' 3500
                Tab-Key
                $expected = 'q=&color=red'
            }
            'clear-selection' {
                Title '^Clear selection '
                if ($proc.MainWindowTitle -notmatch '^Clear selection -1 ') { $bad += 'JavaScript retained a default option.' }
                Tab-Key
                Tab-Key
                $expected = 'other=ok'
            }
            'reset-only' {
                Title '^Reset only '
                Tab-Key
                Enter-Key
                Tab-Key
                $expected = 'other=ok'
            }
            'format' {
                Title '^Format '
                Tab-Key
                Type-Text 'abc'
                Wait-For { $proc.MainWindowTitle -cmatch '^Format Abc ' } 'formatted text to reach the script' 3500
                $expected = 'q=Abc'
            }
        }
        Enter-Key
        Title '^Received '
        $path = @(Request-Paths | Where-Object { $_.StartsWith('/received?') })[-1]
        if ($path -cne "/received?$expected") { $bad += "${case}: expected $expected, server received $path" }
    }
    $checks = [ordered]@{
        'Explicit GET' = { Check-Submission 'get' $false }
        'Implicit GET' = { Check-Submission 'get' $true }
        'Explicit POST' = { Check-Submission 'post' $false }
        'Changed form fields' = {
            Open-Case '/submit-structure' '^Edit fields '
            Tab-Key
            Enter-Key
            Title '^Received ' 3000
            if ((Request-Count '/received?send=ok') -ne 1) { throw "Disabled field submitted. $(State)" }
        }
        'Interrupted submit' = { Check-Interrupted 'submit' '/post-unexpected' }
        'Interrupted click' = { Check-Interrupted 'click' '/unexpected-click' }
        'Relative fetches' = { Check-FetchPaths '/old/page' '/old' '/new' '/last' }
        'Fixed fetch base' = { Check-FetchPaths '/old/fixed' '/assets' '/assets' '/assets' }
        'Field properties' = {
            Open-Case '/submit-properties' '^Field properties '
            Tab-Key
            Enter-Key
            Title '^Received ' 3000
            if ((Request-Count '/received?renamed=yes') -ne 1) { throw "Wrong successful fields. $(State)" }
        }
        'Delayed style' = { Check-Pending 'css' }
        'Delayed script' = { Check-Pending 'js' }
        'Native anchor' = { Check-Anchor }
        'Script anchor' = { Check-ScriptAnchor }
        'History' = { Check-History }
        'History path and state' = { Check-StatePath }
        'Replace' = { Check-Replace }
        'Anchor callback navigation' = {
            Open-Case '/anchor-action' '^Follow anchor '
            Tab-Key
            Enter-Key
            Title '^Next page ' 3000
        }
        'Reload' = { Check-Reload }
        'Redirect fragment' = { Check-RedirectFragment }
        'Escaped anchor' = {
            Open-Case '/unicode' '^Unicode '
            Tab-Key
            Enter-Key
            Title '^Jumped #caf%C3%A9\+tea ' 3000
            if ((Get-ControlText $Address) -cne "$($site.Url)/unicode#caf%C3%A9+tea" -or
                [SblInteraction]::GetScrollPos((Reader-Window),1) -le 0) { throw "Escaped link missed its section. $(State)" }
        }
        'Redirect to escaped anchor' = {
            Open-Case '/redirect-unicode' '^Redirected #caf%C3%A9\+tea '
            if ((Get-ControlText $Address) -cne "$($site.Url)/unicode#caf%C3%A9+tea" -or
                [SblInteraction]::GetScrollPos((Reader-Window),1) -le 0) { throw "Redirect missed its section. $(State)" }
        }
    }
    foreach ($check in $checks.GetEnumerator()) {
        try { & $check.Value }
        catch { $bad += "$($check.Key): $($_.Exception.Message)" }
    }
    if ($bad.Count) { throw ($bad -join "`n") }
    Quit
    Write-Host 'Interaction test passed.'
} finally {
    Stop-TestSite $site
    Quit
    for ($i = 0; $i -lt 20 -and (Test-Path -LiteralPath $profileDir); $i++) {
        Remove-Item -Recurse -Force -LiteralPath $profileDir -ErrorAction SilentlyContinue
        if (Test-Path -LiteralPath $profileDir) { Start-Sleep -Milliseconds 150 }
    }
    if (Test-Path -LiteralPath $profileDir) { Write-Warning "Left temp profile behind: $profileDir" }
}
