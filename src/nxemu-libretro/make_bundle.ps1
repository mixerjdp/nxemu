param([Parameter(Mandatory)][string]$Modules, [Parameter(Mandatory)][string]$Out)
# Describes the staged module tree as Win32 resources so core.cpp can embed and unpack it.
# Resource 1 is the manifest: the bundle id, then "<resource id>\t<relative path>" per file.
$ErrorActionPreference = 'Stop'
$Modules = (Resolve-Path -LiteralPath $Modules).Path.TrimEnd('\')
New-Item -ItemType Directory -Path $Out -Force | Out-Null
$files = Get-ChildItem -LiteralPath $Modules -Recurse -File | Sort-Object FullName
$manifest = [System.Collections.Generic.List[string]]::new()
$rc = [System.Collections.Generic.List[string]]::new()
$identity = [System.Text.StringBuilder]::new()
$id = 100
foreach ($file in $files) {
    $relative = $file.FullName.Substring($Modules.Length + 1).Replace('\', '/')
    $hash = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash
    [void]$identity.Append("$relative=$hash;")
    $manifest.Add("$id`t$relative")
    $rc.Add("$id RCDATA `"$($file.FullName.Replace('\', '/'))`"")
    $id++
}
$sha = [System.Security.Cryptography.SHA256]::Create()
$bundleId = -join ($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($identity.ToString())) | Select-Object -First 8 | ForEach-Object { $_.ToString('x2') })
$manifestPath = Join-Path $Out 'bundle-manifest.txt'
[IO.File]::WriteAllText($manifestPath, ((@($bundleId) + $manifest) -join "`n") + "`n", (New-Object Text.UTF8Encoding $false))
$rc.Insert(0, "1 RCDATA `"$($manifestPath.Replace('\', '/'))`"")
Set-Content -LiteralPath (Join-Path $Out 'bundle.rc') -Value $rc -Encoding ASCII
Write-Host "Module bundle $bundleId : $($files.Count) files"
