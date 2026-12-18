# Revisión contra el checklist de fallas en campo

Auditoría del firmware `vivero_iot` contra el checklist de revisión del
proyecto de la sonda FITBA (`sensor_tres_niveles/FITBA_2025_UNAB/docs/CHECKLIST_REVISION.md`,
documento local de referencia), que recopila los problemas reales —en
particular la **web cautiva que quedó inalcanzable en campo**.

El objetivo es responder una pregunta concreta: *¿puede pasarle lo mismo a
`vivero_iot`?* y dejar corregido lo que faltaba.

---

## 1. Resumen

| Sección del checklist | Estado en `vivero_iot` | Acción |
|---|---|---|
| §1.1 Recuperación en estado de falla | ✅ El botón Config (GPIO39) se sondea en `loop()`; la conexión WiFi **no** bloquea `setup()` (sondeo no bloqueante con timeout de 60 s) | Se agrega auto-recuperación defensiva si se queda en NORMAL sin credenciales |
| §1.2 Config persistida → ciclo de reinicio | ✅ No hay reinicios automáticos por falla de red/backend; al guardar una WiFi mala el equipo sale a NORMAL y a los 60 s **reabre el portal solo** | Se valida la clave AP cargada de NVS y `WiFi.softAP()` ahora se verifica con fallback a la clave derivada (antes un valor inválido en NVS podía dejar el AP sin levantar para siempre) |
| §1.3 Modo seguro tras fallos repetidos | ✅ Equivalente: a los 60 s sin WiFi entra al portal; WS con backoff exponencial con techo; nunca reinicia por un servidor caído | Corregido backoff de claim en salidas tempranas (antes podía reintentar cada loop) |
| §1.4 Reversión | N/A en firmware; operación cubierta por `tools/flash_device.ps1` y el borrado de flash | — |
| §2 Validación de entradas | ⚠️ Parcial: el portal cortaba longitudes pero había huecos (ver §3) | Corregido: validación estricta en servidor para SSID/clave/URLs/claim/calibración, `NaN` rechazado, parsers estrictos en `/api/test` y `/api/soil-raw`, escapado HTML |
| §3.1 Operaciones largas sin feedback | ✅ WiFi no bloqueante, OLED sigue viva, `/api/sensors` muestra "Leyendo..." | — |
| §3.2 La respuesta se corta antes de llegar | ⚠️ Los resets (`/wifi-reset`, `/factory-reset`) ya esperaban 1,5 s, pero **`/save` y la salida de MANTENIMIENTO cerraban el AP en el acto** | Corregido: cierre diferido de 1 s en ambos casos |
| §3.3 Un cuelgue real no sobrevive a un reinicio | ✅ `/` muestra estado (modo, firmware, versiones, WS, colas, último error) | — |
| §4 Chequeos que no verifican | ⚠️ `WiFi.softAP()` se llamaba sin mirar el resultado y los `putString` de NVS no se verificaban | Corregido: se verifica el AP, el DNS y cada escritura en NVS (relectura) |
| §5 Configuración e identidad por instancia | ✅ Identidad por MAC al reclamar; 8 canales fijos en firmware; defaults solo si la clave no existe en NVS | — |
| §6 Contradicciones entre fuentes | ✅ `docs/02` es la fuente de verdad; verificado contra el backend real | — |
| §7 Diagnóstico suficiente | ✅ Eventos `BOOT`/`WATCHDOG_RESET`, reset reason, serial detallado, portal con estado | — |
| §8.1 Hora del cliente | ✅ La hora sale del RTC DS3231/NTP y los timestamps van en UTC | — |
| §8.2 Desbordes de temporizadores | ⚠️ Dos comparaciones absolutas con `millis()` en `ws_client.cpp` fallaban tras 49,7 días | Corregido: resta con signo |
| §8.3 Contadores acumulativos | ✅ Secuencias/contadores se usan como deltas | — |
| §9 Idempotencia | ⚠️ Parcial: los `ack` se cachean 10 min **en RAM** | Documentado como riesgo residual (ver §5) |
| §10 Errores que empeoran | ✅ El equipo no se degrada ni reinicia por fallas del backend | — |
| §11 Verificación humana | ⚠️ El portal es hardware: requiere prueba manual en banco | Checklist de pruebas en §6 |
| §12/§14 Secretos | ✅ `handoff_backend.md` está en `.gitignore`; `claim_code` es público (`/health`) | — |
| §13 Dependencias fijas | ✅ `platformio.ini` fija versiones | — |

---

## 2. El caso de la web cautiva en `vivero_iot`

La falla de FITBA fue: **un valor guardado (o una conexión que falló en
`setup()`) dejó el portal de configuración inalcanzable para siempre**. En
`vivero_iot` el camino equivalente hoy es seguro:

- **No hay conexión bloqueante en `setup()`**: `wifiClientStart()` solo llama a
  `WiFi.begin()` y el estado se sondea en `loop()`.
- **El botón Config (GPIO39) se atiende en `loop()`** siempre que el equipo esté
  en NORMAL; no depende de que la red haya conectado.
- **Si la WiFi guardada no conecta**, a los 60 s (`WIFI_CONNECT_TIMEOUT_MS`) el
  equipo pasa a PORTAL y levanta el AP cautivo automáticamente. La
  automatización sigue activa durante el portal.
- **El SSID del AP es fijo** (`Vivero-IoT-` + 4 de la MAC): ningún campo del
  formulario ni la identidad del dispositivo lo modifican. (En FITBA el
  `device_id` se usó como SSID del AP y al pasarse de 32 bytes `WiFi.softAP()`
  fallaba para siempre.)
- **La clave del AP se valida antes de usarse** (8–63 ASCII imprimibles) al
  guardarla, al cargarla de NVS y al levantar el AP. Si el valor guardado es
  inválido se usa la clave derivada de la MAC.
- **Si se guarda una WiFi equivocada** el portal se cierra, el equipo intenta
  conectar y a los 60 s vuelve a abrir el portal; no hay ciclo de reinicios.
- **Sin credenciales WiFi no se sale a NORMAL**: al guardar sin red queda en
  PORTAL (con la automatización activa) para no quedar sin AP y sin botón a
  mano. Existe además la auto-recuperación defensiva en `main.cpp`.
- **El borrado de WiFi / reset de fábrica** responden primero y recién reinician
  a los 1,5 s.

---

## 3. Correcciones aplicadas en esta revisión

### 3.1 Validación de entradas (§2)

- `config_portal.cpp`
  - `/save` rechaza con 400 un SSID > 32 bytes o una clave WiFi > 63; SSID vacío
    conserva la red guardada (documentado en el formulario).
  - `backend_url` y `ws_url` se recortan y validan (esquema `http(s)://` /
    `ws(s)://`, máximo 200, ASCII imprimible); si son inválidas se conserva el
    valor anterior y se registra en el log. El setter de `settings.cpp` repite
    la validación para cualquier llamador (incluido el `ws_url` que devuelve el
    claim).
  - `claim_code` se recorta y limita a 32 ASCII imprimibles.
  - Calibración `dry`/`wet`: parseo estricto 0–4095 (antes `toInt()` convertía
    basura en 0 o desbordaba `uint16`).
  - `parseFloatRange()` rechaza `NaN`/`Inf`: `"nan"` pasaba las comparaciones de
    rango y llegaba a persistirse en el setpoint de la cama.
  - `/api/test?ch=` y `/api/soil-raw?zone=` usan parser estricto: antes
    `.toInt()` convertía un parámetro ausente o basura en `0` y **activaba la
    prueba sobre `riego_z1`** (o leía la zona 0).
  - Todos los valores dinámicos del HTML se escapan con `htmlEscape()`: un SSID
    con apóstrofo o `<` rompía el formulario y permitía inyectar HTML en el
    portal.
  - En el claim y en `welcome`, `device_id` y token se validan contra el tamaño
    de los buffers antes de guardarse (no se truncan en silencio; si el claim
    trae un valor demasiado largo se reintenta con backoff y se registra).
  - Se corrigió el texto de estabilización de humedad (300 ms, no 25 ms).

### 3.2 Cierre del portal y respuesta HTTP (§3.2)

- `/save` y la salida de MANTENIMIENTO ya no cierran el AP dentro del handler:
  marcan `s_exitRequested` con vencimiento a 1 s (`PORTAL_EXIT_GRACE_MS`) y
  `configPortalUpdate()` cierra y cambia de modo después. Así el navegador
  recibe completa la página "Cambios guardados" antes de que caiga el AP.

### 3.3 Verificaciones reales (§4)

- `configPortalStart()` verifica el retorno de `WiFi.softAP()`; si la clave
  guardada falla, reintenta con la derivada de la MAC y registra el error real.
- `s_dnsServer.start()` registra error si no pudo abrir el puerto 53.
- `settings.cpp`: cada escritura de string en NVS se **relee y compara**
  (`nvsWriteString`), y las numéricas verifican el retorno. Solo se loguea
  "guardado" si la persistencia se confirmó; si no, queda "solo en RAM".
- `settingsSetApPassword()` valida longitud y charset imprimible.
- `settingsInit()` descarta una clave AP inválida cargada de NVS.
- `settingsSetWifi()` rechaza longitudes fuera de rango en vez de truncar.

### 3.4 Tiempo y reintentos (§8.2, §1.3, §9)

- `ws_client.cpp`: `s_connectDeadlineMs` y `s_nextClaimMs` se comparan con
  resta con signo `(int32_t)(millis() - deadline)`; antes eran comparaciones
  absolutas y fallaban al desbordar `millis()` (~49,7 días).
- Backoff de claim: si `claimDevice()` sale temprano sin programar espera (sin
  `claim_code` o URL inválida), `wsUpdate()` asegura la espera de 60 s; antes,
  con un `s_nextClaimMs` vencido, podía reintentar en cada pasada del loop.

### 3.5 Fuga de handlers del servidor web

- `WebServer::on()` no se libera con `stop()`: registrar las rutas en cada
  apertura del portal dejaba handlers en heap para siempre. Se registran una
  sola vez (`registerPortalRoutes()`, flag `s_routesRegistered`).

---

## 4. Observaciones generales (no bloqueantes)

- **Acceso al portal**: el AP usa WPA2 con clave derivada/visible en la OLED;
  no hay autenticación adicional del formulario (por diseño actual).
- **Bloqueos acotados**: `/api/sensors` bloquea ~0,8 s y cada lectura de
  humedad ~300 ms. Son acotados y solo dentro del portal; el watchdog no se
  alimenta explícitamente (tarea del core).
- **`enabled_channels` del backend**: sigue pendiente definir si manda el
  servidor o el portal; no afecta la recuperabilidad.
- **`rule[32]` y defaults**: ya corregidos en commits anteriores (`c3f1562`).

---

## 5. Riesgo residual de idempotencia (§9)

Los `ack` de comandos se cachean en RAM (`WS_COMMAND_CACHE`, 10 min). Si el
equipo se reinicia entre un comando y su reintento, el comando se vuelve a
ejecutar. La mayoría de las operaciones son naturalmente idempotentes
(encender/apagar con el mismo `until`, `report_state`, silenciar, limpiar
latch), pero un comando con `id` repetido tras un reinicio no devuelve el
`ack` original. No se persistió la caché para no sumar desgaste de NVS; queda
documentado para decidir si el backend necesita esa garantía.

---

## 6. Pruebas manuales sugeridas en banco

1. Guardar una WiFi inexistente desde el portal: el equipo sale a NORMAL, a los
   ~60 s vuelve a levantar el AP y la página responde (nada de bloqueo).
2. Guardar desde `/save` y verificar que el navegador muestra "Cambios
   guardados" completo antes de perder el AP (~1 s).
3. Abrir el portal con `curl` y pedir `GET /api/test?ch=abc` y
   `GET /api/soil-raw?zone=abc`: ambos deben responder `400` sin activar
   `riego_z1`.
4. Guardar un SSID con apóstrofo (p. ej. `Casa 'de Juan'`): al reabrir `/` el
   campo debe mostrar el texto íntegro y el HTML no debe romperse.
5. Guardar `bed_target=nan` (POST manual): debe conservarse el setpoint previo.
6. Con `AP` en una clave inválida en NVS (prueba con `esptool`/NVS), el portal
   debe levantar igual con la clave derivada de la MAC.
7. Llamar `POST /save` con SSID vacío en un equipo sin red guardada: debe
   responder "sigue en modo Portal" y mantener el AP.
8. Mantener abierto el portal >15 min sin actividad: cierra y vuelve a NORMAL
   (o MANTENIMIENTO → NORMAL) sin reiniciar.
