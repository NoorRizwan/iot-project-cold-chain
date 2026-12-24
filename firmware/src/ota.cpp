#include "ota.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <esp_https_ota.h>
#include <esp_ota_ops.h>
#include <mbedtls/base64.h>
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>

#include <cstring>

#include "device_secrets.h"
#include "net.h"
#include "telemetry.h"

// Tell the Arduino core NOT to auto-confirm a freshly updated image; we confirm it ourselves
// after the self-test (see on_healthy). Defined weak in the core's esp32-hal-misc.c.
extern "C" bool verifyRollbackLater() { return true; }

namespace ota {
namespace {

bool g_pending = false;
bool g_confirmed = false;
uint32_t g_boot_ms = 0;
volatile bool g_busy = false;

struct Job { char version[16]; char url[160]; char sha256[65]; char sig[160]; };
Job g_job;

void status(const char* phase, const char* version, const char* detail) {
    OutMsg m{};
    strncpy(m.channel, "ota/status", sizeof m.channel - 1);
    JsonDocument d;
    d["device"] = DEVICE_ID;
    d["phase"] = phase;
    d["version"] = version ? version : "";
    d["running"] = FW_VERSION;
    d["detail"] = detail ? detail : "";
    d["slot"] = esp_ota_get_running_partition()->label;
    serializeJson(d, m.payload, sizeof m.payload);
    m.qos = 1;
    net::publish(m, true);
    log_i("OTA %s %s %s", phase, version ? version : "", detail ? detail : "");
}

bool hex_eq(const uint8_t* digest, const char* hex) {
    if (strlen(hex) != 64) return false;
    char buf[65];
    for (int i = 0; i < 32; ++i) sprintf(buf + 2 * i, "%02x", digest[i]);
    return strncasecmp(buf, hex, 64) == 0;
}

// SHA-256 over the first `len` bytes of the freshly written (not yet bootable) partition
bool partition_sha256(const esp_partition_t* p, size_t len, uint8_t out[32]) {
    mbedtls_sha256_context ctx;
    mbedtls_sha256_init(&ctx);
    mbedtls_sha256_starts(&ctx, 0);
    static uint8_t chunk[4096];
    for (size_t off = 0; off < len; off += sizeof chunk) {
        const size_t n = std::min(sizeof chunk, len - off);
        if (esp_partition_read(p, off, chunk, n) != ESP_OK) { mbedtls_sha256_free(&ctx); return false; }
        mbedtls_sha256_update(&ctx, chunk, n);
    }
    mbedtls_sha256_finish(&ctx, out);
    mbedtls_sha256_free(&ctx);
    return true;
}

bool verify_signature(const uint8_t digest[32], const char* sig_b64) {
    uint8_t sig[128];
    size_t sig_len = 0;
    if (mbedtls_base64_decode(sig, sizeof sig, &sig_len, reinterpret_cast<const uint8_t*>(sig_b64), strlen(sig_b64)) != 0)
        return false;
    mbedtls_pk_context pk;
    mbedtls_pk_init(&pk);
    bool ok = mbedtls_pk_parse_public_key(&pk, reinterpret_cast<const uint8_t*>(OTA_SIGN_PUBKEY), strlen(OTA_SIGN_PUBKEY) + 1) == 0
              && mbedtls_pk_verify(&pk, MBEDTLS_MD_SHA256, digest, 32, sig, sig_len) == 0;
    mbedtls_pk_free(&pk);
    return ok;
}

[[noreturn]] void fail(const Job& j, const char* why, const char* phase = "failed") {
    net::resume_mqtt();                       // status is buffered and flushed on reconnect
    status(phase, j.version, why);
    g_busy = false;
    vTaskDelete(nullptr);
    for (;;) {}
}

void ota_task(void*) {
    Job& j = g_job;
    esp_http_client_config_t http = {};
    http.url = j.url;
    http.cert_pem = CA_CERT;                 // authenticate the OTA server
    http.client_cert_pem = DEVICE_CERT;      // and let it authenticate us (mTLS)
    http.client_key_pem = DEVICE_KEY;
    http.timeout_ms = 20000;
    http.keep_alive_enable = true;
    esp_https_ota_config_t cfg = {};
    cfg.http_config = &http;

    esp_https_ota_handle_t h = nullptr;
    status("downloading", j.version, j.url);
    net::suspend_mqtt();                      // one TLS session at a time (heap)
    esp_err_t err = esp_https_ota_begin(&cfg, &h);
    if (err != ESP_OK) { fail(j, esp_err_to_name(err)); }

    int last_pct = -1;
    while ((err = esp_https_ota_perform(h)) == ESP_ERR_HTTPS_OTA_IN_PROGRESS) {
        const int total = esp_https_ota_get_image_size(h);
        const int pct = total > 0 ? esp_https_ota_get_image_len_read(h) * 100 / total : 0;
        if (pct / 25 != last_pct / 25) { last_pct = pct; char d[16]; snprintf(d, sizeof d, "%d%%", pct); status("progress", j.version, d); }
        vTaskDelay(1);   // yield: control/sensor tasks keep running during the download
    }
    if (err != ESP_OK || !esp_https_ota_is_complete_data_received(h)) {
        esp_https_ota_abort(h); fail(j, esp_err_to_name(err));
    }

    const esp_partition_t* target = esp_ota_get_next_update_partition(nullptr);
    const size_t len = esp_https_ota_get_image_len_read(h);
    uint8_t digest[32];
    if (!partition_sha256(target, len, digest) || !hex_eq(digest, j.sha256)) {
        esp_https_ota_abort(h); fail(j, "sha256 mismatch", "rejected");
    }
    if (!verify_signature(digest, j.sig)) {
        esp_https_ota_abort(h); fail(j, "invalid ECDSA signature", "rejected");
    }
    err = esp_https_ota_finish(h);           // validates image header + switches boot slot
    if (err != ESP_OK) { fail(j, esp_err_to_name(err)); }

    Preferences prefs;
    prefs.begin("ota", false);
    prefs.putString("expect", j.version);    // lets the new image confirm what it is
    prefs.end();
    net::resume_mqtt();
    status("verified", j.version, target->label);
    // Reconnect and drain the buffer (incl. 'verified') before rebooting into the new slot
    for (int i = 0; i < 300 && !(net::connected() && net::buffered() == 0); ++i) vTaskDelay(pdMS_TO_TICKS(100));
    vTaskDelay(pdMS_TO_TICKS(1500));          // let the last message leave the outbox
    esp_restart();
}

}  // namespace

void boot_check() {
    g_boot_ms = millis();
    const esp_partition_t* running = esp_ota_get_running_partition();
    esp_ota_img_states_t st;
    if (esp_ota_get_state_partition(running, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY) {
        g_pending = true;
        log_w("running NEW image %s in %s: self-test window %lus", FW_VERSION, running->label,
              (unsigned long)(app::kOtaSelfTestMs / 1000));
    }
}

bool pending_verify() { return g_pending && !g_confirmed; }

void on_healthy() {
    static bool reported = false;
    if (reported) return;
    reported = true;
    Preferences prefs;
    prefs.begin("ota", false);
    const String expect = prefs.isKey("expect") ? prefs.getString("expect", "") : String();
    const String rb_seen = prefs.isKey("rb_seen") ? prefs.getString("rb_seen", "") : String();
    if (g_pending) {
        esp_ota_mark_app_valid_cancel_rollback();
        g_confirmed = true;
        prefs.putString("expect", "");
        prefs.putString("rb_seen", "");
        status("committed", FW_VERSION, "self-test passed, rollback cancelled");
    } else if (expect.length() && expect != FW_VERSION) {
        // We expected to boot `expect`, but are running the old image: the bootloader rolled back
        if (rb_seen != expect) {
            status("rolled_back", expect.c_str(), "new image failed self-test; bootloader restored previous slot");
            prefs.putString("rb_seen", expect);
        }
        prefs.putString("expect", "");
    } else {
        status("running", FW_VERSION, "boot");
    }
    prefs.end();
}

void watchdog_tick() {
    if (g_pending && !g_confirmed && millis() - g_boot_ms > app::kOtaSelfTestMs) {
        log_e("self-test deadline missed -> marking image invalid, rolling back");
        esp_ota_mark_app_invalid_rollback_and_reboot();
    }
}

void handle_command(const char* body) {
    if (g_busy) { status("rejected", "", "update already in progress"); return; }
    JsonDocument d;
    if (deserializeJson(d, body) != DeserializationError::Ok) { status("rejected", "", "bad JSON"); return; }
    const char* v = d["version"] | "";
    const char* url = d["url"] | "";
    const char* sha = d["sha256"] | "";
    const char* sig = d["sig"] | "";
    if (!*v || !*url || !*sha || !*sig) { status("rejected", v, "manifest incomplete"); return; }
    if (strncmp(url, "https://", 8) != 0) { status("rejected", v, "HTTPS required"); return; }
    const int cmp = cc::semver_cmp(v, FW_VERSION);
    if (cmp == -2) { status("rejected", v, "malformed version"); return; }
    if (cmp <= 0) { status("rejected", v, "anti-downgrade: version not newer"); return; }
    strlcpy(g_job.version, v, sizeof g_job.version);
    strlcpy(g_job.url, url, sizeof g_job.url);
    strlcpy(g_job.sha256, sha, sizeof g_job.sha256);
    strlcpy(g_job.sig, sig, sizeof g_job.sig);
    g_busy = true;
    xTaskCreatePinnedToCore(ota_task, "ota", 10240, nullptr, 2, nullptr, 0);
}

}  // namespace ota
