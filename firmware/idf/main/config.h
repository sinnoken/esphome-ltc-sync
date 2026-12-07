#pragma once
// Built-in defaults (Kconfig) and the rules only the native build needs.
#include "ltc_settings.h"

// Fills `s` with the Kconfig values (cfg, board, start timecode as a string).
// Does not validate: the caller runs finalize() / native_check().
// Returns nullptr, or the reason when a Kconfig string cannot be parsed.
const char *settings_from_kconfig(ltc_params::Settings *s);
