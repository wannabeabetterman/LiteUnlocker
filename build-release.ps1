param(
    [string]$Version = "1.4.0"
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"

if (-not (Test-Path -LiteralPath $vswhere)) {
    throw "未找到 Visual Studio Installer，请先安装 Visual Studio 2022 和「使用 C++ 的桌面开发」。"
}

$installPath = & $vswhere -latest -products * -requires Microsoft.Component.MSBuild -property installationPath
if (-not $installPath) {
    throw "未找到带 C++ 构建工具的 Visual Studio 2022。"
}

$msbuild = Join-Path $installPath "MSBuild\Current\Bin\MSBuild.exe"
$solution = Join-Path $root "SimpleUnlocker.sln"

Write-Host "正在编译 Launcher、SimpleUnlocker 和 GUI..." -ForegroundColor Cyan
& $msbuild $solution /m /t:Build /p:Configuration=Release /p:Platform=x64 /v:minimal
if ($LASTEXITCODE -ne 0) {
    throw "解决方案编译失败，退出代码：$LASTEXITCODE"
}

$launcherDll = Join-Path $root "build\Launcher.dll"
$pluginDll = Join-Path $root "build\SimpleUnlocker.dll"
if (-not (Test-Path -LiteralPath $launcherDll) -or -not (Test-Path -LiteralPath $pluginDll)) {
    throw "原生 DLL 未生成，无法继续发布。"
}

# exec 仅作为本机调试目录；发布 EXE 直接嵌入 build 中刚生成的 DLL。
$execPlugins = Join-Path $root "exec\Plugins"
New-Item -ItemType Directory -Path $execPlugins -Force | Out-Null
Copy-Item -LiteralPath $launcherDll -Destination (Join-Path $root "exec\Launcher.dll") -Force
Copy-Item -LiteralPath $pluginDll -Destination (Join-Path $execPlugins "SimpleUnlocker.dll") -Force

$publishDir = Join-Path $root "UnlockerGUI\bin\Release\net8.0-windows\win-x64\publish"
Write-Host "正在生成自包含单文件 EXE..." -ForegroundColor Cyan
& dotnet publish (Join-Path $root "UnlockerGUI\UnlockerGUI.csproj") -c Release --no-restore
if ($LASTEXITCODE -ne 0) {
    throw "GUI 发布失败，退出代码：$LASTEXITCODE"
}

$publishedExe = Join-Path $publishDir "UnlockerGUI.exe"
$distDir = Join-Path $root "dist"
$distExe = Join-Path $distDir "LiteUnlocker-v$Version-win-x64.exe"
New-Item -ItemType Directory -Path $distDir -Force | Out-Null
Copy-Item -LiteralPath $publishedExe -Destination $distExe -Force
Copy-Item -LiteralPath $publishedExe -Destination (Join-Path $root "exec\UnlockerGUI.exe") -Force

Write-Host "发布完成：$distExe" -ForegroundColor Green
