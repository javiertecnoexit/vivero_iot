#include "settings.h"

#include <Arduino.h>
#include <Preferences.h>

#include "config.h"

// ============================================================================
// settings.cpp — Persistencia local en NVS (Preferences)
// Fuente: especificacion_firmware.md sección 9.
// - Namespace único "cfg" para todas las claves locales del dispositivo.
// - Strings se guardan con getString/putString (no acotadas por tamaño fijo).
// - Cantidad de zonas: defaults de fábrica 2/1 si no hay clave guardada.
// ============================================================================

static const char* NVS_NAMESPACE = "cfg";

static char s_wifiSsid[SETTINGS_SSID_MAX + 1] = {0};
static char s_wifiPass[SETTINGS_PASS_MAX + 1] = {0};
static uint8_t s_substrateZones = DEFAULT_SUBSTRATE_ZONES;
static uint8_t s_sprinklerZones = DEFAULT_SPRINKLER_ZONES;
static char s_deviceId[SETTINGS_ID_MAX + 1] = {0};
static char s_apiToken[SETTINGS_TOKEN_MAX + 1] = {0};
static char s_apPass[SETTINGS_AP_PASS_MAX + 1] = {0};
static char s_claimCode[SETTINGS_CLAIM_MAX + 1] = {0};
static char s_backendUrl[SETTINGS_BACKEND_URL_MAX + 1] = {0};
static char s_wsUrl[SETTINGS_WS_URL_MAX + 1] = {0};
static int16_t s_timezoneOffsetMin = -180;
static ConfigSource s_configSource = ConfigSource::BACKEND;
static uint32_t s_configVersion = 0;
static uint32_t s_localVersion = 0;
static uint16_t s_enabledChannelsMask = SETTINGS_DEFAULT_CHANNELS_MASK;
static float s_bedTargetC = DEFAULT_BED_TARGET_C;
static uint16_t s_alarmLatches = 0;

// Validación de entradas guardadas (checklist de revisión §2): los límites
// salen del receptor más restrictivo (WPA2: 8..63 caracteres imprimibles).
static bool isPrintableAscii(const char* value) {
    if (value == nullptr) {
        return true;
    }
    for (const unsigned char* p = (const unsigned char*)value; *p != '\0'; p++) {
        if (*p < 0x20 || *p > 0x7E) {
            return false;
        }
    }
    return true;
}

static bool isValidApPassword(const char* value) {
    if (value == nullptr) {
        return false;
    }
    const size_t len = strlen(value);
    if (len < AP_PASSWORD_MIN_LEN || len > SETTINGS_AP_PASS_MAX) {
        return false;
    }
    return isPrintableAscii(value);
}

// Verifica que el string quede realmente persistido y se relea igual.
// Preferences::putString() devuelve 0 tanto si falla como si el valor es
// vacío, así que el retorno solo no alcanza (checklist §4).
static bool nvsWriteString(const char* key, const char* value) {
    const String expected = (value != nullptr) ? String(value) : String("");
    Preferences prefs;
    if (!prefs.begin(NVS_NAMESPACE, false)) {
        Serial.printf("[CFG] ERROR: no se pudo abrir NVS para '%s'\n", key);
        return false;
    }
    prefs.putString(key, expected);
    prefs.end();

    Preferences check;
    if (!check.begin(NVS_NAMESPACE, true)) {
        Serial.printf("[CFG] ERROR: no se pudo releer NVS para '%s'\n", key);
        return false;
    }
    const String readBack = check.getString(key, "\x01");
    check.end();
    if (readBack != expected) {
        Serial.printf("[CFG] ERROR: NVS no conservo '%s' (escrito %u, leido %u)\n",
                      key, (unsigned)expected.length(), (unsigned)readBack.length());
        return false;
    }
    return true;
}

// Los escritores numéricos devuelven 0 si NVS falla; el log de éxito solo
// debe salir si la escritura se confirmó.
static bool nvsWriteOk(const char* key, size_t written) {
    if (written == 0) {
        Serial.printf("[CFG] ERROR: NVS no escribio '%s'\n", key);
        return false;
    }
    return true;
}

void settingsInit() {
    Preferences prefs;
    prefs.begin(NVS_NAMESPACE, true);  // read-only

    String ssid = prefs.getString("wifi_ssid", "");
    String pass = prefs.getString("wifi_pass", "");
    ssid.toCharArray(s_wifiSsid, sizeof(s_wifiSsid));
    pass.toCharArray(s_wifiPass, sizeof(s_wifiPass));

    s_substrateZones = (uint8_t)prefs.getUInt("sub_zones", DEFAULT_SUBSTRATE_ZONES);
    s_sprinklerZones = (uint8_t)prefs.getUInt("spr_zones", DEFAULT_SPRINKLER_ZONES);
    // Acotar a rangos físicos por si NVS quedó con un valor inválido.
    if (s_substrateZones < 1) s_substrateZones = 1;
    if (s_substrateZones > MAX_SUBSTRATE_ZONES) s_substrateZones = MAX_SUBSTRATE_ZONES;
    if (s_sprinklerZones > MAX_SPRINKLER_ZONES) s_sprinklerZones = MAX_SPRINKLER_ZONES;

    String devId = prefs.getString("device_id", "");
    String token = prefs.getString("api_token", "");
    devId.toCharArray(s_deviceId, sizeof(s_deviceId));
    token.toCharArray(s_apiToken, sizeof(s_apiToken));

    String apPass = prefs.getString("ap_pass", "");
    apPass.toCharArray(s_apPass, sizeof(s_apPass));
    // Clave AP corrupta/heredada fuera de rango WPA2: ignorarla en RAM para
    // que el portal derive la clave de la MAC y el AP siempre pueda levantarse.
    if (s_apPass[0] != '\0' && !isValidApPassword(s_apPass)) {
        Serial.println("[CFG] Clave AP guardada invalida: se ignora (se usara la derivada)");
        s_apPass[0] = '\0';
    }
    // Si la clave no existe en NVS se usa el claim_code de fábrica (config.h).
    String claim = prefs.getString("claim_code", DEFAULT_CLAIM_CODE);
    claim.toCharArray(s_claimCode, sizeof(s_claimCode));

    String url = prefs.getString("backend_url", DEFAULT_BACKEND_URL);
    url.toCharArray(s_backendUrl, sizeof(s_backendUrl));
    String wsUrl = prefs.getString("ws_url", "");
    wsUrl.toCharArray(s_wsUrl, sizeof(s_wsUrl));
    s_timezoneOffsetMin = (int16_t)prefs.getShort("tz_off", -180);
    if (s_timezoneOffsetMin < -720 || s_timezoneOffsetMin > 840) {
        s_timezoneOffsetMin = -180;
    }
    const uint8_t source = prefs.getUChar("cfg_source", (uint8_t)ConfigSource::BACKEND);
    s_configSource = (source == (uint8_t)ConfigSource::LOCAL)
                         ? ConfigSource::LOCAL : ConfigSource::BACKEND;
    s_configVersion = prefs.getUInt("cfg_version", 0);
    s_localVersion = prefs.getUInt("local_ver", 0);

    // Bitmask de canales habilitados (8 bits). Valor inválido → todos ON.
    s_enabledChannelsMask = (uint16_t)prefs.getUInt("ch_en", SETTINGS_DEFAULT_CHANNELS_MASK);
    s_enabledChannelsMask &= 0x00FF;

    s_bedTargetC = prefs.getFloat("bed_target", DEFAULT_BED_TARGET_C);
    if (s_bedTargetC < 5.0f || s_bedTargetC >= BED_MAX_C) {
        s_bedTargetC = DEFAULT_BED_TARGET_C;
    }

    s_alarmLatches = (uint16_t)prefs.getUInt("alarm_latch", 0);

    prefs.end();

    Serial.printf("[CFG] Settings cargados: SSID='%s', zonas S%d/A%d, canales=0x%02X, cama=%.1fC\n",
                  s_wifiSsid[0] ? s_wifiSsid : "(vacío)",
                  s_substrateZones, s_sprinklerZones,
                  (unsigned int)s_enabledChannelsMask, s_bedTargetC);
}

// ----------------------------------------------------------------------------
// WiFi
// ----------------------------------------------------------------------------

bool settingsHasWifiCredentials() {
    return s_wifiSsid[0] != '\0';
}

const char* settingsGetWifiSsid() {
    return s_wifiSsid;
}

const char* settingsGetWifiPassword() {
    return s_wifiPass;
}

void settingsSetWifi(const char* ssid, const char* password) {
    const char* s = (ssid != nullptr) ? ssid : "";
    const char* p = (password != nullptr) ? password : "";
    if (strlen(s) > SETTINGS_SSID_MAX || strlen(p) > SETTINGS_PASS_MAX) {
        Serial.println("[CFG] Credenciales WiFi invalidas (SSID<=32, clave<=63): se conservan");
        return;
    }
    strncpy(s_wifiSsid, s, sizeof(s_wifiSsid) - 1);
    s_wifiSsid[sizeof(s_wifiSsid) - 1] = '\0';
    strncpy(s_wifiPass, p, sizeof(s_wifiPass) - 1);
    s_wifiPass[sizeof(s_wifiPass) - 1] = '\0';

    if (nvsWriteString("wifi_ssid", s_wifiSsid) &&
        nvsWriteString("wifi_pass", s_wifiPass)) {
        Serial.println("[CFG] Credenciales WiFi guardadas en NVS");
    } else {
        Serial.println("[CFG] ERROR: credenciales WiFi no persistieron (solo en RAM)");
    }
}

void settingsEraseWifi() {
    s_wifiSsid[0] = '\0';
    s_wifiPass[0] = '\0';
    s_apPass[0] = '\0';

    Preferences prefs;
    prefs.begin(NVS_NAMESPACE, false);
    prefs.remove("wifi_ssid");
    prefs.remove("wifi_pass");
    prefs.remove("ap_pass");
    prefs.end();

    Serial.println("[CFG] WiFi y clave del AP borrados (resto de la config conservada)");
}

void settingsFactoryReset() {
    Preferences prefs;
    prefs.begin(NVS_NAMESPACE, false);
    prefs.clear();
    prefs.end();

    // Restaurar los valores de fábrica en RAM para que el estado en curso no
    // siga usando datos que ya no están en NVS (el llamador reinicia igual).
    s_wifiSsid[0] = '\0';
    s_wifiPass[0] = '\0';
    s_substrateZones = DEFAULT_SUBSTRATE_ZONES;
    s_sprinklerZones = DEFAULT_SPRINKLER_ZONES;
    s_deviceId[0] = '\0';
    s_apiToken[0] = '\0';
    s_apPass[0] = '\0';
    // Restaurar los defaults compilados (no vacío): tras un reset el equipo
    // queda listo para reclamarse solo apenas se le cargue el WiFi.
    strncpy(s_claimCode, DEFAULT_CLAIM_CODE, sizeof(s_claimCode) - 1);
    s_claimCode[sizeof(s_claimCode) - 1] = '\0';
    strncpy(s_backendUrl, DEFAULT_BACKEND_URL, sizeof(s_backendUrl) - 1);
    s_backendUrl[sizeof(s_backendUrl) - 1] = '\0';
    s_wsUrl[0] = '\0';
    s_timezoneOffsetMin = -180;
    s_configSource = ConfigSource::BACKEND;
    s_configVersion = 0;
    s_localVersion = 0;
    s_enabledChannelsMask = SETTINGS_DEFAULT_CHANNELS_MASK;
    s_bedTargetC = DEFAULT_BED_TARGET_C;
    s_alarmLatches = 0;

    Serial.println("[CFG] Reset de fabrica: namespace 'cfg' borrado");
}

// ----------------------------------------------------------------------------
// Zonas
// ----------------------------------------------------------------------------

uint8_t settingsGetSubstrateZones() {
    return s_substrateZones;
}

uint8_t settingsGetSprinklerZones() {
    return s_sprinklerZones;
}

void settingsSetZones(uint8_t substrateZones, uint8_t sprinklerZones) {
    if (substrateZones < 1) substrateZones = 1;
    if (substrateZones > MAX_SUBSTRATE_ZONES) substrateZones = MAX_SUBSTRATE_ZONES;
    if (sprinklerZones > MAX_SPRINKLER_ZONES) sprinklerZones = MAX_SPRINKLER_ZONES;

    s_substrateZones = substrateZones;
    s_sprinklerZones = sprinklerZones;

    Preferences prefs;
    prefs.begin(NVS_NAMESPACE, false);
    const bool okZones = nvsWriteOk("sub_zones", prefs.putUInt("sub_zones", s_substrateZones)) &&
                         nvsWriteOk("spr_zones", prefs.putUInt("spr_zones", s_sprinklerZones));
    prefs.end();

    if (okZones) {
        Serial.printf("[CFG] Zonas guardadas: sustrato=%u, aspersión=%u\n",
                      s_substrateZones, s_sprinklerZones);
    } else {
        Serial.println("[CFG] ERROR: zonas no persistieron (solo en RAM)");
    }
}

// ----------------------------------------------------------------------------
// Canales de relé habilitados
// ----------------------------------------------------------------------------

bool settingsIsChannelEnabled(RelayChannel channel) {
    const uint8_t bit = (uint8_t)channel;
    if (bit >= RELAY_CHANNEL_COUNT) {
        return false;
    }
    return (s_enabledChannelsMask & (uint16_t)(1u << bit)) != 0;
}

uint16_t settingsGetEnabledChannelsMask() {
    return s_enabledChannelsMask;
}

void settingsSetEnabledChannelsMask(uint16_t mask) {
    s_enabledChannelsMask = mask & 0x00FF;

    Preferences prefs;
    prefs.begin(NVS_NAMESPACE, false);
    const bool ok = nvsWriteOk("ch_en", prefs.putUInt("ch_en", s_enabledChannelsMask));
    prefs.end();

    if (ok) {
        Serial.printf("[CFG] Canales habilitados guardados: 0x%02X\n",
                      (unsigned int)s_enabledChannelsMask);
    }
}

void settingsSetChannelEnabled(RelayChannel channel, bool enabled) {
    const uint8_t bit = (uint8_t)channel;
    if (bit >= RELAY_CHANNEL_COUNT) {
        return;
    }
    uint16_t mask = s_enabledChannelsMask;
    if (enabled) {
        mask |= (uint16_t)(1u << bit);
    } else {
        mask &= (uint16_t)~(1u << bit);
    }
    settingsSetEnabledChannelsMask(mask);
}

// ----------------------------------------------------------------------------
// Cama caliente
// ----------------------------------------------------------------------------

float settingsGetBedTargetC() {
    return s_bedTargetC;
}

void settingsSetBedTargetC(float targetC) {
    if (targetC < 5.0f || targetC >= BED_MAX_C) {
        Serial.printf("[CFG] Setpoint de cama inválido: %.1f C\n", targetC);
        return;
    }
    s_bedTargetC = targetC;

    Preferences prefs;
    prefs.begin(NVS_NAMESPACE, false);
    const bool ok = nvsWriteOk("bed_target", prefs.putFloat("bed_target", s_bedTargetC));
    prefs.end();

    if (ok) {
        Serial.printf("[CFG] Setpoint de cama guardado: %.1f C\n", s_bedTargetC);
    }
}

// ----------------------------------------------------------------------------
// Alarmas — latches persistidos
// ----------------------------------------------------------------------------

uint16_t settingsGetAlarmLatches() {
    return s_alarmLatches;
}

void settingsSetAlarmLatches(uint16_t mask) {
    if (mask == s_alarmLatches) {
        return;  // evitar desgaste de NVS si no cambió
    }
    s_alarmLatches = mask;

    Preferences prefs;
    prefs.begin(NVS_NAMESPACE, false);
    const bool ok = nvsWriteOk("alarm_latch", prefs.putUInt("alarm_latch", s_alarmLatches));
    prefs.end();

    if (ok) {
        Serial.printf("[CFG] Latches de alarma guardados: 0x%04X\n",
                      (unsigned int)s_alarmLatches);
    }
}

// ----------------------------------------------------------------------------
// Punto de acceso (clave configurable)
// ----------------------------------------------------------------------------

const char* settingsGetApPassword() {
    return s_apPass;
}

void settingsSetApPassword(const char* password) {
    const String value = (password != nullptr) ? String(password) : String("");

    // "" restaura la clave derivada de la MAC; si no, exigir 8..63 imprimibles.
    if (value.length() > 0 && !isValidApPassword(value.c_str())) {
        Serial.printf("[CFG] Clave AP invalida (%u caracteres): se conserva\n",
                      (unsigned)value.length());
        return;
    }
    if (value == s_apPass) {
        return;  // sin cambios: no desgastar NVS
    }

    value.toCharArray(s_apPass, sizeof(s_apPass));
    if (nvsWriteString("ap_pass", s_apPass)) {
        Serial.printf("[CFG] Clave AP guardada (%u caracteres)\n", (unsigned)value.length());
    } else {
        Serial.println("[CFG] ERROR: clave AP no persistio (solo en RAM)");
    }
}

// ----------------------------------------------------------------------------
// Identidad del dispositivo
// ----------------------------------------------------------------------------

bool settingsHasDeviceIdentity() {
    return s_deviceId[0] != '\0' && s_apiToken[0] != '\0';
}

const char* settingsGetDeviceId() {
    return s_deviceId;
}

const char* settingsGetApiToken() {
    return s_apiToken;
}

void settingsSetDeviceIdentity(const char* deviceId, const char* apiToken) {
    const char* id = (deviceId != nullptr) ? deviceId : "";
    const char* tok = (apiToken != nullptr) ? apiToken : "";
    if (strlen(id) > SETTINGS_ID_MAX || strlen(tok) > SETTINGS_TOKEN_MAX) {
        Serial.println("[CFG] Identidad invalida (device_id<=64, token<=128): se conserva");
        return;
    }
    strncpy(s_deviceId, id, sizeof(s_deviceId) - 1);
    s_deviceId[sizeof(s_deviceId) - 1] = '\0';
    strncpy(s_apiToken, tok, sizeof(s_apiToken) - 1);
    s_apiToken[sizeof(s_apiToken) - 1] = '\0';

    if (nvsWriteString("device_id", s_deviceId) &&
        nvsWriteString("api_token", s_apiToken)) {
        Serial.println("[CFG] Identidad del dispositivo guardada en NVS");
    } else {
        Serial.println("[CFG] ERROR: identidad no persistio (solo en RAM)");
    }
}

// ----------------------------------------------------------------------------
// Provisioning (claim code)
// ----------------------------------------------------------------------------

const char* settingsGetClaimCode() {
    return s_claimCode;
}

void settingsSetClaimCode(const char* claimCode) {
    const String value = (claimCode != nullptr) ? String(claimCode) : String("");
    if (value.length() > SETTINGS_CLAIM_MAX || !isPrintableAscii(value.c_str())) {
        Serial.println("[CFG] claim_code invalido (max 32, ASCII imprimible): se conserva");
        return;
    }
    if (value == s_claimCode) {
        return;  // sin cambios: no desgastar NVS
    }
    value.toCharArray(s_claimCode, sizeof(s_claimCode));

    if (nvsWriteString("claim_code", s_claimCode)) {
        Serial.printf("[CFG] claim_code guardado (%u caracteres)\n",
                      (unsigned)value.length());
    } else {
        Serial.println("[CFG] ERROR: claim_code no persistio (solo en RAM)");
    }
}

// ----------------------------------------------------------------------------
// Fuente de configuración
// ----------------------------------------------------------------------------

ConfigSource settingsGetConfigSource() {
    return s_configSource;
}

void settingsSetConfigSource(ConfigSource source) {
    if (source == s_configSource) {
        return;
    }
    s_configSource = source;

    Preferences prefs;
    prefs.begin(NVS_NAMESPACE, false);
    const bool ok = nvsWriteOk("cfg_source",
                               prefs.putUChar("cfg_source", (uint8_t)s_configSource));
    prefs.end();

    if (ok) {
        Serial.printf("[CFG] Fuente de configuracion: %s\n",
                      (s_configSource == ConfigSource::LOCAL) ? "local" : "backend");
    }
}

// ----------------------------------------------------------------------------
// URL del backend
// ----------------------------------------------------------------------------

const char* settingsGetBackendUrl() {
    return s_backendUrl;
}

void settingsSetBackendUrl(const char* url) {
    String value = (url != nullptr) ? String(url) : String("");
    value.trim();
    bool valid = value.length() <= SETTINGS_BACKEND_URL_MAX && isPrintableAscii(value.c_str());
    if (valid && value.length() > 0) {
        const bool https = value.startsWith("https://");
        if (!https && !value.startsWith("http://")) {
            valid = false;
        } else if (value.length() <= (size_t)(https ? 8 : 7)) {
            valid = false;  // solo el esquema, sin host
        }
    }
    if (!valid) {
        Serial.println("[CFG] backend_url invalida (http:// o https://, max 200): se conserva");
        return;
    }
    if (value == s_backendUrl) {
        return;
    }
    value.toCharArray(s_backendUrl, sizeof(s_backendUrl));

    if (nvsWriteString("backend_url", s_backendUrl)) {
        Serial.printf("[CFG] backend_url guardada: '%s'\n", s_backendUrl);
    } else {
        Serial.println("[CFG] ERROR: backend_url no persistio (solo en RAM)");
    }
}

// ----------------------------------------------------------------------------
// URL WebSocket (la devuelve el claim o se deriva del backend)
// ----------------------------------------------------------------------------

const char* settingsGetWsUrl() {
    return s_wsUrl;
}

void settingsSetWsUrl(const char* url) {
    String value = (url != nullptr) ? String(url) : String("");
    value.trim();
    bool valid = value.length() <= SETTINGS_WS_URL_MAX && isPrintableAscii(value.c_str());
    if (valid && value.length() > 0) {
        const bool wss = value.startsWith("wss://");
        if (!wss && !value.startsWith("ws://")) {
            valid = false;
        } else if (value.length() <= (size_t)(wss ? 6 : 5)) {
            valid = false;  // solo el esquema, sin host
        }
    }
    if (!valid) {
        Serial.println("[CFG] ws_url invalida (ws:// o wss://, max 200): se conserva");
        return;
    }
    if (value == s_wsUrl) {
        return;
    }
    value.toCharArray(s_wsUrl, sizeof(s_wsUrl));

    if (nvsWriteString("ws_url", s_wsUrl)) {
        Serial.printf("[CFG] ws_url guardada: '%s'\n", s_wsUrl);
    } else {
        Serial.println("[CFG] ERROR: ws_url no persistio (solo en RAM)");
    }
}

// ----------------------------------------------------------------------------
// Zona horaria (minutos respecto de UTC)
// ----------------------------------------------------------------------------

int16_t settingsGetTimezoneOffsetMin() {
    return s_timezoneOffsetMin;
}

void settingsSetTimezoneOffsetMin(int16_t minutes) {
    if (minutes < -720 || minutes > 840) {
        Serial.printf("[CFG] Offset horario invalido: %d min\n", (int)minutes);
        return;
    }
    if (minutes == s_timezoneOffsetMin) {
        return;
    }
    s_timezoneOffsetMin = minutes;

    Preferences prefs;
    prefs.begin(NVS_NAMESPACE, false);
    const bool ok = nvsWriteOk("tz_off", prefs.putShort("tz_off", s_timezoneOffsetMin));
    prefs.end();

    if (ok) {
        Serial.printf("[CFG] Offset horario guardado: %d min\n", (int)s_timezoneOffsetMin);
    }
}

// ----------------------------------------------------------------------------
// Versión de configuración (cacheada de la nube)
// ----------------------------------------------------------------------------

uint32_t settingsGetConfigVersion() {
    return s_configVersion;
}

void settingsSetConfigVersion(uint32_t version, bool force) {
    if (!force && version <= s_configVersion) {
        return;  // solo la versión más alta gana (§9)
    }
    if (version == s_configVersion) {
        return;
    }
    s_configVersion = version;

    Preferences prefs;
    prefs.begin(NVS_NAMESPACE, false);
    const bool ok = nvsWriteOk("cfg_version",
                               prefs.putUInt("cfg_version", s_configVersion));
    prefs.end();

    if (ok) {
        Serial.printf("[CFG] config_version actualizada a %lu%s\n",
                      (unsigned long)s_configVersion, force ? " (force)" : "");
    }
}

uint32_t settingsGetLocalVersion() {
    return s_localVersion;
}

void settingsBumpLocalVersion() {
    s_localVersion++;

    Preferences prefs;
    prefs.begin(NVS_NAMESPACE, false);
    const bool ok = nvsWriteOk("local_ver", prefs.putUInt("local_ver", s_localVersion));
    prefs.end();

    if (ok) {
        Serial.printf("[CFG] Perfil local version = %lu\n",
                      (unsigned long)s_localVersion);
    }
}