#include "net.h"

#include <Arduino.h>
#include <WiFi.h>
#include <esp_sntp.h>
#include <mqtt_client.h>

#include <cstring>

#include "device_secrets.h"   // generated at build time from ../pki/out (never committed)
#include "ring_buffer.h"

// esp-mqtt creates its task without a core affinity. During the TLS handshake that task holds locks which
// the Wi-Fi task (priority 23) also needs, so FreeRTOS raises it to priority 23. If it runs on core 1 at that
// moment, the safety loop stops until the handshake is over (8-10 s in the simulator). The prebuilt library
// has no option for the core, so the linker redirects the call (--wrap in platformio.ini) and the task is
// pinned to core 0, next to Wi-Fi.
extern "C" BaseType_t __real_xTaskCreatePinnedToCore(TaskFunction_t fn, const char* name, const uint32_t stack,
                                                     void* arg, UBaseType_t prio, TaskHandle_t* handle, const BaseType_t core);
extern "C" BaseType_t __wrap_xTaskCreatePinnedToCore(TaskFunction_t fn, const char* name, const uint32_t stack,
                                                     void* arg, UBaseType_t prio, TaskHandle_t* handle, const BaseType_t core) {
    const bool mqtt = name && !strcmp(name, "mqtt_task");
    return __real_xTaskCreatePinnedToCore(fn, name, stack, arg, prio, handle, mqtt ? 0 : core);
}

namespace net {
namespace {

esp_mqtt_client_handle_t g_client = nullptr;
QueueHandle_t g_cmds = nullptr;
volatile bool g_connected = false;
volatile bool g_link_enabled = true;
bool g_mqtt_started = false;
volatile uint32_t g_connect_start_ms = 0;   // start of the current TCP + TLS + CONNECT attempt
// Store-and-forward buffer: 48 x 680 B ~= 32 KB of static RAM, drop-oldest on overflow
cc::RingBuffer<OutMsg, 48> g_buffer;
portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;
OutMsg g_scratch;   // pop target, owned by the comms task

const char* kWillTopic = TOPIC_BASE "status";
const char* kWillMsg = "{\"online\":false,\"reason\":\"lwt\",\"device\":\"" DEVICE_ID "\"}";

void on_mqtt(void*, esp_event_base_t, int32_t id, void* data) {
    auto* e = static_cast<esp_mqtt_event_handle_t>(data);
    switch (static_cast<esp_mqtt_event_id_t>(id)) {
        case MQTT_EVENT_BEFORE_CONNECT:
            g_connect_start_ms = millis();
            break;
        case MQTT_EVENT_CONNECTED: {
            const uint32_t connect_ms = millis() - g_connect_start_ms;
            g_connected = true;
            esp_mqtt_client_subscribe(g_client, TOPIC_BASE "cmd/#", 1);
            char birth[160];
            snprintf(birth, sizeof birth, "{\"online\":true,\"fw\":\"%s\",\"device\":\"%s\",\"kind\":\"esp32\"}",
                     FW_VERSION, DEVICE_ID);
            esp_mqtt_client_publish(g_client, kWillTopic, birth, 0, 1, 1);   // retained birth
            log_i("MQTT connected (mTLS) to %s in %lu ms", MQTT_HOST, (unsigned long)connect_ms);
            break;
        }
        case MQTT_EVENT_DISCONNECTED:
            g_connected = false;
            log_w("MQTT disconnected");
            break;
        case MQTT_EVENT_DATA: {
            // Topic is not NUL-terminated: copy what we need
            const char* prefix = TOPIC_BASE "cmd/";
            const int plen = strlen(prefix);
            if (e->topic_len <= plen || strncmp(e->topic, prefix, plen) != 0) break;
            Command c{};
            const int nlen = std::min<int>(e->topic_len - plen, sizeof c.name - 1);
            memcpy(c.name, e->topic + plen, nlen);
            const int blen = std::min<int>(e->data_len, sizeof c.body - 1);
            memcpy(c.body, e->data, blen);
            if (e->total_data_len > e->data_len) { log_w("cmd too large, dropped"); break; }
            if (xQueueSend(g_cmds, &c, 0) != pdTRUE) log_w("cmd queue full");
            break;
        }
        case MQTT_EVENT_ERROR:
            if (e->error_handle && e->error_handle->error_type == MQTT_ERROR_TYPE_TCP_TRANSPORT)
                log_w("MQTT transport error: tls=0x%x sock=%d", e->error_handle->esp_tls_last_esp_err,
                      e->error_handle->esp_transport_sock_errno);
            break;
        default:
            break;
    }
}

void start_mqtt() {
    if (g_mqtt_started) return;
    static char uri[96];
    snprintf(uri, sizeof uri, "mqtts://%s:%u", MQTT_HOST, app::kMqttPort);
    esp_mqtt_client_config_t cfg = {};
    cfg.broker.address.uri = uri;
    cfg.broker.verification.certificate = CA_CERT;           // pin our private CA
    cfg.credentials.client_id = DEVICE_ID;
    cfg.credentials.authentication.certificate = DEVICE_CERT; // mTLS client identity
    cfg.credentials.authentication.key = DEVICE_KEY;
    cfg.session.keepalive = app::kKeepaliveS;
    cfg.session.disable_clean_session = false;
    cfg.session.last_will.topic = kWillTopic;
    cfg.session.last_will.msg = kWillMsg;
    cfg.session.last_will.qos = 1;
    cfg.session.last_will.retain = 1;
    cfg.network.reconnect_timeout_ms = 3000;
    cfg.network.timeout_ms = 30000;      // generous: the simulator runs TLS slower than real time
    cfg.buffer.size = 1024;
    cfg.buffer.out_size = 1024;
    cfg.task.stack_size = 8192;
    cfg.task.priority = 3;   // below lwIP/Wi-Fi; TLS handshake must not starve the network stack
    g_client = esp_mqtt_client_init(&cfg);
    esp_mqtt_client_register_event(g_client, MQTT_EVENT_ANY, on_mqtt, nullptr);
    esp_mqtt_client_start(g_client);
    g_mqtt_started = true;
}

void on_wifi(WiFiEvent_t ev, WiFiEventInfo_t) {
    switch (ev) {
        case ARDUINO_EVENT_WIFI_STA_GOT_IP:
            log_i("Wi-Fi up, IP %s", WiFi.localIP().toString().c_str());
            configTime(0, 0, "pool.ntp.org", "time.google.com");
            start_mqtt();
            break;
        case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
            if (g_link_enabled) WiFi.reconnect();
            break;
        default:
            break;
    }
}

}  // namespace

void begin(QueueHandle_t commands) {
    g_cmds = commands;
    WiFi.onEvent(on_wifi);
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    WiFi.begin(WIFI_SSID, WIFI_PASS, 6);   // Wokwi-GUEST is on channel 6: skips the scan
}

void set_link_enabled(bool enabled) {
    if (enabled == g_link_enabled) return;
    g_link_enabled = enabled;
    if (!enabled) {
        log_w("WAN blackout (demo switch): dropping link without DISCONNECT -> broker will fire LWT");
        WiFi.disconnect(false, false);
    } else {
        log_i("WAN restored");
        WiFi.begin(WIFI_SSID, WIFI_PASS, 6);
    }
}

bool connected() { return g_connected && g_link_enabled; }

bool time_synced() { return sntp_get_sync_status() == SNTP_SYNC_STATUS_COMPLETED || time(nullptr) > 1700000000; }

static bool send(const OutMsg& m) {
    char topic[64];
    snprintf(topic, sizeof topic, TOPIC_BASE "%s", m.channel);
    // msg_id >= 0 means accepted by the client (QoS>0 stays in the outbox until PUBACK/PUBCOMP)
    return esp_mqtt_client_publish(g_client, topic, m.payload, 0, m.qos, m.retain) >= 0;
}

bool publish(const OutMsg& m, bool buffer_if_offline) {
    if (connected() && g_buffer.empty() && send(m)) return true;   // keep FIFO order
    if (!buffer_if_offline) return false;
    // mark as replayed data so the backend can tell live from back-filled points
    OutMsg copy = m;
    char* p = strstr(copy.payload, "\"buffered\":false");
    if (p) memcpy(p, "\"buffered\":true ", 16);
    portENTER_CRITICAL(&g_mux);
    g_buffer.push(copy);
    portEXIT_CRITICAL(&g_mux);
    return true;
}

void flush_buffer() {
    int n = 0;
    while (connected() && n < 10) {          // bounded burst: keeps the control loop responsive
        portENTER_CRITICAL(&g_mux);
        const OutMsg* head = g_buffer.peek();
        if (head) g_scratch = *head;          // copy, send outside the critical section
        portEXIT_CRITICAL(&g_mux);
        if (!head) break;
        if (!send(g_scratch)) break;          // keep it at the head, retry next cycle (FIFO kept)
        portENTER_CRITICAL(&g_mux);
        g_buffer.drop();
        portEXIT_CRITICAL(&g_mux);
        ++n;
    }
}

uint16_t buffered() { return static_cast<uint16_t>(g_buffer.size()); }
uint32_t dropped() { return g_buffer.dropped(); }

void suspend_mqtt() {
    if (!g_client) return;
    if (g_connected) {   // tell the backend why we go quiet (retained, replaced by the birth msg)
        static const char* m = "{\"online\":false,\"reason\":\"ota\",\"device\":\"" DEVICE_ID "\"}";
        esp_mqtt_client_publish(g_client, kWillTopic, m, 0, 1, 1);
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    g_connected = false;
    esp_mqtt_client_stop(g_client);   // frees the TLS session
    log_i("MQTT paused for OTA (heap free %u, largest block %u)", (unsigned)ESP.getFreeHeap(),
          (unsigned)ESP.getMaxAllocHeap());
}

void resume_mqtt() {
    if (!g_client) return;
    esp_mqtt_client_start(g_client);
    log_i("MQTT resumed");
}

}  // namespace net
