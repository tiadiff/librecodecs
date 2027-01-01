# Before the first user signs in: some file types get another program than the usual one, in the way administrators do
# it for everybody. For Windows these are choices of the user, with everything that protects them. LibreCodec has to
# leave them alone.
$known = [xml](Get-Content "$env:SystemRoot\System32\OEMDefaultAssociations.xml" -Raw)
$choices = [ordered]@{
    '.mp4' = 'WMP11.AssocFile.MP4', 'Windows Media Player'
    '.mkv' = 'WMP11.AssocFile.MKV', 'Windows Media Player'
    '.flac' = 'WMP11.AssocFile.FLAC', 'Windows Media Player'
    '.avi' = 'WMP11.AssocFile.AVI', 'Windows Media Player'
    '.tif' = 'PhotoViewer.FileAssoc.Tiff', 'Windows Photo Viewer'
    '.svg' = 'IE.AssocFile.SVG', 'Internet Explorer'
}
$list = $known.DocumentElement
foreach ($extension in $choices.Keys) {
    foreach ($old in @($list.SelectNodes("Association[@Identifier='$extension']"))) { $list.RemoveChild($old) | Out-Null }
    $entry = $known.CreateElement('Association')
    $entry.SetAttribute('Identifier', $extension)
    $entry.SetAttribute('ProgId', $choices[$extension][0])
    $entry.SetAttribute('ApplicationName', $choices[$extension][1])
    $list.AppendChild($entry) | Out-Null
}
$file = "$env:SystemRoot\Temp\choices.xml"
$known.Save($file)
dism.exe /online "/Import-DefaultAppAssociations:$file" > "$env:SystemRoot\Temp\choices.log"
