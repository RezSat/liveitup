param(
    [Parameter(Mandatory=$true)][string]$Executable,
    [Parameter(Mandatory=$true)][string]$Video,
    [ValidateRange(0,3)][int]$Rotation=0,
    [ValidateSet('gpu','dxva','lean')][string[]]$Modes=@('gpu','dxva'),
    [ValidateRange(1,10)][int]$Repeat=2,
    [switch]$RequireBattery
)
$ErrorActionPreference='Stop'
$exe=(Resolve-Path -LiteralPath $Executable).Path
$source=(Resolve-Path -LiteralPath $Video).Path
$base=Join-Path ([IO.Path]::GetTempPath()) ('liveitup-bench-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $base|Out-Null
function Battery {
    Get-CimInstance -Namespace root\wmi -ClassName BatteryStatus -ErrorAction SilentlyContinue |
        Where-Object {$_.Active -ne $false} | Select-Object -First 1
}
$initial=Battery
if($RequireBattery -and (!$initial -or !$initial.Discharging -or $initial.PowerOnline)){
    throw 'Unplug AC power before running the discharge comparison.'
}
if(Get-Process LiveItUp -ErrorAction SilentlyContinue){
    throw 'Exit the normal LiveItUp instance before benchmarking to avoid double playback.'
}
$results=@()
for($run=0;$run -lt $Repeat;$run++){
    $order=@($Modes)
    if($run%2){[array]::Reverse($order)}
    foreach($mode in $order){
        $log=Join-Path $base "$run-$mode.txt"
        $info=New-Object Diagnostics.ProcessStartInfo
        $info.FileName=$exe
        $info.Arguments='--benchmark '+$mode+' "'+$source+'" '+$Rotation+' "'+$log+'"'
        $info.UseShellExecute=$false
        $start=Battery
        $p=[Diagnostics.Process]::Start($info)
        $rates=@(); $valid=$true; $watch=[Diagnostics.Stopwatch]::StartNew()
        try {
            while(!$p.WaitForExit(1500)){
                if($watch.Elapsed.TotalSeconds -gt 45){$p.Kill();throw 'Benchmark exceeded timeout'}
                $b=Battery
                if(!$b -or $b.PowerOnline -or !$b.Discharging){$valid=$false}
                elseif($watch.Elapsed.TotalSeconds -gt 3 -and $b.DischargeRate -gt 0 -and $b.DischargeRate -ne 4294967295){
                    $rates+=[double]$b.DischargeRate
                }
            }
            $end=Battery
            $values=@{}
            if(Test-Path $log){
                foreach($line in Get-Content -LiteralPath $log){$key,$value=$line.Split('=',2);$values[$key]=$value}
            }
            $results+=[pscustomobject]@{
                Mode=$mode; Run=$run; ExitCode=$p.ExitCode; FPS=$values.fps
                MeanWorkingMiB=$values.mean_working_mib; PeakWorkingMiB=$values.peak_sampled_working_mib
                PrivateMiB=$values.mean_private_mib; CPUOneCorePct=$values.cpu_one_core_percent
                P95GapMs=$values.p95_frame_gap_ms; MaxGapMs=$values.max_frame_gap_ms
                DischargeRate_mW=if($valid -and $rates.Count){[math]::Round(($rates|Measure-Object -Average).Average)}else{$null}
                BatterySamples=$rates.Count
                Error=$values.error
            }
        } finally {$p.Dispose()}
        Start-Sleep -Seconds 3
    }
}
$results | Format-Table -AutoSize
$results | Export-Csv (Join-Path $base 'results.csv') -NoTypeInformation
Write-Host "Results: $base"
Write-Host 'Short battery-rate samples are exploratory. Repeat longer matched discharge runs before making a battery-life claim.'
