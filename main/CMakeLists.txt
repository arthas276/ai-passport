idf_component_register(
    SRCS "main.c"
         "breath_engine.c"
         "breath_tone.c"
         "breath_audio.c"
         "breath_store.c"
         "breath_ui.c"
         "breath_font_20.c"
    INCLUDE_DIRS "."
    REQUIRES bsp nvs_flash esp_timer
)

# UI language, chosen at compile time via the environment (tools/validate.sh
# --firmware fixes SDKCONFIG_DEFAULTS and does not forward -D, so the value
# travels as BREATH_LANG): "en" builds the English default UI (Montserrat;
# wording follows v1.3 except the phase words IN/HOLD/OUT, ALL DONE, CYC,
# RUNS, NOTHING YET, and the HOLD-based hints; main/breath_strings_en.h);
# empty or "zh" keeps the default Chinese UI (main/breath_strings.h,
# WenKai). Anything else is an error.
# The variable is read at configure time only: switching language needs a
# fresh build directory or an `idf.py reconfigure` first, and passing
# -DBREATH_LANG=... on the idf.py command line is not supported (ignored).
set(BREATH_LANG "$ENV{BREATH_LANG}")
string(TOLOWER "${BREATH_LANG}" BREATH_LANG_LC)
if(BREATH_LANG_LC STREQUAL "en")
    idf_component_get_property(main_lib main COMPONENT_LIB)
    target_compile_definitions(${main_lib} PRIVATE BREATH_LANG_EN=1)
elseif(BREATH_LANG_LC STREQUAL "" OR BREATH_LANG_LC STREQUAL "zh")
    # Default: Chinese UI, no extra define.
else()
    message(FATAL_ERROR "BREATH_LANG must be 'zh' or 'en'")
endif()
