// Copy to include/secrets.h (git-ignored) and fill in your details.
// "#pragma once" is an instruction to the compiler, not a commented-out line: it
// includes this file only once, however often it's asked for. Leave it as it is.
#pragma once
#define WIFI_SSID ""
#define WIFI_PASSWORD ""

// One URL for every event. A per-event URL below, if filled in, is used instead for that event.
#define WEBHOOK_URL ""

// Webhook URLs, such as "http://192.168.1.10:8123/api/webhook/goal". Leave one empty to skip it.
#define WEBHOOK_BLACK_GOAL ""
#define WEBHOOK_YELLOW_GOAL ""
#define WEBHOOK_WIN ""
#define WEBHOOK_RESET ""

// Password for updating over Wi-Fi. Leave it empty to turn that off.
#define OTA_PASSWORD ""
