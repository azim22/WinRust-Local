param(
    [string]$SamplesCsv,
    [string]$FixtureLog,
    [ValidateSet('stock','winrust')][string]$Phase='stock',
    [switch]$SelfTest
)
$ErrorActionPreference='Stop'
function Parse-Rect([string]$Value) {
    if($Value -notmatch '^(-?\d+),(-?\d+),(-?\d+),(-?\d+)$'){throw "Invalid rectangle: $Value"}
    $r=@([int]$Matches[1],[int]$Matches[2],[int]$Matches[3],[int]$Matches[4])
    if($r[2] -le $r[0] -or $r[3] -le $r[1]){throw "Empty rectangle: $Value"}
    return ,$r
}
function Visible-Rect([string]$Value) {
    if(!$Value.StartsWith('visible:')){throw "Expected visible bar: $Value"}
    return ,(Parse-Rect $Value.Substring(8))
}
function Test-Overlap($A,$B) {
    return (([math]::Min($A[2],$B[2])-[math]::Max($A[0],$B[0])) -gt 1 -and
            ([math]::Min($A[3],$B[3])-[math]::Max($A[1],$B[1])) -gt 1)
}
function Verify-Geometry($Rows,$Lines,[string]$Mode) {
    if($Rows.Count -lt 10){throw 'Insufficient samples'}
    $work=Parse-Rect $Rows[0].work
    $bars=@()
    foreach($r in $Rows){
        if($r.power -ne 'Online'){throw 'Fixture power not online'}
        if($r.work -ne $Rows[0].work){throw 'Work area changed while sampling'}
        if($Mode -eq 'stock'){
            if($r.bar -ne 'missing'){throw 'Unexpected custom panel in stock phase'}
            $bar=Visible-Rect $r.native
        }else{
            if($r.native -notlike 'hidden:*' -or $r.bar_responding -ne 'True'){throw 'Native taskbar or custom response state incorrect'}
            $bar=Visible-Rect $r.bar
        }
        if(Test-Overlap $work $bar){throw 'Visible persistent bar overlaps reserved work area'}
        $bars+= ,$bar
    }
    $frames=@()
    foreach($line in $Lines){
        if($line -match '^maxframe=(.+) at_ms=\d+$'){$frames+= ,(Parse-Rect $Matches[1])}
    }
    if($frames.Count -lt 5){throw 'Insufficient observed maximized DWM frames'}
    foreach($frame in $frames){
        if($frame[0] -lt $work[0]-1 -or $frame[1] -lt $work[1]-1 -or $frame[2] -gt $work[2]+1 -or $frame[3] -gt $work[3]+1){throw 'Maximized DWM frame exceeds work area'}
        foreach($bar in $bars){if(Test-Overlap $frame $bar){throw 'Maximized DWM frame overlaps bar'}}
    }
    [pscustomobject]@{phase=$Mode;samples=$Rows.Count;frames=$frames.Count;workarea=($work -join ',');overlap=$false}
}
if($SelfTest){
    function Row([string]$w='0,0,1920,1032',[string]$n='visible:0,1032,1920,1080',[string]$b='missing',[string]$response=''){
        [pscustomobject]@{work=$w;native=$n;bar=$b;bar_responding=$response;power='Online'}
    }
    function Assert-Reject([scriptblock]$Body,[string]$Expected){
        try{& $Body|Out-Null}catch{if($_.Exception.Message -like "*$Expected*"){return};throw}
        throw "Expected rejection: $Expected"
    }
    $rows=@(1..12|ForEach-Object{Row})
    $frames=@(1..5|ForEach-Object{'maxframe=0,0,1920,1032 at_ms=1'})
    Verify-Geometry $rows $frames 'stock'|Out-Null
    $custom=@(1..12|ForEach-Object{Row '0,0,1920,1035' 'hidden:0,1032,1920,1080' 'visible:0,1035,1920,1080' 'True'})
    Verify-Geometry $custom (@('maxframe=0,0,1920,1035 at_ms=1')*5) 'winrust'|Out-Null
    Assert-Reject {Verify-Geometry $rows (@('maxframe=0,0,1920,1038 at_ms=1')*5) 'stock'} 'exceeds work area'
    Assert-Reject {Verify-Geometry $rows @() 'stock'} 'Insufficient observed'
    Assert-Reject {Verify-Geometry @(1..4|ForEach-Object{Row}) $frames 'stock'} 'Insufficient samples'
    Assert-Reject {Verify-Geometry (@($rows[0..10])+@(Row '0,0,1920,1030')) $frames 'stock'} 'Work area changed'
    Assert-Reject {Verify-Geometry @(1..12|ForEach-Object{Row '0,0,1920,1032' 'visible:0,1020,1920,1080'}) $frames 'stock'} 'overlaps reserved'
    Assert-Reject {Verify-Geometry @(1..12|ForEach-Object{Row '0,0,1920,1035' 'visible:0,1032,1920,1080' 'visible:0,1035,1920,1080' 'True'}) $frames 'winrust'} 'response state incorrect'
    'PASS: 8 geometry verifier scenarios'
    return
}
if(!$SamplesCsv -or !$FixtureLog){throw 'Specify both recorded synthetic fixture files, or -SelfTest'}
$rows=@(Import-Csv -LiteralPath $SamplesCsv)
$lines=@(Get-Content -LiteralPath $FixtureLog)
Verify-Geometry $rows $lines $Phase | ConvertTo-Json -Compress
