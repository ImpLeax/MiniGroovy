<#
.SYNOPSIS
    Транслює програму MiniGroovy у CIL, збирає її асемблером ilasm і
    виконує отриманий .exe на віртуальній машині CLR (.NET Framework 4).

.DESCRIPTION
    1. minigroovy.exe --target clr -o <каталог> <файл.mgy>  ->  <програма>.il
    2. ilasm /exe /output=<програма>.exe <програма>.il       ->  збірка .exe
    3. <програма>.exe                                        ->  результат виконання

    Транслятор має бути зібраний заздалегідь (.\build.ps1).
    Код виходу скрипта — код виходу програми (0 — успіх, 1 — помилка виконання)
    або код транслятора чи ilasm, якщо помилка сталася раніше.

.PARAMETER Source
    Файл програми MiniGroovy (.mgy).

.PARAMETER OutputDir
    Каталог для .il та .exe (за замовчуванням підкаталог il поруч із вихідним файлом).

.PARAMETER Quiet
    Не показувати таблиці транслятора й CIL, лише результат виконання.

.EXAMPLE
    .\clr.ps1 examples\translation.mgy
    .\clr.ps1 examples\base.mgy -Quiet
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$Source,
    [string]$OutputDir,
    [switch]$Quiet
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$translator = Join-Path $PSScriptRoot 'build\minigroovy.exe'
if (-not (Test-Path $translator)) {
    throw "Translator not found: $translator (run .\build.ps1 first)"
}

# Асемблер ilasm постачається разом із .NET Framework 4.
$ilasm = @(
    (Join-Path $env:WINDIR 'Microsoft.NET\Framework64\v4.0.30319\ilasm.exe'),
    (Join-Path $env:WINDIR 'Microsoft.NET\Framework\v4.0.30319\ilasm.exe')
) | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $ilasm) {
    throw 'ilasm.exe of .NET Framework 4 not found'
}

$sourcePath = (Resolve-Path $Source).Path
if (-not $OutputDir) {
    $OutputDir = Join-Path (Split-Path $sourcePath -Parent) 'il'
}
New-Item -ItemType Directory -Force -Path $OutputDir | Out-Null

# Крок 1: трансляція MiniGroovy -> CIL.
if ($Quiet) {
    $log = & $translator --target clr -o $OutputDir $sourcePath 2>&1
} else {
    & $translator --target clr -o $OutputDir $sourcePath
}
if ($LASTEXITCODE -ne 0) {
    if ($Quiet) { $log | Write-Host }
    exit $LASTEXITCODE
}

# Ім'я програми, як у трансляторі: ім'я файлу без розширення, символи поза [A-Za-z0-9_] замінено на '_'.
$name = [System.IO.Path]::GetFileNameWithoutExtension($sourcePath) -replace '[^A-Za-z0-9_]', '_'
$il = Get-Item (Join-Path $OutputDir "$name.il")
$exe = [System.IO.Path]::ChangeExtension($il.FullName, '.exe')
# Для показу команд — шляхи відносно поточного каталогу.
$ilShown = Resolve-Path -Relative $il.FullName
$exeShown = [System.IO.Path]::ChangeExtension($ilShown, '.exe')

# Крок 2: збирання ilasm.
Write-Host ''
Write-Host "> ilasm /exe /output=$exeShown $ilShown" -ForegroundColor Cyan
if ($Quiet) {
    $log = & $ilasm /exe /quiet "/output=$exe" $il.FullName 2>&1
} else {
    & $ilasm /exe "/output=$exe" $il.FullName
}
if ($LASTEXITCODE -ne 0) {
    if ($Quiet) { $log | Write-Host }
    exit $LASTEXITCODE
}

# Крок 3: виконання на CLR.
Write-Host ''
Write-Host "> $exeShown" -ForegroundColor Cyan
& $exe
exit $LASTEXITCODE
