// Don't edit this one. Run make_secrets.py, it writes a real secrets.h into
// gate/ and base/ with a random key and wifi password. Git ignores those.
#pragma once
#define TG_KEY "" // 64 hex characters, the same on all three boards
#define AP_PASS "" // password for the BajaTimer hotspot, only the base uses it
