function Start-TestSite {
    $listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback,0)
    $listener.Start()
    $story = Get-Content -LiteralPath "$PSScriptRoot/fixtures/story.html" -Raw -Encoding utf8
    $release = [Threading.ManualResetEventSlim]::new($false)
    $job = Start-ThreadJob -ArgumentList $listener,$story,$release,"$PSScriptRoot/fixtures/playback.mp4" -ScriptBlock {
        param($server,$story,$release,$clipPath)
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
                $cookie = ''
                $accept = $requestedWith = $origin = ''
                while ($line = $reader.ReadLine()) {
                    if ($line -match '^Accept: (.*)$') { $accept = $Matches[1] }
                    if ($line -match '^X-Requested-With: (.*)$') { $requestedWith = $Matches[1] }
                    if ($line -match '^Content-Length: (\d+)') { $length = [int]$Matches[1] }
                    if ($line -match '^Cookie: (.*)$') { $cookie = $Matches[1] }
                    if ($line -match '^Origin: (.*)$') { $origin = $Matches[1] }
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
                $wireEncoding = $null
                $wireBom = $false
                $html = switch ($url) {
                    '/encoding-http' {
                        $type='text/html; charset=ISO-8859-1'
                        $wireEncoding=[Text.Encoding]::GetEncoding(1252)
                        @'
<!doctype html><meta charset=utf-8><title>Waiting</title><p id=text>Menü € “tea”</p>
<script>window.onload=()=>document.title=document.getElementById('text').textContent === 'Men\u00fc \u20ac \u201ctea\u201d' ? 'HTTP encoding passed' : 'FAILED: HTTP encoding';</script>
'@
                    }
                    '/encoding-bom' {
                        $type='text/html; charset=ISO-8859-1'
                        $wireEncoding=[Text.Encoding]::BigEndianUnicode
                        $wireBom=$true
                        @'
<!doctype html><meta charset=windows-1252><title>Waiting</title><p id=text>日本 € 😀</p>
<script>window.onload=()=>document.title=document.getElementById('text').textContent === '\u65e5\u672c \u20ac \ud83d\ude00' ? 'BOM encoding passed' : 'FAILED: BOM encoding';</script>
'@
                    }
                    '/cors-seed' { $extra="Set-Cookie: module=secret; Path=/`r`n"; '<title>CORS seeded</title>' }
                    { $_ -match '^/module-cors\?port=\d+$' } {
                        $port = $url.Split('=')[-1]
                        @"
<title>Loading CORS modules</title>
<script type=importmap>{"imports":{"remote":"http://127.0.0.1:$port/cors/start.js"}}</script>
<script>window.ready=[]; window.hits=0; window.partial=false;
window.onload=async()=>{
  try { await Promise.all(ready); document.title='CORS modules '+[remote,secure,inserted,meta,hits,partial].join(':'); }
  catch(e){document.title='FAILED: '+e.message;}
};</script>
<script type=module src="http://127.0.0.1:$port/cors/start.js"></script>
<script type=module>import 'remote';</script>
<script type=module crossorigin="USE-CREDENTIALS" src="http://127.0.0.1:$port/cors/secure.js"></script>
<script>
ready.push(new Promise((resolve,reject)=>{
  const el=document.createElement('script'); el.type='module'; el.crossOrigin='use-credentials';
  el.src='http://127.0.0.1:$port/cors/inserted.js'; el.onload=resolve; el.onerror=reject; document.head.append(el);
}));
</script>
"@
                    }
                    '/cors/start.js' {
                        $type='text/javascript'; $extra="Access-Control-Allow-Origin: *`r`n"
                        if ($origin -and !$cookie) { @'
import {n} from './value.js'; import './empty.js'; import data from './config' with {type:'json'};
++hits; window.meta=import.meta.url.endsWith('/cors/start.js');
ready.push(import('./later.js').then(m=>window.remote=n+data+m.n));
'@ } else { 'throw Error("anonymous module credentials")' }
                    }
                    '/cors/value.js' { $type='text/javascript'; $extra="Access-Control-Allow-Origin: *`r`n"; 'export const n=20' }
                    '/cors/empty.js' { $type='text/javascript'; $extra="Access-Control-Allow-Origin: *`r`n"; '' }
                    '/cors/config' { $type='application/json'; $extra="Access-Control-Allow-Origin: *`r`n"; '2' }
                    '/cors/later.js' { $type='text/javascript'; $extra="Access-Control-Allow-Origin: *`r`n"; 'export const n=20' }
                    '/cors/secure.js' {
                        $type='text/javascript'; $extra="Access-Control-Allow-Origin: $origin`r`nAccess-Control-Allow-Credentials: true`r`n"
                        if ($origin -and $cookie -ceq 'module=secret') { @'
import {n} from './secure-value.js';
ready.push(import('./secure-later.js').then(m=>window.secure=n+m.n));
'@ } else { 'throw Error("credentialed entry")' }
                    }
                    { $_ -in '/cors/secure-value.js','/cors/secure-later.js','/cors/inserted.js' } {
                        $type='text/javascript'; $extra="Access-Control-Allow-Origin: $origin`r`nAccess-Control-Allow-Credentials: true`r`n"
                        if ($origin -and $cookie -ceq 'module=secret') {
                            if ($url -eq '/cors/inserted.js') { 'window.inserted=42' } else { 'export const n=21' }
                        } else { 'throw Error("credentialed dependency")' }
                    }
                    { $_ -in '/foreign.js','/foreign-dep.js','/foreign-hop.js' } {
                        $type='text/javascript'; 'window.partial=true; export const n=0'
                    }
                    { $_ -match '^/web-api\?port=\d+$' } {
                        $extra = "Set-Cookie: a=1; Path=/; HttpOnly`r`n"
                        [IO.File]::ReadAllText((Join-Path (Split-Path $clipPath) 'web-api.html'))
                    }
                    '/api/data?item=one&item=two' {
                        $type = 'application/json'
                        $extra = "X-Label: data`r`nSet-Cookie: b=2; Path=/; HttpOnly`r`n"
                        if ($accept -ceq 'application/json' -and $cookie -ceq 'a=1') { '{"ok":true}' } else { '{}' }
                    }
                    '/api/anon' {
                        $extra = "Set-Cookie: ignored=1; Path=/`r`n"
                        if (!$cookie) { 'empty' } else { 'unexpected' }
                    }
                    '/api/redirect' { $status='302 Found'; $extra="Location: missing`r`n"; '' }
                    '/api/missing' {
                        $status='404 Not Found'; $type='application/json'
                        $extra="X-Label: xhr`r`nSet-Cookie: c=3; Path=/`r`n"
                        if ($accept -ceq 'application/json' -and $requestedWith -ceq 'XMLHttpRequest' -and
                            (($cookie -split '; ' | Sort-Object) -join ',' -ceq 'a=1,b=2')) { '{"ok":true}' } else { '{}' }
                    }
                    '/api/head' { if ($req.StartsWith('HEAD ')) { 'head' } else { 'wrong' } }
                    { $_ -in '/api/manual','/api/deny' } { $status='302 Found'; $extra="Location: /never`r`n"; '' }
                    '/api/held' { [void]$release.Wait(10000); 'late' }
                    { $_ -match '^/inserted-scripts\?port=\d+$' } {
                        [IO.File]::ReadAllText((Join-Path (Split-Path $clipPath) 'inserted-scripts.html'))
                    }
                    '/app/element-redirect.js' { $status='302 Found'; $extra="Location: /pkg/first.js`r`n"; '' }
                    '/pkg/first.js' {
                        $type='text/javascript; charset=utf-8'
                        @'
if (!ready || document.currentScript.id !== 'one' || document.currentScript.isConnected) throw Error('first');
order.push('classic'); child = import('./value.js');
'@
                    }
                    '/pkg/value.js' { $type='application/javascript'; 'export const number=42;' }
                    '/app/element.js' {
                        $type='application/javascript'
                        "import {number} from '/pkg/value.js'; export {number}; ++hits; order.push('module');"
                    }
                    '/element-missing.js' { $status='404 Not Found'; $type='text/javascript'; 'window.partial=true;' }
                    '/modules' { @'
<title>Waiting for modules</title><base href="/app/">
<script type="module" src="go.js"></script><script type="module" src="/app/lib/../go.js#again"></script>
<script type="module">import {answer} from './lib/value.js'; import '/app/lib/../answer.js'; order += ':' + answer;</script>
<script>window.order='classic'; window.onerror=()=>order+=':error';
document.addEventListener('DOMContentLoaded',()=>document.title=order+':ready');</script>
<script nomodule>order+=':legacy'</script><script nomodule src="legacy.js"></script>
'@ }
                    '/app/legacy.js' { $type='text/javascript'; "order += ':fallback';" }
                    '/app/go.js' { $status='302 Found'; $extra="Location: /app/lib/main.js`r`n"; '' }
                    '/app/lib/main.js' {
                        $type='application/javascript; charset=utf-8'
                        @'
import {answer} from './value.js';
import './empty.js';
// import './comment.js';
const text = "import './string.js'";
const lazy = () => import('./unused.js');
order += import.meta.url.endsWith('/app/lib/main.js') ? ':' + answer : ':wrong';
'@
                    }
                    '/app/lib/value.js' { $type='text/javascript'; "export {answer} from '../answer.js';" }
                    '/app/lib/empty.js' { $type='text/javascript'; '' }
                    '/app/answer.js' { $type='text/javascript'; "order += ':once'; export const answer = 42;" }
                    { $_ -match '^/module-maps\?port=\d+$' } {
                        $port = $url.Split('=')[-1]
                        @"
<title>Loading import maps</title><base href="/maps/">
<script type="importmap" src="external.json"></script>
<script type="importmap" id="map">{"imports":{"pkg/":"./lib/","pkg/a":"./shared.js","alias":"./shared.js",
 "blocked":null,"foreign":"http://127.0.0.1:$port/foreign.js","/disabled.js":null},
 "scopes":{"./nested/":{"alias":"./scoped.js","blocked":null}}}</script>
<script type="importmap">{"imports":{"alias":"./wrong.js","also":"./shared.js"}}</script>
<script id="classic">
window.count = 0;
window.ok = document.currentScript.id === 'classic' && HTMLScriptElement.supports('importmap') &&
            JSON.parse(document.getElementById('map').text).imports.alias === './shared.js';
window.onload = async () => {
    try {
        const [first,second,third] = await Promise.all([import('alias'),import('also'),import('pkg/late.js')]);
        const failures = await Promise.allSettled([import('blocked'),import('foreign'),import('/disabled.js'),import('pkg/../escape.js')]);
        if (!ok || first !== second || first.n !== 2 || count !== 1 || third.n !== 2 || window.answer !== 42 ||
            !failures.every(x => x.status === 'rejected')) throw Error('map resolution');
        document.title = 'Import maps passed';
    } catch(e) { document.title = 'FAILED: ' + e.message; }
};
</script>
<script type=module src="entry.js"></script>
<script type=module>import {n} from 'pkg/a'; window.answer = n + window.scoped;</script>
"@
                    }
                    '/maps/entry.js' { $status='302 Found'; $extra="Location: /maps/nested/main.js`r`n"; '' }
                    '/maps/nested/main.js' {
                        $type='text/javascript'
                        "import {n} from 'alias'; window.scoped=import.meta.resolve('alias').endsWith('/maps/scoped.js') && import.meta.resolve('./unused.js').endsWith('/maps/nested/unused.js') ? n : 0;"
                    }
                    '/maps/scoped.js' { $type='text/javascript'; 'export const n=40' }
                    '/maps/shared.js' { $type='text/javascript'; '++window.count; export const n=2' }
                    '/maps/lib/late.js' { $type='text/javascript'; "export {n} from 'pkg/a';" }
                    { $_ -match '^/module-json\?port=\d+$' } {
                        [IO.File]::ReadAllText((Join-Path (Split-Path $clipPath) 'json-modules.html'))
                    }
                    '/data/number.js' { $type='text/javascript'; 'export const n=2' }
                    '/data/config' { $status='302 Found'; $extra="Location: /data/config.json`r`n"; '' }
                    '/data/config.json' { $type='Application/Config+JSON; charset=utf-8'; '{"answer":40}' }
                    '/data/main.js' {
                        $type='application/javascript'
                        @'
import value from './value' with {type:'json'};
import {n} from './second.js';
export {default as config} from 'also' with {type:'json'};
export const answer = value + n;
'@
                    }
                    '/data/value' { $type='text/json'; '39' }
                    '/data/second.js' { $type='text/javascript'; 'export const n=3' }
                    '/data/named.js' {
                        $type='text/javascript'; "import {answer} from 'config' with {type:'json'}; window.partial=true;"
                    }
                    '/data/wrong.js' { $type='text/javascript'; '42' }
                    '/data/bad-mime' { $type='bad type/example+json'; '42' }
                    '/data/no-type' { $type=''; '42' }
                    '/data/malformed' { $type='application/json'; 'window.partial=true;' }
                    '/data/missing' { $status='404 Not Found'; $type='application/json'; '42' }
                    '/data/large' { $type='application/json'; '42' + (' ' * 1048576) }
                    '/module-inserted-map' { @'
<title>Inserting import map</title><base href="/maps/"><body><script>
window.count=0;
const map = document.createElement('script'); map.type='importmap';
map.text='{"imports":{"pkg/a":"./shared.js","pkg/":"./lib/"}}';
document.head.append(map);
const module = document.createElement('script'); module.type='module';
module.text="import {n} from 'pkg/late.js'; window.number=n";
document.body.append(module);
window.onload=()=>document.title='Inserted map '+window.number+':'+count;
</script>
'@ }
                    { $_ -match '^/module-dynamic\?port=\d+$' } {
                        $port = $url.Split('=')[-1]
                        @"
<title>Loading dynamic modules</title><base href="/assets/">
<script>window.otherOrigin='http://127.0.0.1:$port'; window.hits=0;
window.inline=import('./shared.js');</script>
<script src="/classic-redirect.js"></script>
"@
                    }
                    '/classic-redirect.js' { $status='302 Found'; $extra="Location: /chunks/start.js`r`n"; '' }
                    '/chunks/start.js' {
                        $type='text/javascript'
                        @'
window.onload=async () => {
    try {
        const [a,b,c]=await Promise.all([import('./main.js'),import('/chunks/../chunks/main.js#again'),inline]);
        const late=await a.more();
        const errors=await Promise.allSettled([import('/module-text.js'),import(otherOrigin+'/foreign.js'),
            import('/module-out?port='+otherOrigin.split(':').pop()),import('/chunks/failed.js')]);
        document.title='Dynamic '+[a===b,a.value,c.answer,late.result,hits,errors.filter(e=>e.status==='rejected').length].join(':');
    } catch (e) { document.title='FAILED: '+e.message; }
};
'@
                    }
                    '/chunks/main.js' { $status='302 Found'; $extra="Location: /assets/index.js`r`n"; '' }
                    '/assets/index.js' {
                        $type='application/javascript'
                        @'
import {answer} from './shared.js'; import './a.js'; import './b.js';
export const value=await Promise.resolve(import.meta.url.endsWith('/assets/index.js') ? answer+1 : 0);
export function more(){return import('./more.js');}
'@
                    }
                    '/assets/shared.js' { $type='text/javascript'; 'window.hits++; export const answer=41;' }
                    '/assets/a.js' { $type='text/javascript'; 'window.hits++;' }
                    '/assets/b.js' { $type='text/javascript'; 'window.hits++;' }
                    '/assets/more.js' { $type='text/javascript'; "import './shared.js'; export const result='late';" }
                    '/chunks/failed.js' { $type='text/javascript'; "import '/module-text.js'; window.hits++;" }
                    { $_ -match '^/module-errors\?port=\d+$' } {
                        $port = $url.Split('=')[-1]
                        @"
<title>Module policy</title><script>window.errors=0; window.onerror=()=>errors++;
window.onload=()=>document.title='Errors '+errors+' '+window.done+' '+(window.partial || false)</script>
<script type="module" src="http://127.0.0.1:$port/foreign.js"></script>
<script type="module" src="/module-out?port=$port"></script>
<script type="module">import 'http://127.0.0.1:$port/foreign-dep.js'</script>
<script type="module">import '/module-text.js'; window.partial=true</script>
<script type="module" src="/too-large.js"></script>
<script type="module">window.done='ok'</script>
"@
                    }
                    { $_ -match '^/module-out\?port=\d+$' } {
                        $status='302 Found'; $port = $url.Split('=')[-1]
                        $extra="Location: http://127.0.0.1:$port/foreign-hop.js`r`n"; ''
                    }
                    '/module-text.js' { $type='text/plain'; "import './forbidden.js'; window.partial=true;" }
                    '/module-pair' { @'
<title>Paired requests</title><script>
window.errors=0; window.onerror=()=>errors++;
window.onload=()=>document.title='Pair '+errors+' '+(window.partial || false)+' '+window.independent;
</script>
<script type="module">import '/module-text.js'; import '/pair-good.js'; window.partial=true</script>
<script type="module">window.independent='ok'</script>
'@ }
                    '/pair-good.js' { $type='text/javascript'; "import '/pair-leaf.js'; window.partial=true;" }
                    '/pair-leaf.js' { $type='text/javascript'; 'window.partial=true;' }
                    '/module-transfer' { @'
<title>Transfer budget</title><script>window.onerror=()=>document.title='Transfer stopped'</script>
<script type="module" src="/transfer-1.js"></script>
'@ }
                    { $_ -match '^/transfer-\d+\.js$' } {
                        $type='text/javascript'
                        $n=[int]$url.Split('-')[1].Split('.')[0]
                        $next=if ($n -lt 13) { "import '/transfer-$($n+1).js';" } else { '' }
                        ($next+"document.title='Overflow';").PadRight(1MB)
                    }
                    '/module-cap' {
                        $imports = (1..5 | ForEach-Object { "import '/cap-$_.js';" }) -join ''
                        '<title>Module limit</title><script>window.onerror=()=>document.title="Capped"</script>' +
                            ('<script>0</script>' * 124) + "<script type='module'>$imports document.title='Overflow'</script>"
                    }
                    { $_ -match '^/cap-\d.js$' } { $type='text/javascript'; '' }
                    '/module-wide' { @'
<title>Wide graph</title><script>window.sum=0; window.onerror=msg=>document.title='FAILED: wide graph '+msg;</script>
<script type="module">import '/wide-index.js'; import '/wide-1.js'; window.onload=()=>document.title='Wide '+sum;</script>
'@ }
                    '/wide-index.js' {
                        $type='text/javascript'
                        ((1..154 | ForEach-Object { "import '/wide-$_.js';" }) -join '') + "import '/wide-154.js#again';"
                    }
                    { $_ -match '^/wide-\d+\.js$' } { $type='text/javascript'; "window.sum += $($url.Split('-')[1].Split('.')[0]);" }
                    '/module-oversize' {
                        $imports = (1..257 | ForEach-Object { "import '/wide-$_.js';" }) -join ''
                        '<title>Wide graph</title><script>window.onerror=()=>document.title="Rejected graph"</script>' +
                            "<script type='module'>$imports document.title='Overflow'</script>"
                    }
                    '/module-await' { @'
<title>Waiting</title><script>
window.onerror = message => document.title += ':' + message;
window.onload = () => document.title += ':load';
</script><script type="module">
await Promise.resolve();
document.title = 'First';
await new Promise(resolve => setTimeout(resolve, 0));
document.title += ':timer';
throw Error('late');
</script>
'@ }
                    { $_ -in '/module-startup','/module-startup?resize','/module-startup?hidden','/module-startup?edit' } { @'
<title>Starting</title><input name="q"><main style="height:2400px">Initial layout</main><script type="module">
const width = innerWidth;
if (location.search === '?resize') {
    addEventListener('resize', () => { if (width !== innerWidth) document.title = 'Resized after load'; });
}
if (location.search === '?hidden') {
    document.addEventListener('visibilitychange', () => { if (document.hidden) document.title = 'Hidden after load'; });
}
window.onload = () => {
    document.title = 'Private';
    const row = document.querySelector('main');
    const until = Date.now() + 750;
    do { row.textContent = String(Date.now()); } while (Date.now() < until);
    document.title = 'Finished';
    if (location.search === '?edit') {
        const field = document.querySelector('input');
        field.oninput = () => document.title = 'Typed [' + field.value + ']';
        setTimeout(() => document.title = 'Read [' + field.value + ']', 0);
    }
};
</script>
'@ }
                    { $_ -match '^/busy/\d+$' } {
                        if (!$release.Wait(10000)) { throw 'Startup fixture was never released.' }
                        $index = $url.Split('/')[-1]
                        @"
<title>Busy $index</title><p>Loading</p><script>
const row = document.querySelector('p'), until = Date.now() + 2400;
do { row.textContent = String(Date.now()); } while (Date.now() < until);
document.title = 'Done $index';
</script>
"@
                    }
                    '/module-layout' { @'
<title>Measuring page</title><style>body{margin:0}main{margin-left:14px;width:120px;height:30px;padding:3px;border:2px solid red}</style>
<main>First</main><script type="module">
addEventListener('DOMContentLoaded', () => {
    const el = document.querySelector('main');
    const rect = el.getBoundingClientRect();
    document.title = 'Box ' + [rect.x,rect.y,rect.right,rect.bottom,rect.width,rect.height].join(',');
});
</script>
'@ }
                    '/video' {
                        $extra = "Set-Cookie: media=ok; HttpOnly; Path=/`r`n"
                        '<title>Video fixture</title><base href="/clips/"><video controls muted autoplay src="sample.mp4"><source src="wrong.mp4"></video>'
                    }
                    '/video/sources' {
                        '<title>Video sources</title><video controls><source src="/wrong.playlist" type="application/x-mpegURL"><source src="/redirect-clip" type="video/mp4; codecs=avc1"></video><script>document.body.setAttribute("lang","en");</script>'
                    }
                    '/video/prevent' { '<title>Cancel video</title><video controls src="/wrong.mp4" onclick="event.preventDefault();document.title=&quot;Prevented&quot;"></video>' }
                    '/video/change' { '<title>Change video</title><video src="/wrong.mp4" onclick="this.src=&quot;/clips/sample.mp4&quot;;this.muted=true;this.loop=true;document.title=&quot;Changed clip&quot;"></video>' }
                    '/video/drop' { '<title>Drop source</title><video src="/wrong.mp4" onclick="this.removeAttribute(&quot;src&quot;);document.title=&quot;Dropped source&quot;"></video>' }
                    '/video/remove' { '<title>Remove video</title><video src="/wrong.mp4" onclick="this.remove();document.title=&quot;Removed video&quot;"></video>' }
                    '/video/error' { '<title>Bad video</title><video src="/bad.mp4"></video>' }
                    '/video/print' {
                        $extra = "Set-Cookie: media=ok; HttpOnly; Path=/`r`n"
                        '<title>Print during playback</title><video src="/clips/sample.mp4" muted loop onclick="setTimeout(()=>location.assign(''/next''),3500)"></video>'
                    }
                    '/video/wait' { '<title>Slow video</title><video src="/wait.mp4"></video>' }
                    '/wait.mp4' { [void]$release.Wait(10000); $type='video/mp4'; 'wait' }
                    '/bad.mp4' { $type='video/mp4'; '#EXTM3U' }
                    '/redirect-clip' { $status='302 Found'; $extra="Location: /clips/sample.mp4`r`n"; '' }
                    '/clips/sample.mp4' { $type='video/mp4'; '' }
                    { $_ -match '^/store/seed/([AB])$' } {
                        $id = $url[-1]
                        $extra = "Set-Cookie: server=$id; HttpOnly; Path=/; Max-Age=3600`r`nSet-Cookie: transient=$id; Path=/`r`n"
                        $empty = [int](!$cookie)
                        @"
<title>Seed</title><script>
try {
  if (!$empty || localStorage.length || sessionStorage.length || document.cookie !== 'transient=$id') throw Error('initial state');
  document.cookie = 'visible=$id; Path=/; Max-Age=3600';
  document.cookie = 'server=changed; Path=/';
  localStorage.setItem('name','$id'); sessionStorage.name = '$id';
  fetch('/store/verify/$id').then(r=>r.text()).then(s=>document.title=s);
} catch(e) { document.title='FAILED: seed $id '+e; }
</script>
"@
                    }
                    { $_ -match '^/store/verify/[AB]$' } {
                        $id = $url[-1]
                        $type = 'text/plain'
                        if ((($cookie -split '; ' | Sort-Object) -join ',') -ceq "server=$id,transient=$id,visible=$id") { "Seeded $id" }
                        else { 'FAILED: same-origin HTTP cookies' }
                    }
                    { $_ -match '^/store/read/[a-z]+$' } {
                        $label = $url.Split('/')[-1]
                        $wire = (($cookie -split '; ' | Sort-Object) -join ',')
                        if ($wire -notmatch '^[A-Za-z,=]*$') { '<title>FAILED: unexpected HTTP cookie</title>'; break }
                        @"
<title>Reading</title><script>
try {
  if ('$label'==='reload') sessionStorage.count = Number(sessionStorage.count || 0) + 1;
  if ('$label'==='newtab') sessionStorage.name = (sessionStorage.name || '') + 'N';
  document.title=['$label',localStorage.name||'-',sessionStorage.name||'-',sessionStorage.count||'-',
    document.cookie.split('; ').sort().join(',')||'-','$wire'||'-'].join(' ');
} catch(e) { document.title='FAILED: read '+e; }
</script>
"@
                    }
                    { $_ -match '^/store/embed\?port=\d+$' } {
                        $port = $url.Split('=')[-1]
                        @"
<base href='http://127.0.0.1:$port/'><title>Embedding</title><script src='/store/third.js'></script>
<script>document.title=window.anonymous && localStorage.name==='B' && sessionStorage.name==='B' && document.cookie==='transient=B; visible=B' ? 'Isolated embed' : 'FAILED: embed';</script>
"@
                    }
                    '/store/third.js' {
                        $type = 'text/javascript'
                        $extra="Set-Cookie: foreign=bad; Path=/; Max-Age=3600`r`n"
                        if (!$cookie) { 'window.anonymous=true;' } else { 'window.anonymous=false;' }
                    }
                    { $_ -match '^/store/redirect\?port=\d+$' } {
                        $port=$url.Split('=')[-1]
                        $status='302 Found'
                        $extra="Location: http://127.0.0.1:$port/store/read/redirected`r`nSet-Cookie: hop=B; Path=/`r`n"
                        ''
                    }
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
                    '/imports' { '<title>Imported styles</title><link rel="stylesheet" href="/start.css"><div id="panel">Imported layout</div>' }
                    '/start.css' { $status='302 Found'; $extra="Location: /assets/base.css`r`n"; '' }
                    '/assets/base.css' { $type='text/css'; '@import "nested/one.css" print; @import url(nested/one.css#same) screen;' }
                    '/assets/nested/one.css' { $type='text/css'; '@import "two.css"; @import "wrong.css";' }
                    '/assets/nested/two.css' { $type='text/css'; '@import "one.css"; #panel { height: 2950px; background:url(mark.svg) no-repeat; }' }
                    '/assets/nested/wrong.css' { '<title>Wrong MIME type</title>' }
                    '/assets/nested/mark.svg' { $type='image/svg+xml'; '<svg width="20" height="20"><circle cx="10" cy="10" r="10" fill="green"/></svg>' }
                    '/favicon.ico' { '' }
                    default  { $story }
                }
                $bytes = [Text.Encoding]::UTF8.GetBytes($html)
                if ($wireEncoding) {
                    $bytes = $wireEncoding.GetBytes($html)
                    if ($wireBom) { $bytes = [byte[]]($wireEncoding.GetPreamble() + $bytes) }
                }
                if ($url -eq '/clips/sample.mp4' -and $cookie -eq 'media=ok') { $bytes = [IO.File]::ReadAllBytes($clipPath) }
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
