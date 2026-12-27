param([string]$Log = 'D:\SteamLibrary\steamapps\common\Hearts of Iron IV\hoi4mt_logs\hoi4mt.log',[int]$Last=6)
$ErrorActionPreference = 'Stop'
$windows = @()
$pending = $null
foreach($line in Get-Content -LiteralPath $Log){
    if($line -match 'HOI4-MT v.*initializing in'){
        $windows=@()
        $pending=$null
    }
    if($line -match '\[SupplyWindow\] hour=(\d+) passes=(\d+) sites=(\d+) dropped=(\d+) ms/pass=([\d.]+)'){
        $hour=$Matches[1]
        $passes=[int]$Matches[2]
        $count=[int]$Matches[3]
        $pending=@()
        if([int]$Matches[4] -gt 0 -or $count -lt 2){$pending=$null}
    }elseif($null -ne $pending -and $line -match '\[SupplyStage\] hour=(\d+) rva=(\S+) job=(-?\d+) calls=(\d+) items=([\d.]+) ms/pass=([\d.]+) share=([\d.]+) caller_ms/pass=([-\d.]+) caller_Mcycles/pass=([-\d.]+) max_ms=([\d.]+)'){
        if($Matches[1] -ne $hour){continue}
        $pending+=[pscustomobject]@{Hour=$hour;Key=$Matches[2]+' / '+$Matches[3];Calls=[int]$Matches[4];Items=[double]$Matches[5];Wall=[double]$Matches[6];Cpu=[double]$Matches[8];Cycles=[double]$Matches[9];Peak=[double]$Matches[10];Passes=$passes}
        if($pending.Count -eq $count){$windows+=[pscustomobject]@{Rows=$pending;Hour=$hour};$pending=$null}
    }
}
$selected=@($windows | Select-Object -Last $Last)
if(!$selected.Count){Write-Host 'No complete SupplyWindow yet';return}
$rows=$selected | ForEach-Object {$_.Rows}
$total=($rows | Measure-Object Wall -Sum).Sum
if($total -le 0){throw 'No elapsed time'}
Write-Host "Windows ending at simulation hours $($selected.Hour -join ', ')"
$result=foreach($g in ($rows | Group-Object Key)){
    $ms=($g.Group | Measure-Object Wall -Sum).Sum
    $cpu=($g.Group | Measure-Object Cpu -Sum).Sum
    $cycles=($g.Group | Measure-Object Cycles -Sum).Sum
    $calls=($g.Group | Measure-Object Calls -Sum).Sum
    $items=($g.Group|ForEach-Object {$_.Items*$_.Calls}|Measure-Object -Sum).Sum
    [pscustomobject]@{
        'RVA / job'=$g.Name
        Calls=$calls
        Items=[math]::Round($items/$calls,1)
        MsPerPass=[math]::Round($ms/$selected.Count,4)
        SharePct=[math]::Round(100*$ms/$total,2)
        CallerMs=if(!($g.Group|Where-Object Cpu -lt 0)){[math]::Round($cpu/$selected.Count,4)}
        CallerMcycles=if(!($g.Group|Where-Object Cycles -lt 0)){[math]::Round($cycles/$selected.Count,4)}
        MaxMs=($g.Group|Measure-Object Peak -Maximum).Maximum
    }
}
$result | Sort-Object MsPerPass -Descending
