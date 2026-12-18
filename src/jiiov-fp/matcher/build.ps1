# Run on the build host from matcher/. The SDK is selected via global.json.
$ErrorActionPreference='Stop'
Push-Location $PSScriptRoot
try {
    python prepare.py
    if ($LASTEXITCODE) {throw 'SourceAFIS preparation failed'}
    dotnet restore -r win-arm64 --locked-mode --source https://api.nuget.org/v3/index.json
    if ($LASTEXITCODE) {throw 'Package restore failed'}
    dotnet publish -c Release -r win-arm64 --self-contained true --no-restore -o ../../../out/jfp-match
    if ($LASTEXITCODE) {throw 'ARM64 publish failed'}
    Copy-Item Dahomey-LICENSE.txt ../../../out/jfp-match/
    Copy-Item upstream/fixtures ../../../out/jfp-match/ -Recurse -Force
} finally {Pop-Location}
