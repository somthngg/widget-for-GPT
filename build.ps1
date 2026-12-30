param([switch]$Test)
$ErrorActionPreference = 'Stop'
Push-Location $PSScriptRoot
try {
    $env:CGO_ENABLED = '1'
    [void][IO.Directory]::CreateDirectory((Join-Path $PSScriptRoot 'build'))
    if ($Test) {
        go test -count=1 ./...
        if ($LASTEXITCODE) { throw 'Go tests failed' }
        $flags = @('-DUNICODE','-D_UNICODE','-DNOMINMAX','-D_WIN32_WINNT=0x0A00','-O2','-std=c++20','-static')
        g++ @flags tests/calendar.cpp -o build/calendar.exe
        if ($LASTEXITCODE) { throw 'Cannot build calendar tests' }
        g++ @flags tests/visual.cpp -o build/visual.exe -ldcomp -ld3d11 -ldxgi -ldxguid -ld2d1 -ldwrite -lwindowscodecs -lole32 -luuid -luser32 -lgdi32
        if ($LASTEXITCODE) { throw 'Cannot build rendering tests' }
        Push-Location build
        try {
            .\calendar.exe
            if ($LASTEXITCODE) { throw 'Calendar tests failed' }
            .\visual.exe
            if ($LASTEXITCODE) { throw 'Rendering tests failed' }
        } finally { Pop-Location }
    }
    go build -trimpath -buildvcs=false -ldflags '-s -w -H windowsgui' -o build/Pulse.exe .
    if ($LASTEXITCODE) { throw 'Pulse build failed' }
    Get-Item -LiteralPath .\build\Pulse.exe | Select-Object Name, Length
} finally { Pop-Location }
