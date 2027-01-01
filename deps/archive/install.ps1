$ErrorActionPreference = 'Stop'
$env:VCPKG_DISABLE_METRICS = '1'
$baseline = (Get-Content -Raw "$PSScriptRoot/vcpkg.json" | ConvertFrom-Json).'builtin-baseline'
$root = Join-Path $env:LOCALAPPDATA "cpl-build/vcpkg-$baseline"
if (!(Test-Path "$root/vcpkg.exe")) {
    if (!(Test-Path "$root/.git")) {
        git init --quiet "$root"
        if ($LASTEXITCODE) { throw 'Cannot initialize vcpkg' }
    }
    git -C "$root" fetch --quiet --depth=1 https://github.com/microsoft/vcpkg.git $baseline
    if ($LASTEXITCODE) { throw 'Cannot download vcpkg' }
    git -C "$root" checkout --quiet --detach $baseline
    if ($LASTEXITCODE) { throw 'Cannot check out vcpkg' }
    & "$root/bootstrap-vcpkg.bat" -disableMetrics
    if ($LASTEXITCODE) { throw 'Cannot bootstrap vcpkg' }
}
& "$root/vcpkg.exe" install --triplet=x86-windows-static "--x-manifest-root=$PSScriptRoot" "--x-install-root=$PSScriptRoot/../../build/archive"
exit $LASTEXITCODE
