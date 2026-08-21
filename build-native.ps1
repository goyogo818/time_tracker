[CmdletBinding()]
param(
    [string]$OutputDirectory = 'publish-lite'
)

$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
$sqliteDirectory = Join-Path $projectRoot 'vendor\sqlite-amalgamation-3530400'
$sqliteSource = Join-Path $sqliteDirectory 'sqlite3.c'
$appSource = Join-Path $projectRoot 'native\app.cpp'
$resourceSource = Join-Path $projectRoot 'native\app.rc'
$outputPath = if ([System.IO.Path]::IsPathRooted($OutputDirectory)) {
    [System.IO.Path]::GetFullPath($OutputDirectory)
} else {
    [System.IO.Path]::GetFullPath((Join-Path $projectRoot $OutputDirectory))
}

foreach ($requiredFile in @($sqliteSource, $appSource, $resourceSource, (Join-Path $projectRoot 'app-icon-v2.ico'))) {
    if (-not (Test-Path -LiteralPath $requiredFile -PathType Leaf)) {
        throw "缺少构建文件：$requiredFile。请确认仓库已完整克隆（不要只下载单个源码文件）。"
    }
}

# Prefer compilers already on PATH. A default MSYS2 UCRT64 installation is
# detected automatically so users can run this script from ordinary PowerShell.
$compilerDirectory = 'C:\msys64\ucrt64\bin'
if (-not (Get-Command g++ -ErrorAction SilentlyContinue) -and (Test-Path -LiteralPath (Join-Path $compilerDirectory 'g++.exe'))) {
    $env:PATH = "$compilerDirectory;$env:PATH"
}

$gcc = Get-Command gcc -ErrorAction SilentlyContinue
$gxx = Get-Command g++ -ErrorAction SilentlyContinue
$windres = Get-Command windres -ErrorAction SilentlyContinue
if (-not $gcc -or -not $gxx -or -not $windres) {
    throw @"
未找到完整的 MinGW-w64 工具链（需要 gcc、g++ 和 windres）。

推荐安装 MSYS2：https://www.msys2.org/
然后在“MSYS2 UCRT64”终端运行：
  pacman -S --needed mingw-w64-ucrt-x86_64-gcc

默认安装到 C:\msys64 后，本脚本会自动找到编译器。
"@
}

New-Item -ItemType Directory -Force -Path $outputPath | Out-Null
$sqliteObject = Join-Path $outputPath 'sqlite3.o'
$resourceObject = Join-Path $outputPath 'app.res'
$executable = Join-Path $outputPath 'TimeTracker.exe'

Write-Host "项目目录：$projectRoot"
Write-Host "编译器：$($gxx.Source)"
Write-Host "输出目录：$outputPath"

try {
    & $gcc.Source -Os -DSQLITE_THREADSAFE=1 -DSQLITE_OMIT_LOAD_EXTENSION -DSQLITE_OMIT_DEPRECATED -c $sqliteSource -o $sqliteObject
    if ($LASTEXITCODE) { throw "SQLite 编译失败，退出码 $LASTEXITCODE" }

    & $windres.Source $resourceSource -O coff -o $resourceObject
    if ($LASTEXITCODE) { throw "资源编译失败，退出码 $LASTEXITCODE" }

    & $gxx.Source -std=c++17 -Os -s -municode -mwindows -I $sqliteDirectory $appSource $sqliteObject $resourceObject -lws2_32 -lshlwapi -lshell32 -ladvapi32 -lwtsapi32 -loleacc -lole32 -loleaut32 -luuid -static-libgcc -static-libstdc++ -o $executable
    if ($LASTEXITCODE) { throw "TimeTracker 编译失败，退出码 $LASTEXITCODE" }
} finally {
    Remove-Item -LiteralPath $sqliteObject, $resourceObject -Force -ErrorAction SilentlyContinue
}

$result = Get-Item -LiteralPath $executable
Write-Host ""
Write-Host "构建成功：$($result.FullName)" -ForegroundColor Green
Write-Host ("文件大小：{0:N2} MB" -f ($result.Length / 1MB))
$result
