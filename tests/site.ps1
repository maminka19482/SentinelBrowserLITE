function Start-TestSite {
    $listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback,0)
    $listener.Start()
    $story = Get-Content -LiteralPath "$PSScriptRoot/fixtures/story.html" -Raw -Encoding utf8
    $job = Start-ThreadJob -ArgumentList $listener,$story -ScriptBlock {
        param($server,$story)
        while ($server.Server.IsBound) {
            try { $client = $server.AcceptTcpClient() } catch { break }
            try {
                $stream = $client.GetStream()
                $stream.ReadTimeout = 2500
                $reader = [IO.StreamReader]::new($stream)
                $req = $reader.ReadLine()
                if (!$req) { continue }
                $url = ($req -split ' ')[1]
                while ($reader.ReadLine()) { }
                $html = switch ($url) {
                    '/next'  { '<title>Next page</title><p>Second page</p>' }
                    '/popup' { '<title>Popup page</title><button onclick="window.close()">Close popup</button>' }
                    '/slow'  { '<title>Pending</title><script>setTimeout(()=>document.title="Late callback",1300)</script>' }
                    '/empty' { '<title>Empty document</title><script>void 0</script>' }
                    '/favicon.ico' { '' }
                    default  { $story }
                }
                $bytes = [Text.Encoding]::UTF8.GetBytes($html)
                $head = [Text.Encoding]::ASCII.GetBytes("HTTP/1.1 200 OK`r`nContent-Type: text/html; charset=utf-8`r`nContent-Length: $($bytes.Length)`r`nCache-Control: no-store`r`nConnection: close`r`n`r`n")
                $stream.Write($head)
                $stream.Write($bytes)
                $url
            } catch { } finally { $client.Dispose() }
        }
    }
    [pscustomobject]@{ Listener = $listener; Job = $job; Url = "http://127.0.0.1:$($listener.LocalEndpoint.Port)" }
}

function Stop-TestSite($site) {
    $site.Listener.Stop()
    $site.Job | Remove-Job -Force
}
