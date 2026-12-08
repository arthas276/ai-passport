idf_component_register(
    SRCS "main.c"
         "otp_app.c"
         "otp_ble.c"
         "otp_core.c"
         "otp_link.c"
         "otp_store.c"
         "otp_store_codec.c"
         "otp_view.c"
         "otp_power.c"
         "otp_font_20.c"
         "otp_font_36.c"
         "otp_font_40.c"
         "otp_font_48.c"
    INCLUDE_DIRS "."
    REQUIRES bsp esp_hw_support esp_timer nvs_flash
    PRIV_REQUIRES esp_driver_usb_serial_jtag bt
)

# 全量搜索校准的下界锚点:固件构建时刻(UTC 秒)。
string(TIMESTAMP OTP_BUILD_UNIX "%s")
target_compile_definitions(${COMPONENT_LIB} PRIVATE OTP_BUILD_UNIX=${OTP_BUILD_UNIX})

# 栈余量防线:按键/联机任务只有 4 KiB 栈,任何超过 1 KiB 的栈帧(含内联展开)
# 都构成构建错误(-Werror=frame-larger-than;不带 -Werror 时 gcc 只给警告,
# 门禁只看退出码就拦不住),防止整库大小的中间对象再回到保存/加载路径上。
target_compile_options(${COMPONENT_LIB} PRIVATE -Werror=frame-larger-than=1024)
