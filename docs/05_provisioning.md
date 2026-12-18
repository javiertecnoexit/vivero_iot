# Provisto y grabación de equipos

> Cómo grabar placas en serie y cómo dejarlas operativas con el mínimo de
> pasos. Aplica al firmware `0.1.0-m6` en adelante.

---

## 1. Qué viene preconfigurado de fábrica

Desde el commit que agregó los defaults en `src/config.h`, una placa recién
grabada (con borrado) **ya trae**:

| Ajuste | Valor de fábrica | Dónde |
|---|---|---|
| Backend | `https://web1.displaysur.online` | `DEFAULT_BACKEND_URL` |
| Claim code | `VIVERO-01` | `DEFAULT_CLAIM_CODE` |
| Zonas | 2 sustrato + 1 aspersión | `config.h` |
| Canales | los 8 habilitados (`0xFF`) | `SETTINGS_DEFAULT_CHANNELS_MASK` |
| WiFi | **vacío** → abre el portal | — |

Los defaults **solo se aplican si la clave no existe en NVS**. Un equipo ya
provisionado conserva lo suyo, y si borrás la URL desde el portal queda offline
a propósito (no vuelve el default).

> El `claim_code` **no es secreto**: el propio backend lo publica en `/health`.
> La identidad real la da la MAC en el momento del claim.

---

## 2. Grabar una placa

```powershell
.\tools\flash_device.ps1
```

El script:
1. **Detecta** la placa (CH340 / CH9102 / CP210x / FTDI) y espera hasta 10 s.
2. **Compila** el proyecto.
3. **Borra el flash completo** — imprescindible si la placa trae firmware de
   otro proyecto o config vieja.
4. **Graba** y verifica el hash.
5. Muestra **MAC + SSID + clave del AP** que va a levantar.

### Opciones

| Opción | Para qué |
|---|---|
| `-Port COM7` | Forzar el puerto si hay varias placas conectadas |
| `-NoErase` | **Actualizar** un equipo ya provisionado sin perder WiFi/claim/calibración |
| `-Monitor` | Mostrar el arranque al terminar (20 s por defecto) |
| `-MonitorSeconds 45` | Ajustar esa ventana |

### Ejemplos

```powershell
# Placa nueva, borrando todo
.\tools\flash_device.ps1

# Actualizar firmware de un equipo en producción, conservando su config
.\tools\flash_device.ps1 -Port COM7 -NoErase

# Grabar y ver el arranque
.\tools\flash_device.ps1 -Monitor -MonitorSeconds 30
```

> **Si el script no encuentra la placa:** probá el cable con un celular. Si el
> teléfono no aparece como almacenamiento, el cable es de solo carga. Es la
> causa más frecuente.

---

## 3. Provisionar un equipo (solo WiFi)

Con los defaults compilados, el flujo queda en **un solo paso**:

1. Conectarse al AP que muestra el script (o la OLED):
   `Vivero-IoT-XXXX` · clave `vivero` + últimos 6 de la MAC.
2. Abrir `http://192.168.4.1`.
3. Cargar **solo el WiFi** (SSID y contraseña) y **Guardar**.
4. El equipo sale del portal y hace todo solo:
   ```
   WiFi → claim (HTTPS) → token → wss:// → hello → welcome + config → telemetría
   ```
5. Aparece en `/dispositivos` como `vivero-XXXXXX`. Ahí se le pone el
   **nombre** (p. ej. "VIVERO-02") desde `/equipo`.

**Verificación:** `python tools/monitor_serial.py COM7 --seconds 40` y buscar
`[WS] Claim HTTP 200` y `[WS] welcome: session=...`.

---

## 4. Actualizar firmware sin reprovisionar

```powershell
.\tools\flash_device.ps1 -Port COM7 -NoErase
```

Conserva WiFi, claim, token, perfiles y calibración. Útil cuando cambia el
firmware pero el equipo ya está en campo.

> **Ojo:** `-NoErase` **no** sirve si el cambio es de tabla de particiones o si
> venís de otro proyecto. En esos casos, borrar.

---

## 5. Registro de equipos

Llevar planilla con la MAC: es lo único que identifica la placa **antes** del
claim. Después del claim, el `device_id` lo asigna el backend.

| # | MAC | AP | device_id | Nombre | Ubicación | Estado |
|---|---|---|---|---|---|---|
| 1 | `40:22:d8:6d:3b:6c` | `Vivero-IoT-3B6C` | `vivero-DDAC03` | — | banco | provisionado |
| 2 | `58:2a:bd:d7:40:4c` | `Vivero-IoT-404C` | `vivero-D57712` | — | banco | provisionado |
| 3 | `34:86:5d:b7:17:40` | `Vivero-IoT-1740` | — | — | banco | grabado |

---

## 6. Si el portal no aparece o no conecta

- **WiFi guardada equivocada:** el equipo sale a NORMAL, intenta 60 s y reabre
  el portal solo. Volver a conectarse al AP y corregir el SSID/clave. La
  automatización sigue activa mientras tanto.
- **Botón Config (GPIO39):** un pulsación breve en NORMAL reabre el portal.
- **Sin credenciales WiFi:** el equipo se queda en modo Portal (no se va a
  NORMAL a ciegas); la AP sigue disponible para cargar la red.
- **Portal guarda pero el navegador corta:** tras "Guardar" el AP se cierra
  ~1 s después para que llegue la respuesta completa; si el celular salta de
  red justo ahí, el guardado ya se aplicó.
- **Reset de fábrica sin web:** mantener Config 10 s desde el encendido,
  soltar y pulsar Confirmar dentro de los 5 s (requiere pull-up externo de
  10 kΩ en GPIO39 y GPIO36).
- **Validaciones del portal:** SSID hasta 32 caracteres, clave WiFi hasta 63,
  clave AP 8–63 imprimibles, URLs `http(s)://` / `ws(s)://` hasta 200. Un valor
  inválido se conserva el anterior y queda en el log serie.

## 7. Problemas frecuentes

| Síntoma | Causa | Solución |
|---|---|---|
| El script no detecta la placa | cable de solo carga | probar con otro cable / con un celular |
| El puerto desaparece al grabar | cable o puerto marginal | puerto USB 2.0 trasero, sin hub |
| Arranca pero no aparece en el dashboard | falta el claim | ver §3; revisar `backend_url` en el portal |
| `pendientes` crece en el serie | sin WebSocket | sin red o sin claim |
| La alarma no suena | canal de alarma deshabilitado | habilitarlo en el portal del equipo |
| Arranque de ~19 s | GPIO39 sin pull-up | cablear el 10 kΩ |
