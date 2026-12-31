
checks = machine.checks
print(checks.must(machine.run("user", r"""
. C:\Check\look.ps1
. C:\Check\explorer.ps1
$begin = Get-Date
$pictures = 'C:\Check\user\pictures'
Remove-Item $pictures -Recurse -Force -ErrorAction Ignore
$sets = [ordered]@{
    own = @(Get-ChildItem C:\Check\media\previews -File) + @(Get-ChildItem C:\Check\media -File -Filter 'picture*')
    real = @(Get-ChildItem C:\Check\real -File)
}
$results = foreach ($set in $sets.Keys) {
    $place = "C:\Users\$env:USERNAME\Pictures\direct-$set"
    New-Copy $sets[$set].FullName $place
    New-Item "$pictures\$set" -ItemType Directory -Force | Out-Null
    foreach ($file in Get-ChildItem $place -File) {
        $watch = [Diagnostics.Stopwatch]::StartNew()
        $status = [Look]::Thumbnail($file.FullName, 256, 8, "$pictures\$set\$($file.Name).png")
        [pscustomobject]@{ Set = $set; Name = $file.Name; Status = '0x{0:X8}' -f $status; Size = [Look]::LastSize; Milliseconds = [int]$watch.ElapsedMilliseconds }
    }
}
$json = 'C:\Check\user\thumbnails.json'
[IO.File]::WriteAllText($json, (ConvertTo-Json @($results) -Compress), (New-Object Text.UTF8Encoding $false))
Send-Result $json 'P0-programs/thumbnails.json'
Compress-Archive "$pictures\*" 'C:\Check\user\pictures.zip' -Force
Send-Result 'C:\Check\user\pictures.zip' 'P0-programs/pictures.zip'
$results | Group-Object Set, Status | Format-Table Count, Name | Out-String
$results | Where-Object Status -ne '0x00000000' | Format-Table | Out-String -Width 160
Get-ShellProcesses | Format-Table | Out-String -Width 160
'Crashes:'
Get-Crashes $begin
""", 1200)))
