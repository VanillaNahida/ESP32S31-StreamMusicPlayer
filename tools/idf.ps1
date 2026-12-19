# 加载本机 EIM 环境并转发 idf.py 参数。示例：& .\tools\idf.ps1 build

param(
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$IdfArgs
)

Set-ExecutionPolicy -Scope Process -ExecutionPolicy Bypass -Force

$profilePath = 'C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1'
if (Test-Path $profilePath) {
    . $profilePath | Out-Null
} else {
    . "D:\Espressif\EIM\v6.1\esp-idf\export.ps1" | Out-Null
    $env:IDF_PYTHON_ENV_PATH = "D:\Espressif\EIM\tools\python\v6.1\venv"
    $env:PATH = "D:\Espressif\EIM\tools\python\v6.1\venv\Scripts;" + $env:PATH
}

# 组件管理器拉依赖如需代理，请提前在环境中设置 https_proxy / HTTPS_PROXY

# 未安装 esp-bmgr-assist 时，让 idf.py 找到 board manager 扩展
$env:IDF_EXTRA_ACTIONS_PATH = (Resolve-Path "$PSScriptRoot\..\managed_components\espressif__esp_board_manager").Path

# cmakebuild 直接调用 CMake，后续参数原样转发。
if ($IdfArgs.Count -gt 0 -and $IdfArgs[0] -eq 'cmakebuild') {
    $rest = @()
    if ($IdfArgs.Count -gt 1) { $rest = $IdfArgs[1..($IdfArgs.Count - 1)] }
    & cmake --build build @rest
    exit $LASTEXITCODE
}

# PowerShell 可能保留空的 MSYSTEM，须在 Python 进程中删除，否则 idf.py 会跳过构建。
$null = $env:IDF_PATH
$null = $env:IDF_PYTHON_ENV_PATH
$idfPy = Join-Path $env:IDF_PATH 'tools\idf.py'
$env:_IDF_LAUNCH_TARGET = $idfPy
$prelude = "import os,runpy,sys;" +
           "os.environ.pop('MSYSTEM',None);" +
           "p=os.environ['_IDF_LAUNCH_TARGET'];" +
           "sys.argv[0]=p;" +
           "sys.path.insert(0,os.path.dirname(p));" +
           "runpy.run_path(p,run_name='__main__')"
$py = Join-Path $env:IDF_PYTHON_ENV_PATH 'Scripts\python.exe'
if (-not (Test-Path $py)) { $py = 'python' }
& $py -c $prelude @IdfArgs
exit $LASTEXITCODE
