#pragma once

// Optional defaults. Copy to secrets.h to customize a local build.
// Provision the per-device ingest key through WiFiManager.
#define IAQ_SUPABASE_URL ""
#define IAQ_SUPABASE_ANON_KEY ""
#define IAQ_SUPABASE_DEVICE_CODE ""

// Optional PEM trust anchor. The firmware's compact root bundle is used when
// this is empty. Use a PEM raw string literal for a different CA.
#define IAQ_SUPABASE_ROOT_CA ""

// OTA is disabled unless both credentials are set in the local secrets.h.
#define IAQ_OTA_USERNAME ""
#define IAQ_OTA_PASSWORD ""

// Local TLS diagnostics only. Leave disabled in deployed builds.
// #define IAQ_SUPABASE_DEBUG_INSECURE 1
