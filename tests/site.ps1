function Start-TestSite {
    $listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback,0)
    $listener.Start()
    $story = Get-Content -LiteralPath "$PSScriptRoot/fixtures/story.html" -Raw -Encoding utf8
    $release = [Threading.ManualResetEventSlim]::new($false)
    $job = Start-ThreadJob -ArgumentList $listener,$story,$release -ScriptBlock {
        param($server,$story,$release)
        $largeBitmap = $null
        $reloads = 0
        while ($server.Server.IsBound) {
            try { $client = $server.AcceptTcpClient() } catch { break }
            try {
                $stream = $client.GetStream()
                $stream.ReadTimeout = 2500
                $reader = [IO.StreamReader]::new($stream)
                $req = $reader.ReadLine()
                if (!$req) { continue }
                $url = ($req -split ' ')[1]
                # Count the request even if the browser closes before reading the response.
                $url
                $length = -1
                while ($line = $reader.ReadLine()) {
                    if ($line -match '^Content-Length: (\d+)') { $length = [int]$Matches[1] }
                }
                $body = ''
                if ($length -gt 0 -and $url.StartsWith('/post-')) {
                    # The form sends percent-encoded ASCII, so each byte is one character.
                    if ($length -gt 1024) { throw 'Unexpected form length.' }
                    $chars = [char[]]::new($length)
                    if ($reader.ReadBlock($chars,0,$length) -ne $length) { throw 'Truncated form.' }
                    $body = [string]::new($chars)
                }
                $type = 'text/html; charset=utf-8'
                $status = '200 OK'
                $extra = ''
                $html = switch ($url) {
                    { $_ -match '^/blocking\?port=(\d+)$' } {
                        $hostUrl = "http://localhost:$($url.Split('=')[-1])"
                        @"
<title>Waiting</title><script src="/ordinary.js"></script><script src="$hostUrl/probe.js"></script>
<img src="$hostUrl/probe.png"><iframe src="$hostUrl/probe-frame"></iframe>
<div style="height:25px;background-image:url('$hostUrl/probe-css.png')"></div>
<script>window.onload=()=>document.title=!window.ordinary?'Broken':window.probe?'Allowed':'Filtered';</script>
"@
                    }
                    '/ordinary.js' { $type='text/javascript'; 'window.ordinary=true;' }
                    '/probe.js' { $type='text/javascript'; 'window.probe=true;' }
                    '/probe.png' { $type='image/png'; '' }
                    '/probe-frame' { '<p>Frame</p>' }
                    '/next'  { '<title>Next page</title><p>Second page</p>' }
                    '/interact' { @'
<!doctype html><title>Native actions</title><a href="/popup" target="_blank">Open a new tab</a>
<button id="act" type="button">Change text</button><p id="message">Before</p>
<form action="/search" method="get"><input type="text" name="q"><button>Search</button></form>
<script>document.getElementById('act').onclick=()=>{document.title='Clicked';document.getElementById('message').textContent='After';};</script>
'@ }
                    '/search?q=abc' { '<title>Search results</title><p>Your query was abc.</p>' }
                    '/editing' { @'
<title>Editing</title><form id="f" action="/wrong"><input id="q" name="q"><button>Go</button></form><div id="feedback"></div>
<script>
const input = document.getElementById('q');
input.oninput = () => { document.getElementById('feedback').style.height='2400px'; document.title = 'Typed ' + input.value; };
let submits = 0;
document.getElementById('f').onsubmit = e => { e.preventDefault(); document.title='Form received ' + input.value + ' ' + (++submits); };
</script>
'@ }
                    '/form-controls' { @'
<title>Controls</title><input type="checkbox" value="green" onchange="document.title='Check '+this.checked+' '+this.value">
<select onchange="document.title='Chose '+this.value"><option>red</option><option value="blue">Blue</option></select>
<form method="post" action="/posted"><button>Post empty</button></form>
'@ }
                    '/posted' { "<title>Server received $($req.Split(' ')[0]) $length</title>" }
                    { $_ -in '/submit-edit/get','/submit-edit/post' } {
                        $method = $url.Split('/')[-1]
                        $action = if ($method -eq 'get') { '/received' } else { '/post-updated' }
                        @"
<title>Edit $method</title><form action="$action" method="$method" id="form">
<input name="q" id="q" value=" before "><input type="hidden" name="tag" id="tag" value="old">
<button name="send" value="first">First</button>
<button name="send" value="second" onclick="document.getElementById('tag').value='a + b'">Second</button></form>
<script>document.getElementById('form').onsubmit = e => {
  const q = document.getElementById('q');
  q.value = q.value.trim() + ':' + (e.submitter ? e.submitter.value : 'missing');
};</script>
"@
                    }
                    '/post-updated' { "<title>Received $($req.Split(' ')[0]) $body</title>" }
                    '/submit-structure' { @'
<title>Edit fields</title><form action="/received" onsubmit="document.getElementById('old').setAttribute('disabled','')">
<input type="hidden" name="old" id="old" value="obsolete"><button name="send" value="ok">Go</button></form>
'@ }
                    '/submit-properties' { @'
<title>Field properties</title><form id="form" action="/received">
<input type="hidden" name="old" id="old" value="obsolete">
<input type="hidden" disabled name="original" id="kept" value="yes"><button>Go</button></form>
<script>document.getElementById('form').onsubmit = () => {
  document.getElementById('old').disabled = true;
  const kept = document.getElementById('kept');
  kept.disabled = false;
  kept.name = 'renamed';
};</script>
'@ }
                    '/interrupt-submit' { @'
<title>Cancel submit</title><form method="post" action="/post-unexpected" onsubmit="event.preventDefault(); while (true) {}">
<input type="hidden" name="q" value="original"><button>Submit</button></form>
<a href="/continued-submit" onclick="event.preventDefault(); document.title='Still running'">Continue</a>
'@ }
                    '/interrupt-click' { @'
<title>Cancel click</title><a href="/unexpected-click" onclick="event.preventDefault(); while (true) {}">Cancel</a>
<a href="/continued-click" onclick="event.preventDefault(); document.title='Still running'">Continue</a>
'@ }
                    { $_ -in '/post-unexpected','/unexpected-click' } { '<title>Unexpected navigation</title>' }
                    { $_ -in '/continued-submit','/continued-click' } { '<title>Continued</title>' }
                    { $_ -in '/pending/css','/pending/js' } {
                        $resource = if ($url -eq '/pending/css') { '<link rel="stylesheet" href="/held.css">' } else { '<script src="/held.js"></script>' }
                        "<title>Styles ready</title>$resource<form action='/received'><input id='q' name='q'><button>Submit</button></form><div style='height:2400px'></div>"
                    }
                    '/held.css' {
                        [void]$release.Wait(8000)
                        $type='text/css'
                        'body{padding-bottom:600px}'
                    }
                    '/held.js' {
                        [void]$release.Wait(8000)
                        $type='text/javascript'
                        @'
const field = document.getElementById('q');
document.title = 'Script read [' + field.value + ']';
field.oninput = () => document.title = 'Script input [' + field.value + ']';
'@
                    }
                    { $_ -match '^/post-form/(303|307|308)$' } {
                        $code = $url.Split('/')[-1]
                        "<title>Form $code</title><form method='post' action='/post-start/$code'><input type='hidden' name='q' value='a + b'><button>Send</button></form>"
                    }
                    { $_ -match '^/post-start/(303|307|308)$' } {
                        $code = $url.Split('/')[-1]
                        if (!$req.StartsWith('POST ') -or $body -cne 'q=a+%2B+b') { '<title>Invalid initial POST</title>' }
                        else {
                            $status = "$code Redirect"
                            $extra = "Location: /post-end/$code`r`n"
                            ''
                        }
                    }
                    { $_ -match '^/post-end/(303|307|308)$' } {
                        "<title>Redirect $($url.Split('/')[-1]) $($req.Split(' ')[0]) [$body]</title>"
                    }
                    '/burst' { @'
<title>Burst</title><form action="/received"><input name="q" id="q"></form><div id="feedback"></div>
<script>document.getElementById('q').oninput = function () {
  if (this.value.length === 1) document.getElementById('feedback').style.height = '2400px';
  document.title = 'Burst ' + this.value;
};</script>
'@ }
                    '/reject' { @'
<title>Reject edits</title><form action="/received"><input name="q" value="" oninput="this.value='';document.getElementById('result').style.height='2400px'">
<input name="check" type="checkbox" onchange="this.checked=false;document.getElementById('result').style.height='2600px'">
<select name="color" onchange="this.selectedIndex=0;document.getElementById('result').style.height='2800px'"><option selected>red</option><option>blue</option></select>
<button>Go</button></form><div id="result"></div>
'@ }
                    '/clear-selection' { @'
<title>Clear selection</title><form action="/received"><input type="hidden" name="other" value="ok"><select name="color" id="color"><option>red</option><option>blue</option></select><button>Go</button></form>
<script>const menu=document.getElementById('color');menu.selectedIndex=-1;document.title='Clear selection '+menu.selectedIndex;</script>
'@ }
                    '/reset-only' { '<title>Reset only</title><form action="/received"><input type="checkbox" name="accept" onchange="this.checked=false"><input type="hidden" name="other" value="ok"><button>Go</button></form>' }
                    '/format' { @'
<title>Format</title><form action="/received"><input id="letters" name="q"></form>
<script>document.getElementById('letters').oninput = function () {
  if (this.value === 'a') this.value = 'A';
  document.title = 'Format ' + this.value;
};</script>
'@ }
                    { $_ -like '/received?*' } { "<title>Received $($url.Substring(10))</title>" }
                    '/image-edit' { '<title>Image editing</title><form action="/search"><input name="q"></form><img src="/late.bmp"><style>img{width:1px}</style>' }
                    '/late.bmp' { Start-Sleep -Milliseconds 800; $type='image/bmp'; '' }
                    '/async' { '<title>Fetching</title><p id="result"></p><script>fetch("/data").then(r=>r.json()).then(r=>setTimeout(()=>{document.querySelector("#result").textContent=r.message;document.title=r.message},40));</script>' }
                    '/data' { $type='application/json'; '{"message":"Fetch complete"}' }
                    { $_ -in '/old/page','/old/fixed' } {
                        $base = if ($url -eq '/old/fixed') { '<base href="../assets/">' } else { '' }
                        @"
<title>Fetch paths</title>$base<button id="go">Request</button><script>
document.getElementById('go').onclick = () => {
  const before = fetch('item?before').then(r => r.text());
  history.pushState(null, '', '/new/page');
  const after = fetch('item?after').then(r => r.text());
  history.replaceState(null, '', '/last/page');
  const head = fetch('item?head', {method:'HEAD'}).then(r => r.status);
  Promise.all([before, after, head]).then(parts => document.title = 'Fetched ' + parts.join(' '));
};</script>
"@
                    }
                    { $_ -match '^/(old|new|last|assets)/item\?(before|after|head)$' } {
                        if (($url.EndsWith('?head')) -ne $req.StartsWith('HEAD ')) { $status = '405 Method Not Allowed' }
                        $url
                    }
                    '/check-method' { @'
<title>Checking method</title><script>
fetch('/head-start', {method:'head'}).then(async response => {
  const body = await response.text();
  document.title = response.status === 200 && body === '' ? 'HEAD preserved' : 'Method changed ' + response.status;
}).catch(() => document.title = 'Method rejected');
</script>
'@ }
                    '/head-start' {
                        if ($req.StartsWith('HEAD ')) { $status='303 See Other'; $extra="Location: /head-end`r`n" }
                        else { $status='405 Method Not Allowed' }
                        ''
                    }
                    '/head-end' {
                        if (!$req.StartsWith('HEAD ')) { $status='405 Method Not Allowed' }
                        'This body is only for GET.'
                    }
                    { $_ -match '^/redirect-head\?port=\d+$' } {
                        $port = $url.Split('=')[-1]
                        "<title>Checking HEAD origin</title><script>fetch('/head-out?port=$port',{method:'HEAD'}).then(()=>document.title='HEAD escaped').catch(()=>document.title='HEAD origin enforced')</script>"
                    }
                    { $_ -match '^/head-out\?port=\d+$' } {
                        if ($req.StartsWith('HEAD ')) {
                            $status='307 Temporary Redirect'
                            $extra="Location: http://127.0.0.1:$($url.Split('=')[-1])/foreign-head`r`n"
                        } else { $status='405 Method Not Allowed' }
                        ''
                    }
                    '/head-control' { @'
<title>Checking destination</title><script>
fetch('/foreign-head?direct', {method:'HEAD'}).then(response => {
  if (response.status === 200) document.title = 'HEAD destination reachable';
});
</script>
'@ }
                    { $_ -in '/foreign-head','/foreign-head?direct' } {
                        if (!$req.StartsWith('HEAD ')) { $status='405 Method Not Allowed' }
                        ''
                    }
                    '/viewport' { @'
<title>Viewport pending</title><p>Resize this window.</p><script>
function report(label) {
  const root = document.documentElement;
  document.title = label + ' ' + [window.innerWidth,window.innerHeight,root.clientWidth,root.clientHeight,window.devicePixelRatio*96].join(':');
}
report('Initial');
window.addEventListener('resize', e => {
  if (e.target === window && innerWidth === window.innerWidth && innerHeight === window.innerHeight && devicePixelRatio === window.devicePixelRatio) report('Resized');
});
</script>
'@ }
                    '/resize-navigation' { '<title>Waiting for resize</title><script>window.onresize=()=>{location.href="/next"}</script>' }
                    '/style' { '<title>Styled page</title><link rel="stylesheet" href="/page.css"><img src="/pixel.png" width="50" height="50"><p>Body</p>' }
                    '/page.css' { $type='text/css'; 'body{margin:0;background:#20a064}p{height:1600px}' }
                    '/picture-test' { @'
<title>Picture sources</title><base href="/article/"><link rel="stylesheet" href="/redirect.css">
<img src="icon.png"><div class="tile"></div><div class="tile"></div><p style="background-image:url('./icon.png')">Caption</p>
<div class="narrow"></div><script>
const picture = document.createElement('img'); document.body.appendChild(picture);
setTimeout(() => { picture.src = 'story.bmp'; }, 250);
</script>
'@ }
                    '/redirect.css' { $status='302 Found'; $extra="Location: /theme/sheet.css`r`n"; '' }
                    '/theme/sheet.css' { $type='text/css'; @'
.tile{height:30px;background-image:url(icon.png)}.unused{background-image:url(unused.png)}
@media (orientation:portrait){.narrow{height:30px;background-image:url(small.png)}}
'@ }
                    { $_ -in '/article/icon.png','/theme/icon.png','/theme/small.png' } { $type='image/png'; '' }
                    '/article/story.bmp' { $type='image/bmp'; '' }
                    '/picture-cap' {
                        '<title>Picture budget</title>' + ('<img src="/shared.png">' * 127) +
                            '<div style="background-image:url(/last.png)">Last</div><div style="background-image:url(/over.png)">Over</div>'
                    }
                    { $_ -in '/shared.png','/last.png','/over.png' } { $type='image/png'; '' }
                    '/gallery' { $story + '<img style="display:block" src="/one.bmp"><img style="display:block" src="/two.bmp">' }
                    { $_ -in '/one.bmp','/two.bmp' } { $type='image/bmp'; '' }
                    '/pixel.png' { $type='image/png'; '' }
                    '/redirect-fetch' { '<title>Checking origin</title><script>fetch("/outbound").then(()=>document.title="Wrong origin").catch(()=>document.title="Origin enforced")</script>' }
                    '/outbound' { $status='302 Found'; $extra="Location: http://localhost:$($server.LocalEndpoint.Port)/foreign`r`n"; '' }
                    { $_ -in '/foreign','/foreign?direct' } { '<title>GET destination reachable</title>' }
                    '/large-script' { '<title>Intact</title><script src="/too-large.js"></script><script>if(!window.partial)document.title="Size enforced"</script>' }
                    '/too-large.js' { $type='text/javascript'; 'window.partial=true;//' + ('a' * 1100000) }
                    '/popup' { '<title>Popup page</title><button onclick="window.close()">Close popup</button>' }
                    '/slow'  { Start-Sleep -Milliseconds 350; '<title>Pending</title><script>setTimeout(()=>document.title="Late callback",1300)</script>' }
                    '/empty' { '<title>Empty document</title><script>void 0</script>' }
                    '/hide-edit' { @'
<title>Before hiding</title><input id="field" value="draft">
<script>
let transitions = 0;
document.addEventListener('visibilitychange', () => {
  ++transitions;
  if (document.hidden) {
    document.getElementById('field').value = '';
    setTimeout(() => document.title = 'Settled ' + document.visibilityState + ' ' + transitions, 10);
  } else document.title = 'Resumed ' + transitions;
});
</script>
'@ }
                    '/fragment' { '<title>Stable article</title><article><p>Reader should stay open when the URL changes.</p></article><script>document.addEventListener("visibilitychange",()=>{if(document.hidden){history.replaceState(null,"","#updated");document.title="Fragment changed"}})</script>' }
                    '/anchors' { @'
<title>Anchors</title><a href="#section">Jump</a>
<button onclick="document.title='Read ['+document.location.hash+'] '+changes">Read</button>
<div style="height:2200px"></div><h2 id="section">Section</h2>
<script>let changes = 0; window.addEventListener('hashchange', () => ++changes);</script>
'@ }
                    '/hash-script?q=1' { @'
<title>Script anchor</title><button onclick="location.hash='step'">Jump</button>
<script>
let changes = 0, traversals = 0;
window.onpopstate = () => ++traversals;
window.onhashchange = e => document.title = 'Hash [' + location.hash + '] ' + (++changes) + ':' + traversals;
</script>
'@ }
                    '/state-links' { @'
<title>State links</title><button onclick="history.pushState(null,'','#one');history.replaceState(null,'','#two');document.title='State '+location.hash">Go</button>
<script>
let hashes = 0;
window.onhashchange = () => document.title = 'Traverse [' + location.hash + '] ' + (++hashes);
</script>
'@ }
                    '/state-path' { @'
<title>Path start</title><button id="go">Go</button><script>
const initialLength = history.length;
history.replaceState({page:0}, '', '/state-path');
document.getElementById('go').onclick = () => {
  history.pushState({page:1}, '', 'pages/one');
  history.pushState({page:2}, '', 'two');
  history.replaceState({page:3}, '', '?sort=new');
  document.title = 'Path count ' + (history.length - initialLength);
};
window.onpopstate = e => document.title = 'State page ' + e.state.page + ' ' + location.pathname + location.search;
</script>
'@ }
                    '/replace-source' { '<title>Replace source</title><button onclick="location.replace(''/next'')">Replace</button>' }
                    '/anchor-action' { '<title>Follow anchor</title><a href="#run">Jump</a><script>window.onhashchange=()=>location.assign("/next")</script>' }
                    '/reload-script' {
                        ++$reloads
                        "<title>Reload $reloads</title><button onclick='location.reload()'>Reload</button>"
                    }
                    '/redirect-section' { $status='302 Found'; $extra="Location: /forward-section#section`r`n"; '' }
                    '/redirect-unicode' { $status='302 Found'; $extra="Location: /unicode#caf%C3%A9+tea`r`n"; '' }
                    '/unicode' { @'
<title>Unicode</title><a href="#caf%C3%A9+tea">Jump</a><div style="height:2400px"></div><p id="café+tea">Tea</p>
<script>window.onhashchange = () => document.title = 'Jumped ' + location.hash;
if (location.hash) document.title = 'Redirected ' + location.hash;</script>
'@ }
                    '/forward-section' { $status='307 Temporary Redirect'; $extra="Location: /sections`r`n"; '' }
                    '/clear-section' { $status='302 Found'; $extra="Location: /sections#`r`n"; '' }
                    '/sections' { '<title>Sections</title><div style="height:2400px"></div><p id="section">Section</p><script>document.title="Section ["+location.hash+"]"</script>' }
                    '/favicon.ico' { '' }
                    default  { $story }
                }
                $bytes = [Text.Encoding]::UTF8.GetBytes($html)
                if ($url -in '/pixel.png','/article/icon.png','/theme/icon.png','/theme/small.png','/shared.png','/last.png','/over.png') {
                    $bytes = [Convert]::FromBase64String('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk+A8AAQUBAScY42YAAAAASUVORK5CYII=')
                }
                if ($url -in '/late.bmp','/article/story.bmp') {
                    $bytes = [byte[]]::new(54 + 4 * 2600)
                    $bytes[0] = 66; $bytes[1] = 77
                    foreach ($pair in @(@(2,$bytes.Length),@(10,54),@(14,40),@(18,1),@(22,2600),@(26,1),@(28,24))) {
                        [BitConverter]::GetBytes([int]$pair[1]).CopyTo($bytes,$pair[0])
                    }
                }
                if ($url -in '/one.bmp','/two.bmp') {
                    if (!$largeBitmap) {
                        $largeBitmap = [byte[]]::new(54 + 3 * 1000 * 1000)
                        $largeBitmap[0] = 66; $largeBitmap[1] = 77
                        foreach ($pair in @(@(2,$largeBitmap.Length),@(10,54),@(14,40),@(18,1000),@(22,1000),@(26,1),@(28,24))) {
                            [BitConverter]::GetBytes([int]$pair[1]).CopyTo($largeBitmap,$pair[0])
                        }
                    }
                    $bytes = $largeBitmap
                }
                $head = [Text.Encoding]::ASCII.GetBytes("HTTP/1.1 $status`r`n${extra}Content-Type: $type`r`nContent-Length: $($bytes.Length)`r`nCache-Control: no-store`r`nConnection: close`r`n`r`n")
                $stream.Write($head)
                if (!$req.StartsWith('HEAD ')) { $stream.Write($bytes) }
            } catch { Write-Verbose $_.Exception.Message } finally { $client.Dispose() }
        }
    }
    [pscustomobject]@{ Listener = $listener; Job = $job; Release = $release; Url = "http://127.0.0.1:$($listener.LocalEndpoint.Port)" }
}

function Stop-TestSite($site) {
    $site.Release.Set()
    $site.Listener.Stop()
    $site.Job | Remove-Job -Force
    $site.Release.Dispose()
}
