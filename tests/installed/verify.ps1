#Requires -Version 7.2
<#
.SYNOPSIS
在独立工作区复核公开发行的能力桥和平台服务。
.PARAMETER Work
LLM 安装测试准备的输入目录，含 host、packages 和 purge/runtime。仅写入本轮构建、样例和证据。
.PARAMETER Loom
用于构建 host 的干净工作台发行检出。
.PARAMETER Platform
提供文档样例的 Loom-Platform 检出。
.PARAMETER LLM
提供安装宿主和请求核验器的 Loom-AI-LLM 检出。
.PARAMETER Model
支持工具调用的本机模型。省略时仅运行受控回环。
.PARAMETER RestartPackages
仅供离线测试的六个递增包目录。省略时跳过这组可选测试。
.PARAMETER Port
本机 vLLM 的端口。
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Work,
    [Parameter(Mandatory)][string]$Loom,
    [Parameter(Mandatory)][string]$Platform,
    [Parameter(Mandatory)][string]$LLM,
    [string]$Model,
    [string]$RestartPackages,
    [ValidateRange(1, 65535)][int]$Port = 8000
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$work = (Resolve-Path -LiteralPath $Work).Path
$prefix = "$env:PLUGIN_RUNTIME_WORKBENCH_SDK;$env:PLUGIN_RUNTIME_QT5152_ROOT;$env:LOOM_AI_CONTRACTS;$env:LOOM_PLATFORM_CONTRACTS"
$options = @('-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDLL',
    "-DCMAKE_PREFIX_PATH=$prefix", "-DLOOM_SOURCE:PATH=$((Resolve-Path -LiteralPath $Loom).Path)",
    "-DPLATFORM_SOURCE:PATH=$((Resolve-Path -LiteralPath $Platform).Path)")
if ((Test-Path -LiteralPath "$work/installed") -or (Test-Path -LiteralPath "$work/fixtures")) {
    throw 'Use a fresh directory for this test run.'
}

$inputs = Get-Content -LiteralPath "$work/inputs.json" -Raw | ConvertFrom-Json -AsHashtable
foreach ($name in $inputs.packages.Keys) {
    $item = $inputs.packages[$name]
    if ($item.role) { continue }
    $file = Join-Path "$work/packages" $name
    if ((Get-FileHash -LiteralPath $file).Hash -ine $item.sha256) { throw "Package changed: $name" }
}
cmake -S "$PSScriptRoot/fixtures" -B "$work/fixtures" @options
cmake --build "$work/fixtures" --target sample_packages --parallel 3
$samples = @(Get-ChildItem -LiteralPath "$work/fixtures/tests/native" -File -Filter 'sample_*.pluginpkg')
if ($samples.Count -ne 5) { throw 'Five document fixtures are required.' }
$samples | Sort-Object Name | ForEach-Object {
    Copy-Item -LiteralPath $_.FullName -Destination "$work/packages"
    (Get-FileHash -LiteralPath $_.FullName).Hash.ToLowerInvariant() + '  ' + $_.Name
} | Set-Content -LiteralPath "$work/samples.txt" -Encoding utf8

$build = "$work/installed"
if ($RestartPackages) {
    $options += "-DLOOM_AI_TEST_RESTART_PACKAGES:PATH=$((Resolve-Path -LiteralPath $RestartPackages).Path)"
}
cmake -S $PSScriptRoot -B $build @options "-DLLM_SOURCE:PATH=$((Resolve-Path -LiteralPath $LLM).Path)" `
    "-DLOOM_AI_TEST_MODULE_BUILD:PATH=$work/host" "-DLOOM_AI_TEST_RUNTIME:PATH=$work/purge/runtime" `
    "-DLOOM_AI_TEST_PACKAGES:PATH=$work/packages" "-DLOOM_AI_TEST_LIVE_VLLM=$Model" "-DLOOM_AI_TEST_PORT=$Port"
cmake --build $build --target platform_installed --parallel 3
$cases = 'allow','denied','withhold','invalid','unlisted','cancelled','reissued','detached',
         'export','export-cancel','export-late','services','crash-dispatched','crash-committed','crash-receipt'
if ($Model) { $cases += 'live','export-live','services-live' }
if ($RestartPackages) {
    $cases += 'restart-ui','restart-capability_bridge','restart-harness','restart-session','restart-llm','restart-agent'
}
$expected = $cases | ForEach-Object { "platform.$_" }
$registered = ctest --test-dir $build -N -R '^platform\.' | Tee-Object -FilePath "$work/registered.txt"
$names = @($registered | ForEach-Object { if ($_ -match 'Test +#\d+: (platform\.\S+)') { $Matches[1] } })
if (Compare-Object $expected $names) { throw 'Unexpected registered platform tests.' }
ctest --test-dir $build --no-tests=error --output-on-failure -R '^platform\.' `
    --test-output-size-passed 4194304 --output-junit "$work/installed.xml"
$results = [xml](Get-Content -LiteralPath "$work/installed.xml" -Raw)
if ((Compare-Object $expected $results.testsuite.testcase.name) -or [int]$results.testsuite.skipped -ne 0) {
    throw 'Incomplete platform test set.'
}
