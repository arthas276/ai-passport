#pragma once

#include "otp_store_codec.h"

#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

/* Durable account vault and calibration state. The time base is the RTC-backed
 * system clock (survives deep sleep and reboots; lost only on battery removal);
 * last_unix is the persisted anchor for full-range recalibration. NVS is
 * ordinary Flash, not a secure element; records are recoverable by anyone with
 * USB access.
 *
 * otp_store_t, OTP_STORE_MAX, and the blob format live in otp_store_codec.h so
 * the encode/decode/migration rules stay host-testable without ESP-IDF. */

#define OTP_STORE_NAMESPACE "otp_v1"

esp_err_t otp_store_load(otp_store_t *store);
esp_err_t otp_store_save(const otp_store_t *store);
esp_err_t otp_store_erase(void);

/* 重建存储：两级救援。第一级只清本应用命名空间并写入空库确认可写（蓝牙配
 * 对保留；nvs_flash_init 报 NO_FREE_PAGES/NEW_VERSION_FOUND 时先整分区擦除
 * 再重试）；任一步失败才升级为整分区擦除后从头再来一遍（会连同蓝牙配对
 * 一起清掉）。store 会被清零。只有全部成功才返回 ESP_OK。 */
esp_err_t otp_store_rebuild(otp_store_t *store);

otp_status_t otp_store_add(otp_store_t *store, const otp_account_t *account);
otp_status_t otp_store_remove(otp_store_t *store, uint8_t index);
void otp_store_set_clock(otp_store_t *store, uint64_t unix_sec);
uint64_t otp_store_now(const otp_store_t *store);
