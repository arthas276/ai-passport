idf_component_register(
    SRCS "main.c"
         "tuner_ui.c"
         "tuner_audio.c"
         "tuner_pitch.c"
         "tuner_modes.c"
         "tuner_logic.c"
         "tuner_settings.c"
         "tuner_store.c"
         "tuner_font_20.c"
    INCLUDE_DIRS "."
    REQUIRES bsp esp_timer nvs_flash
)

# The detector's autocorrelation loops are the app's hot path. With the
# project's default -Og a bass frame (main path + low path) runs longer than
# the 64 ms frame period and starves the idle task (device test 2026-12-20:
# task watchdog hits inside lag_corr). At -O2 the scan loops compile to the
# same arithmetic without -ffast-math style reordering, and the host tests
# give byte-identical output from -O0 to -Os, so the results do not change.
set_source_files_properties(tuner_pitch.c PROPERTIES COMPILE_OPTIONS "-O2")
