# In front of every script that an agent runs in the virtual machine.
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
try { [Console]::OutputEncoding = New-Object Text.UTF8Encoding $false } catch { }
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
$server = 'http://10.0.2.2:8000'
$folder = 'C:\Check'

# A file from the folder that the computer around the virtual one shares.
function Get-Shared([string]$name, [string]$target) {
    New-Item (Split-Path $target) -ItemType Directory -Force | Out-Null
    $web = New-Object Net.WebClient
    $web.Proxy = $null
    $web.DownloadFile("$server/$([uri]::EscapeUriString($name))", $target)
}

function Send-Result([string]$file, [string]$name) {
    $web = New-Object Net.WebClient
    $web.Proxy = $null
    $web.UploadFile("$server/result?name=$([uri]::EscapeDataString($name))", 'PUT', $file) | Out-Null
}
