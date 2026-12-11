<#
.SYNOPSIS
  Graba el firmware de vivero_iot en una placa ESP32 y muestra cómo quedarla
  lista para provisionar.

.DESCRIPTION
  - Detecta sola el puerto serie (CH340, CH9102, CP210x, FTDI).
  - Compila el proyecto.
  - Borra el flash completo (salvo -NoErase) para no arrastrar configuraciones
    ni firmware de otro proyecto.
  - Graba y verifica el hash.
  - Muestra la MAC y las credenciales del AP que va a levantar la placa.

.EXAMPLE
  .\tools\flash_device.ps1
  Graba la única placa conectada, borrando todo.

.EXAMPLE
  .\tools\flash_device.ps1 -Port COM7 -Monitor
  Graba en COM7 y muestra el arranque durante 25 s.

.EXAMPLE
  .\tools\flash_device.ps1 -NoErase
  Actualiza el firmware conservando WiFi, claim y calibración (equipo ya
  provisionado).

.NOTES
  Después de grabar con borrado, la placa arranca con los defaults de
  config.h: claim_code VIVERO-01 y backend https://web1.displaysur.online.
  Solo falta cargarle el WiFi desde su portal y se reclama sola.
#>
param(
    [string]$Port = "",
    [switch]$NoErase,
    [switch]$Monitor,
    [int]$MonitorSeconds = 25
)

$ErrorActionPreference = "Stop"

$root = Split-Path -Parent $PSScriptRoot
$pio  = Join-Path $env:USERPROFILE ".platformio\penv\Scripts\pio.exe"
if (-not (Test-Path $pio)) {
    throw "No encuentro pio.exe en $pio. Instalá PlatformIO Core o ajustá la ruta."
}

function Find-DevicePort {
    for ($i = 0; $i -lt 20; $i++) {
        $ports = @(Get-PnpDevice -Class Ports -Status OK -ErrorAction SilentlyContinue |
            Where-Object { $_.FriendlyName -match 'CH9102|CH340|CP210|USB-SERIAL|FTDI' } |
            ForEach-Object { [regex]::Match($_.FriendlyName, 'COM\d+').Value } |
            Where-Object { $_ } |
            Select-Object -Unique)
        if ($ports.Count -gt 0) {
            if ($ports.Count -gt 1) {
                Write-Host "Hay varios puertos serie: $($ports -join ', ')" -ForegroundColor Yellow
                Write-Host "Usando $($ports[0]). Si no es la placa correcta, pasá -Port COMx" -ForegroundColor Yellow
            }
            return $ports[0]
        }
        Start-Sleep -Milliseconds 500
    }
    throw "No hay ninguna placa conectada. Verificá el cable (debe ser de DATOS) y el puerto USB."
}

function Invoke-Pio {
    param([string[]]$Arguments, [string]$Etiqueta)
    Write-Host ""
    Write-Host ">> $Etiqueta" -ForegroundColor Cyan
    $output = & $pio @Arguments 2>&1
    $code = $LASTEXITCODE
    $output | ForEach-Object { Write-Host $_ }
    return @{ Code = $code; Output = ($output -join "`n") }
}

# ---------------------------------------------------------------- puerto
if ([string]::IsNullOrWhiteSpace($Port)) {
    $Port = Find-DevicePort
} else {
    $Port = $Port.ToUpper()
    if ($Port -notmatch '^COM\d+$') { throw "Puerto inválido: $Port (esperado COMx)" }
}
Write-Host "Placa en $Port" -ForegroundColor Green

Push-Location $root
try {
    # ------------------------------------------------------------ build
    $r = Invoke-Pio -Arguments @("run") -Etiqueta "Compilando"
    if ($r.Code -ne 0) { throw "Falló la compilación." }

    # ------------------------------------------------------------ erase
    if (-not $NoErase) {
        $r = Invoke-Pio -Arguments @("run", "-t", "erase", "--upload-port", $Port) `
                        -Etiqueta "Borrando flash (-NoErase para conservar config)"
        if ($r.Code -ne 0) { throw "Falló el borrado. ¿Está el puerto ocupado por el monitor serie?" }
    } else {
        Write-Host ""
        Write-Host ">> Sin borrado: se conserva WiFi, claim y calibración" -ForegroundColor Yellow
    }

    # ------------------------------------------------------------ upload
    $r = Invoke-Pio -Arguments @("run", "-t", "upload", "--upload-port", $Port) `
                    -Etiqueta "Grabando firmware"
    if ($r.Code -ne 0) { throw "Falló la grabación." }

    # ------------------------------------------------------------ resumen
    $mac = ""
    $m = [regex]::Match($r.Output, 'MAC:\s*([0-9a-fA-F:]{17})')
    if ($m.Success) { $mac = $m.Groups[1].Value }

    Write-Host ""
    Write-Host "================================================================" -ForegroundColor Green
    Write-Host " Grabación completada" -ForegroundColor Green
    Write-Host "================================================================" -ForegroundColor Green
    if ($mac) {
        $hex  = $mac.Replace(":", "")
        $ssid = "Vivero-IoT-" + $hex.Substring($hex.Length - 4)
        $pass = "vivero" + $hex.Substring($hex.Length - 6)
        Write-Host (" MAC    : {0}" -f $mac)
        Write-Host (" AP     : {0}" -f $ssid) -ForegroundColor Cyan
        Write-Host (" Clave  : {0}" -f $pass) -ForegroundColor Cyan
        Write-Host  " Portal : http://192.168.4.1"
        Write-Host ""
        Write-Host " Para provisionar: conectate al AP, cargá SOLO el WiFi y guardá." -ForegroundColor Yellow
        Write-Host " El claim_code y la URL del backend ya vienen de fábrica." -ForegroundColor Yellow
    } else {
        Write-Host " No pude leer la MAC del log de esptool." -ForegroundColor Yellow
    }

    if ($Monitor) {
        $py = Join-Path $env:USERPROFILE ".platformio\penv\Scripts\python.exe"
        if (-not (Test-Path $py)) { $py = "python" }
        Write-Host ""
        Write-Host ">> Arranque del equipo" -ForegroundColor Cyan
        & $py (Join-Path $PSScriptRoot "monitor_serial.py") $Port --seconds $MonitorSeconds
    }
}
finally {
    Pop-Location
}
