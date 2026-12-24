// Signed A/B over-the-air updates with automatic rollback.
//
//  1. cmd/ota {"version","url","sha256","sig"} arrives over mTLS MQTT
//  2. anti-downgrade check (semver must increase)
//  3. image streamed over HTTPS + mTLS into the INACTIVE slot (ota_0 <-> ota_1)
//  4. SHA-256 of the written image compared with the manifest, then the ECDSA-P256 signature
//     (made in CI with the offline OTA signing key) verified with the embedded public key
//  5. only then is the boot partition switched and the device rebooted
//  6. new image boots in PENDING_VERIFY: it must reconnect to the broker within
//     kOtaSelfTestMs, otherwise the bootloader rolls back to the previous slot
#pragma once
#include "net.h"

namespace ota {
void boot_check();                   // call first thing in setup()
void handle_command(const char* body);
void on_healthy();                   // comms task: called once MQTT works after boot
void watchdog_tick();                // comms task: enforces the self-test deadline
bool pending_verify();
}  // namespace ota
