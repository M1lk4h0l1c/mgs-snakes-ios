# Fetches the files of NVIDIA's DLSS SDK (github.com/NVIDIA/DLSS, NVIDIA RTX SDKs license) that the
# Windows build uses into build\deps_src\dlss_sdk (never committed): the headers, the import library
# for the dynamic C runtime, nvngx_dlss.dll (shipped next to the program) and the license.
#   powershell -ExecutionPolicy Bypass -File tools\fetch_dlss.ps1 [-Ref main]
param([string]$Ref = "main")
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$out = Join-Path $root "build\deps_src\dlss_sdk"
foreach ($d in "include", "lib", "bin") { New-Item -ItemType Directory -Force (Join-Path $out $d) | Out-Null }
$base = "https://raw.githubusercontent.com/NVIDIA/DLSS/$Ref"
$files = @(
    @("include/nvsdk_ngx.h", "include"), @("include/nvsdk_ngx_defs.h", "include"), @("include/nvsdk_ngx_helpers.h", "include"),
    @("include/nvsdk_ngx_helpers_d3d.h", "include"), @("include/nvsdk_ngx_params.h", "include"), @("include/nvsdk_ngx_vk.h", "include"),
    @("include/nvsdk_ngx_defs_vk.h", "include"), @("include/nvsdk_ngx_helpers_vk.h", "include"), @("include/nvsdk_ngx_helpers_cuda.h", "include"),
    @("lib/Windows_x86_64/x64/nvsdk_ngx_d.lib", "lib"), @("lib/Windows_x86_64/rel/nvngx_dlss.dll", "bin"), @("LICENSE.txt", ".")
)
foreach ($f in $files) {
    $name = Split-Path -Leaf $f[0]
    $dest = Join-Path (Join-Path $out $f[1]) $name
    Write-Host "  $($f[0])"
    Invoke-WebRequest -Uri "$base/$($f[0])" -OutFile $dest -UseBasicParsing
}
Set-Content -Path (Join-Path $out "VERSION.txt") -Value "NVIDIA/DLSS $Ref, fetched $(Get-Date -Format 'yyyy-MM-dd')"
Write-Host "DLSS SDK files in $out"
