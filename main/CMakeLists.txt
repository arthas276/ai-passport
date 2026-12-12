idf_component_register(
    SRCS "main.c"
         "pwcard_app.c"
         "pw_ble.c"
         "pw_core.c"
         "pw_link.c"
         "pw_store.c"
         "pw_power.c"
         "pw_font_22.c"
    INCLUDE_DIRS "."
    REQUIRES bsp esp_hw_support esp_timer nvs_flash
    PRIV_REQUIRES esp_driver_usb_serial_jtag bt
)

# 栈余量防线:按键/联机任务只有 4 KiB 栈,任何超过 1 KiB 的栈帧(含内联展开)
# 都构成构建错误(-Werror=frame-larger-than;不带 -Werror 时 gcc 只给警告,
# 门禁只看退出码就拦不住),防止整库大小的中间对象再回到保存/加载路径上。
target_compile_options(${COMPONENT_LIB} PRIVATE -Werror=frame-larger-than=1024)
