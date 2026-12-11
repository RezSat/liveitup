param(
    [Parameter(Mandatory=$true)][string]$Executable,
    [Parameter(Mandatory=$true)][string]$Video,
    [ValidateRange(0,3)][int]$Rotation=0,
    [ValidateSet('gpu','dxva','lean','delta','planar','rgb')][string[]]$Modes=@('gpu','dxva'),
    [ValidateRange(1,10)][int]$Repeat=2,
    [ValidateRange(1,1800)][int]$WarmupSeconds=20,
    [ValidateRange(1,1800)][int]$MeasureSeconds=90,
    [string]$OutputDirectory,
    [switch]$RequireBattery
)
$ErrorActionPreference='Stop'
$exe=(Resolve-Path -LiteralPath $Executable).Path
$source=(Resolve-Path -LiteralPath $Video).Path
if (!$OutputDirectory) {$OutputDirectory=Join-Path ([IO.Path]::GetTempPath()) ('liveitup-bench-'+[guid]::NewGuid().ToString('N'))}
$base=(New-Item -ItemType Directory -Path $OutputDirectory).FullName
function Battery {
    Get-CimInstance -Namespace root\wmi -ClassName BatteryStatus -ErrorAction SilentlyContinue |
        Where-Object {$_.Active -ne $false} | Select-Object -First 1
}
function Brightness {
    (Get-CimInstance -Namespace root\wmi -ClassName WmiMonitorBrightness -ErrorAction SilentlyContinue |
        Select-Object -First 1).CurrentBrightness
}
function MemorySnapshot {
    $m=Get-CimInstance Win32_PerfFormattedData_PerfOS_Memory
    [pscustomobject]@{Commit=$m.CommittedBytes;Available=$m.AvailableBytes;FileCache=$m.CacheBytes
        Standby=[double]$m.StandbyCacheNormalPriorityBytes+$m.StandbyCacheReserveBytes+$m.StandbyCacheCoreBytes}
}
function AddCounter($map,$key,$category,$field,$instance) {
    try {
        $counter=[Diagnostics.PerformanceCounter]::new($category,$field,$instance,$true)
        $null=$counter.NextValue()
        $map[$key]=$counter
    } catch { Write-Verbose "Counter unavailable: $category / $field / $instance" }
}
function MakeCounters([int]$processId) {
    $map=[ordered]@{}
    foreach($key in @('Available Bytes','Committed Bytes','Cache Bytes','Page Reads/sec',
                       'Standby Cache Normal Priority Bytes','Standby Cache Reserve Bytes','Standby Cache Core Bytes')){
        AddCounter $map $key 'Memory' $key ''
    }
    foreach($key in @('Disk Read Bytes/sec','Disk Write Bytes/sec')){AddCounter $map $key 'PhysicalDisk' $key '_Total'}
    AddCounter $map 'SystemCpuPercent' 'Processor' '% Processor Time' '_Total'
    $procCat=[Diagnostics.PerformanceCounterCategory]::new('Process')
    foreach($name in $procCat.GetInstanceNames() | Where-Object {$_ -like 'LiveItUp*'}){
        $idCounter=[Diagnostics.PerformanceCounter]::new('Process','ID Process',$name,$true)
        try { $idValue=$idCounter.RawValue } finally { $idCounter.Dispose() }
        if($idValue -ne $processId){continue}
        foreach($key in @('Working Set - Private','IO Read Bytes/sec','IO Write Bytes/sec','Page Faults/sec')){
            AddCounter $map $key 'Process' $key $name
        }
    }
    AddCounter $map 'DwmPrivateWorkingBytes' 'Process' 'Working Set - Private' 'dwm'
    AddCounter $map 'DwmCpuOneCorePercent' 'Process' '% Processor Time' 'dwm'
    foreach($category in @('GPU Process Memory','GPU Engine')){
        try {$names=([Diagnostics.PerformanceCounterCategory]::new($category)).GetInstanceNames()}
        catch { continue }
        $dwmIds=@(Get-Process dwm -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Id)
        foreach($name in $names){
            if($name -notmatch '^pid_(\d+)_'){continue}
            $ownerId=[int]$Matches[1]
            if($ownerId -ne $processId -and $ownerId -notin $dwmIds){continue}
            $who=if($ownerId -eq $processId){'Renderer'}else{'Dwm'}
            if($category -eq 'GPU Process Memory'){
                foreach($kind in @('Shared','Dedicated')){
                    AddCounter $map "$who.$kind.$name" $category "$kind Usage" $name
                }
            } else {
                AddCounter $map "$who.Engine.$name" $category 'Utilization Percentage' $name
            }
        }
    }
    return $map
}
$initial=Battery
if($RequireBattery -and (!$initial -or !$initial.Discharging -or $initial.PowerOnline)){
    throw 'Unplug AC power before running the discharge comparison.'
}
if(Get-Process LiveItUp -ErrorAction SilentlyContinue){throw 'Exit the normal LiveItUp instance before benchmarking.'}
$manifest=[ordered]@{exe_sha256=(Get-FileHash $exe).Hash;source_sha256=(Get-FileHash $source).Hash
    source_bytes=(Get-Item $source).Length;rotation=$Rotation;warmup_seconds=$WarmupSeconds;measurement_seconds=$MeasureSeconds
    power_scheme=(powercfg /getactivescheme | Out-String).Trim();brightness=Brightness;order=@()}
$results=@()
for($run=0;$run -lt $Repeat;$run++){
    $order=@($Modes)
    if($run%2){[array]::Reverse($order)}
    foreach($mode in $order){
        $manifest.order+=$mode
        $log=Join-Path $base "$run-$mode.txt"
        $before=MemorySnapshot
        $info=[Diagnostics.ProcessStartInfo]::new()
        $info.FileName=$exe
        $info.Arguments='--benchmark '+$mode+' "'+$source+'" '+$Rotation+' "'+$log+'" '+$WarmupSeconds+' '+$MeasureSeconds
        $info.UseShellExecute=$false
        $b0=Battery
        $br0=Brightness
        $p=[Diagnostics.Process]::Start($info)
        $watch=[Diagnostics.Stopwatch]::StartNew()
        $samples=@();$map=$null;$valid=$true;$children=@()
        try {
            while(!$p.WaitForExit(4000)){
                if($watch.Elapsed.TotalSeconds -gt $WarmupSeconds+$MeasureSeconds+40){throw 'Benchmark timed out'}
                if(!$map){
                    $map=MakeCounters $p.Id
                    $children=@(Get-CimInstance Win32_Process -Filter "ParentProcessId=$($p.Id)" | Select-Object -ExpandProperty Name)
                    continue
                }
                $b=Battery
                $row=[ordered]@{TimeUTC=[DateTime]::UtcNow.ToFileTimeUtc();Seconds=$watch.Elapsed.TotalSeconds
                    Discharging=[bool]$b.Discharging;OnAC=$b.PowerOnline;Milliwatts=$b.DischargeRate;CapacityMWh=$b.RemainingCapacity}
                if(!$b -or !$b.Discharging -or $b.PowerOnline){$valid=$false}
                foreach($entry in $map.GetEnumerator()){
                    try {$row[$entry.Key]=$entry.Value.NextValue()}catch{$row[$entry.Key]=$null}
                }
                $samples+=[pscustomobject]$row
            }
            $after=MemorySnapshot
            $end=Battery
            $br1=Brightness
            $values=@{}
            if(Test-Path $log){foreach($line in Get-Content -LiteralPath $log){$key,$value=$line.Split('=',2);$values[$key]=$value}}
            $active=@($samples|Where-Object {
                if($values.measure_start_filetime){$_.TimeUTC -ge [long]$values.measure_start_filetime -and $_.TimeUTC -le [long]$values.measure_end_filetime}
                else{$_.Seconds -ge $WarmupSeconds+2 -and $_.Seconds -lt $WarmupSeconds+$MeasureSeconds}
            })
            $rates=@($active|Where-Object {$_.Milliwatts -gt 0 -and $_.Milliwatts -ne 4294967295})
            $valid=$valid -and $b0.Discharging -and $end.Discharging -and !$end.PowerOnline -and !$b0.PowerOnline -and $br0 -eq $br1
            $samples|Export-Csv (Join-Path $base "$run-$mode-samples.csv") -NoTypeInformation
            $meanRate=$null
            if($valid -and $rates.Count){$meanRate=[math]::Round(($rates.Milliwatts|Measure-Object -Average).Average)}
            $results+=[pscustomobject]@{Mode=$mode;Run=$run;ExitCode=$p.ExitCode;FPS=$values.fps;MeanWorkingMiB=$values.mean_working_mib
                PeakWorkingMiB=$values.peak_sampled_working_mib;PrivateMiB=$values.mean_private_mib;CPUOneCorePct=$values.cpu_one_core_percent
                P95GapMs=$values.p95_frame_gap_ms;P99GapMs=$values.p99_frame_gap_ms;MaxGapMs=$values.max_frame_gap_ms;ReportedDrops=$values.reported_drops
                Loops=$values.loops;DischargeRate_mW=$meanRate
                BatterySamples=$rates.Count;EligibleSamples=$active.Count;BrightnessStart=$br0;BrightnessEnd=$br1
                StartCapacityMWh=$b0.RemainingCapacity;EndCapacityMWh=$end.RemainingCapacity
                PreCommit=$before.Commit;PostCommit=$after.Commit;PreAvailable=$before.Available;PostAvailable=$after.Available
                PreCache=$before.FileCache;PostCache=$after.FileCache;PreStandby=$before.Standby;PostStandby=$after.Standby
                ChildrenAtSample=($children -join ',');Error=$values.error}
            $results|Export-Csv (Join-Path $base 'results.csv') -NoTypeInformation
            $manifest|ConvertTo-Json -Depth 3|Set-Content (Join-Path $base 'conditions.json')
            if($p.ExitCode){throw "Renderer $mode exited $($p.ExitCode): $($values.error)"}
        } finally {
            if(!$p.HasExited){$p.Kill();$p.WaitForExit()}
            if($map){foreach($counter in $map.Values){$counter.Dispose()}}
            $p.Dispose()
        }
        Start-Sleep -Seconds 3
    }
}
$results | Format-Table Mode,Run,FPS,MeanWorkingMiB,PrivateMiB,P95GapMs,DischargeRate_mW,BatterySamples -AutoSize
Write-Host "Results: $base"
